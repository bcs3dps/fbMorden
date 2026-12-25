/*--------------------------------------------------------------------------*/
/* SPDX-License-Identifier: GPL-2.0-or-later                                */
/* Copyright (c) 2026 B. C. Services                                        */
/*                                                                          */
/* Licensed under the GNU General Public License version 2 or later --      */
/* see LICENSE beside this source.  GPL-2.0 full text in GPL-2.0.txt.       */
/*--------------------------------------------------------------------------*/
/* panel.c:                                                                 */
/*                                                                          */
/* The panel declared in panel.h, in two branches chosen at build time by   */
/* the board: the Windows board's test window, and every Linux board's      */
/* framebuffer and touchscreen.  This is the one place the program differs  */
/* by operating system; what differs between Linux boards is board.c's.     */
/*                                                                          */
/* THE LINUX BRANCH opens the framebuffer (framebuffer.c) and the evdev     */
/* touchscreen (input.c), and owns the stop signals: SIGINT, SIGTERM and    */
/* SIGHUP are handled from the moment the panel opens and blocked except    */
/* while PNL_Wait sleeps in ppoll(), which opens them in one step with the  */
/* sleep - so one that arrives anywhere else is held, and ends the next     */
/* sleep at once rather than being slept through.                           */
/*                                                                          */
/* THE WINDOWS BRANCH opens a fixed-size window whose client area is the    */
/* panel, backed by a 32-bit top-down bitmap (its bytes B, G, R, X, the     */
/* same order as the sunxi framebuffer's), and treats the left mouse button */
/* as the finger.  Its window procedure only RECORDS: a pointer event into  */
/* the panel's small queue, or a stop when the window is closed; the        */
/* program's own loop - PNL_Wait - pumps the messages, takes the queue and  */
/* decides.  Ctrl+C in the console is a stop too.  It is a console program, */
/* so the answer still goes to stdout and the exit codes are the same as on */
/* the printer: a script can drive it exactly as a launcher drives the real */
/* thing.                                                                   */
/*--------------------------------------------------------------------------*/

/* The panel's own declarations; the board (its name, and which branch     */
/* this build is); the logger; the shared truth values; snprintf (stdio);   */
/* and memset, memcpy and strerror (string).                                */
#include "panel.h"
#include "board.h"
#include "log.h"
#include "fbmorden.h"

#include <stdio.h>
#include <string.h>

#if defined(FBM_BOARD_WINDOWS)

/* The Windows API: windows.h for the window, the bitmap and the waits;     */
/* windowsx.h for GET_X_LPARAM / GET_Y_LPARAM, the signed mouse position.   */
/* Included after fbmorden.h on purpose: windows.h defines TRUE and FALSE   */
/* only where they are not defined already, so the project's own stand.     */
/* The Windows API's own BOOL is used only where the API requires it - the  */
/* Ctrl+C handler's return - and a BOOL an API call returns is tested as a  */
/* truth value, never compared with TRUE; that is the Windows form, used    */
/* here deliberately, not the project's.                                    */
#include <windows.h>
#include <windowsx.h>

/*--------------------------------------------------------------------------*/
/* The test window's fixed values - documentation table.                    */
/*--------------------------------------------------------------------------*/

#define PNL_QUEUE_MAX     64                                         // pointer events held between two waits (Windows coalesces moves, so a few at most)
#define PNL_CLASS_NAME    "fbMordenPanel"                            // the window class registered for the panel
#define PNL_WINDOW_STYLE  (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX)   // a fixed-size window: no resizing, no maximize

/*--------------------------------------------------------------------------*/
/* The window's state - one panel per process.  The queue, the button flag  */
/* and the bitmap are touched only on the program's own thread (the window  */
/* procedure runs inside PNL_Wait's message pump); the stop flag and its    */
/* event are also set by the console's Ctrl+C handler, which Windows runs   */
/* on a thread of its own, so the flag is a LONG set with an interlocked    */
/* write and the event wakes the wait.                                      */
/*--------------------------------------------------------------------------*/

static HWND             Pnl_hWnd             = NULL;    // the window; NULL when closed
static HDC              Pnl_hdcFrame         = NULL;    // a memory device context with the frame bitmap selected
static HBITMAP          Pnl_hbmFrame         = NULL;    // the frame bitmap (a DIB section): what the window shows
static HGDIOBJ          Pnl_hbmOriginal      = NULL;    // the memory context's own bitmap, put back before it is deleted
static uint32_t        *Pnl_pBits            = NULL;    // the bitmap's pixels, top-down rows, 32 bits each
static int              Pnl_iWidth           = 0;       // the panel (client area) width in pixels
static int              Pnl_iHeight          = 0;       // its height
static int              Pnl_bClassRegistered = FALSE;   // TRUE once PNL_CLASS_NAME is registered (unregistered at close)
static int              Pnl_bCtrlHandler     = FALSE;   // TRUE while the Ctrl+C handler is installed
static HANDLE           Pnl_hStopEvent       = NULL;    // set with the stop flag, so a sleeping wait wakes
static volatile LONG    Pnl_lStop            = 0;       // non-zero once the window is closed or Ctrl+C pressed
static INP_PointerEvent Pnl_arrQueue[PNL_QUEUE_MAX];    // pointer events recorded by the window procedure, oldest first
static int              Pnl_iQueued          = 0;       // how many are in Pnl_arrQueue
static int              Pnl_bButtonDown      = FALSE;   // TRUE while the left button is down (the finger on the panel)
static int              Pnl_bQueueFullLogged = FALSE;   // TRUE once a full queue has been reported, so it is said once

/*--------------------------------------------------------------------------*/
/* Pnl_DibFormat:                                                           */
/*                                                                          */
/* The frame bitmap's pixel format, for comparing with a frame's and for    */
/* converting one that differs: 32-bit words, little-endian, 8 bits each of */
/* red at bit 16, green at 8 and blue at 0, the top byte unused - which is  */
/* the B, G, R, X byte order a 32-bit BI_RGB bitmap stores.  Local.         */
/*                                                                          */
/* Arguments:                                                               */
/*     pOut : the format to fill.                                           */
/*                                                                          */
/* Returns:                                                                 */
/*     void : fills *pOut.                                                  */
/*--------------------------------------------------------------------------*/

static void Pnl_DibFormat(PIX_Format *pOut)
{
    /* Four bytes a pixel, 24 of them colour, stored low byte first. */
    pOut->pix_iBytesPerPixel = 4;
    pOut->pix_iDepth         = 24;
    pOut->pix_bBigEndian     = FALSE;

    /* Eight bits a channel, at the positions BI_RGB puts them. */
    pOut->pix_uRedMax        = 255;
    pOut->pix_uGreenMax      = 255;
    pOut->pix_uBlueMax       = 255;
    pOut->pix_iRedShift      = 16;
    pOut->pix_iGreenShift    = 8;
    pOut->pix_iBlueShift     = 0;
}

/*--------------------------------------------------------------------------*/
/* Pnl_Record:                                                              */
/*                                                                          */
/* Appends one pointer event to the queue, its position clamped to the      */
/* panel (with the mouse captured, a drag can report a position outside the */
/* window).  A full queue drops the event and says so once: PNL_Wait takes  */
/* the queue every time it pumps, and Windows sends one coalesced move per  */
/* pump, so a queue of PNL_QUEUE_MAX never fills in practice.  Local; it    */
/* runs inside the window procedure, on the program's own thread.           */
/*                                                                          */
/* Arguments:                                                               */
/*     iX    : the x in client pixels.                                      */
/*     iY    : the y.                                                       */
/*     iMask : the button mask, 1 while the button is down.                 */
/*                                                                          */
/* Returns:                                                                 */
/*     void : the event is queued, or dropped and logged.                   */
/*--------------------------------------------------------------------------*/

static void Pnl_Record(int iX, int iY, int iMask)
{
    if (Pnl_iQueued >= PNL_QUEUE_MAX)
    {   /* Full: drop it, and say so the first time only. */
        if (!Pnl_bQueueFullLogged)
        {   /* The first drop of the run. */
            LOG_Warn("the panel's pointer queue is full; events are being dropped");
            Pnl_bQueueFullLogged = TRUE;
        }

        return;
    }

    /* Inside the panel, whatever the mouse reported. */
    if (iX < 0)
    {   /* Left of the panel: its left edge. */
        iX = 0;
    }

    if (iX >= Pnl_iWidth)
    {   /* Right of it: its right edge. */
        iX = Pnl_iWidth - 1;
    }

    if (iY < 0)
    {   /* Above it: its top edge. */
        iY = 0;
    }

    if (iY >= Pnl_iHeight)
    {   /* Below it: its bottom edge. */
        iY = Pnl_iHeight - 1;
    }

    /* The event, appended after the ones already waiting. */
    Pnl_arrQueue[Pnl_iQueued].pe_iX          = iX;
    Pnl_arrQueue[Pnl_iQueued].pe_iY          = iY;
    Pnl_arrQueue[Pnl_iQueued].pe_iButtonMask = iMask;
    Pnl_iQueued++;
}

/*--------------------------------------------------------------------------*/
/* Pnl_OnWindowMessage:                                                     */
/*                                                                          */
/* The window procedure.  It only records what happened - a pointer event   */
/* queued, or the stop flag set when the window is asked to close - and     */
/* returns; the program's loop, PNL_Wait, decides what any of it means.     */
/* Painting is the one thing done here, because Windows asks for it here:   */
/* it copies the frame bitmap, already composed, onto the window.           */
/*                                                                          */
/* Arguments:                                                               */
/*     hWnd   : the window.                                                 */
/*     uMsg   : the message.                                                */
/*     wParam : its first parameter.                                        */
/*     lParam : its second (for a mouse message, the client position).     */
/*                                                                          */
/* Returns:                                                                 */
/*     LRESULT : the message's answer (0 for those handled here).           */
/*--------------------------------------------------------------------------*/

static LRESULT CALLBACK Pnl_OnWindowMessage(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;                          // the paint request's area and context
    HDC         hdcWindow;                   // the window's context, from BeginPaint

    if (uMsg == WM_LBUTTONDOWN)
    {   /* The finger comes down.  The mouse is captured, so the release is */
        /* seen even if it happens outside the window.                      */
        SetCapture(hWnd);
        Pnl_bButtonDown = TRUE;
        Pnl_Record(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), 1);
        return(0);
    }

    if (uMsg == WM_MOUSEMOVE)
    {   /* A move: only a drag (button down) matters, as a finger moving on */
        /* the glass; a hovering mouse is not a finger.                     */
        if (Pnl_bButtonDown)
        {   /* Dragging: record where the finger is now. */
            Pnl_Record(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), 1);
        }

        return(0);
    }

    if (uMsg == WM_LBUTTONUP)
    {   /* The finger lifts.  The flag is cleared BEFORE the capture is      */
        /* released, since the release sends WM_CAPTURECHANGED, which must   */
        /* not record a second lift.                                         */
        if (Pnl_bButtonDown)
        {   /* A press of ours ends here. */
            Pnl_bButtonDown = FALSE;
            ReleaseCapture();
            Pnl_Record(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), 0);
        }

        return(0);
    }

    if (uMsg == WM_CAPTURECHANGED)
    {   /* The capture was taken away mid-press (another window came        */
        /* forward): the finger is gone without a release of ours.  It is   */
        /* recorded as a lift at (0, 0), the panel's corner, which the       */
        /* layout keeps outside every button - so it chooses nothing.        */
        if (Pnl_bButtonDown)
        {   /* Still pressed as far as the panel knew: end the press. */
            Pnl_bButtonDown = FALSE;
            Pnl_Record(0, 0, 0);
        }

        return(0);
    }

    if (uMsg == WM_PAINT)
    {   /* Windows wants the window drawn: the frame bitmap, as composed,    */
        /* copied onto it whole.                                             */
        hdcWindow = BeginPaint(hWnd, &ps);
        BitBlt(hdcWindow, 0, 0, Pnl_iWidth, Pnl_iHeight, Pnl_hdcFrame, 0, 0, SRCCOPY);
        EndPaint(hWnd, &ps);
        return(0);
    }

    if (uMsg == WM_ERASEBKGND)
    {   /* No background erase: the paint covers the whole client area, and */
        /* erasing first would only flicker.  Non-zero says it is done.     */
        return(1);
    }

    if (uMsg == WM_CLOSE)
    {   /* The window's close box: a stop, recorded.  The window is not      */
        /* destroyed here - PNL_Close does that once the program has blanked */
        /* and answered.                                                     */
        InterlockedExchange(&Pnl_lStop, 1);
        return(0);
    }

    /* Everything else is Windows' own business. */
    return(DefWindowProcA(hWnd, uMsg, wParam, lParam));
}

/*--------------------------------------------------------------------------*/
/* Pnl_OnConsoleCtrl:                                                       */
/*                                                                          */
/* The console's Ctrl+C (and Ctrl+Break, and close) handler, the Windows    */
/* board's stop signal.  Windows runs it on a thread of its own, so it only */
/* records: the stop flag set with an interlocked write, and the stop event */
/* set so a sleeping PNL_Wait wakes.  The program then leaves by its normal */
/* path, as it does for a signal on Linux.                                  */
/*                                                                          */
/* Arguments:                                                               */
/*     dwCtrlType : which console event (all are taken as a stop).          */
/*                                                                          */
/* Returns:                                                                 */
/*     BOOL : TRUE, the event handled - the Windows type, as the API        */
/*            requires (for a console close Windows ends the process once   */
/*            this returns, whatever it says).                              */
/*--------------------------------------------------------------------------*/

static BOOL WINAPI Pnl_OnConsoleCtrl(DWORD dwCtrlType)
{
    DWORD dwUnused;                          // takes the event type, which changes nothing here

    /* Every console event means the same: stop. */
    dwUnused   = dwCtrlType;
    dwCtrlType = dwUnused;

    InterlockedExchange(&Pnl_lStop, 1);
    SetEvent(Pnl_hStopEvent);

    /* Handled: no default action (which would end the program on the spot). */
    return(TRUE);
}

/*--------------------------------------------------------------------------*/
/* Pnl_Pump:                                                                */
/*                                                                          */
/* Hands every message waiting for this thread to the window procedure,     */
/* without waiting for more.  It is how pointer events and the close reach  */
/* the queue and the flag, and how the window keeps painting.  Local.       */
/*                                                                          */
/* Arguments:                                                               */
/*     None.                                                                */
/*                                                                          */
/* Returns:                                                                 */
/*     void : the message queue is empty.                                   */
/*--------------------------------------------------------------------------*/

static void Pnl_Pump(void)
{
    MSG msg;                                 // one message taken from the queue

    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
    {   /* One message per iteration, to its window's procedure. */
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

/*--------------------------------------------------------------------------*/
/* PNL_Open:                                                                */
/*                                                                          */
/* Windows: opens the test window at --window's size.  See panel.h.         */
/*                                                                          */
/* Arguments:                                                               */
/*     pConfig  : the command line's choices; only the window size is used. */
/*     piWidth  : out; the panel's width.                                   */
/*     piHeight : out; its height.                                          */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged; everything opened is closed).     */
/*--------------------------------------------------------------------------*/

int PNL_Open(const FBM_Config *pConfig, int *piWidth, int *piHeight)
{
    WNDCLASSA  wc;                           // the panel's window class
    RECT       rcWindow;                     // the client area, grown to the whole window's size
    BITMAPINFO bmi;                          // the frame bitmap's description
    void      *pvBits;                       // the bitmap's pixels, as CreateDIBSection hands them back
    char       sTitle[64];                   // the window's title
    HINSTANCE  hInstance;                    // this program, which owns the window class

    /* The size: --window's, or the reference panel's when it was not given. */
    Pnl_iWidth  = pConfig->FBMC_iWindowWidth;
    Pnl_iHeight = pConfig->FBMC_iWindowHeight;

    if ((Pnl_iWidth == 0) || (Pnl_iHeight == 0))
    {   /* Not given: the Centauri 2's panel. */
        Pnl_iWidth  = FBM_WINDOW_DEFAULT_WIDTH;
        Pnl_iHeight = FBM_WINDOW_DEFAULT_HEIGHT;
    }

    /* One window pixel to one panel pixel, even on a scaled display: a     */
    /* program Windows thinks is not DPI-aware has its window stretched.    */
    SetProcessDPIAware();

    /* The stop: an event a sleeping wait can be woken by, and Ctrl+C's    */
    /* handler, which sets it.  A manual-reset event, so once set it stays  */
    /* set and every later wait sees it at once.                            */
    Pnl_lStop      = 0;
    Pnl_hStopEvent = CreateEventA(NULL, TRUE, FALSE, NULL);

    if (Pnl_hStopEvent == NULL)
    {   /* No event: a stop could never wake the wait. */
        LOG_Error("CreateEvent failed (Windows error %lu)", (unsigned long)GetLastError());
        PNL_Close();
        return(FAILURE);
    }

    if (SetConsoleCtrlHandler(Pnl_OnConsoleCtrl, TRUE))
    {   /* Installed: Ctrl+C now stops the prompt rather than killing it. */
        Pnl_bCtrlHandler = TRUE;
    }

    /* The window class: the procedure that records, and the arrow. */
    hInstance = GetModuleHandleA(NULL);
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc   = Pnl_OnWindowMessage;
    wc.hInstance     = hInstance;
    wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = PNL_CLASS_NAME;

    if (RegisterClassA(&wc) == 0)
    {   /* Refused: no window can be made. */
        LOG_Error("RegisterClass failed (Windows error %lu)", (unsigned long)GetLastError());
        PNL_Close();
        return(FAILURE);
    }

    Pnl_bClassRegistered = TRUE;

    /* The window's outer size, from the client area the panel needs: the  */
    /* frame and the title bar are added around it.                         */
    rcWindow.left   = 0;
    rcWindow.top    = 0;
    rcWindow.right  = Pnl_iWidth;
    rcWindow.bottom = Pnl_iHeight;
    AdjustWindowRect(&rcWindow, PNL_WINDOW_STYLE, FALSE);

    snprintf(sTitle, sizeof(sTitle), "fbMorden - %dx%d", Pnl_iWidth, Pnl_iHeight);
    Pnl_hWnd = CreateWindowExA(0, PNL_CLASS_NAME, sTitle, PNL_WINDOW_STYLE,
                               CW_USEDEFAULT, CW_USEDEFAULT,
                               rcWindow.right - rcWindow.left, rcWindow.bottom - rcWindow.top,
                               NULL, NULL, hInstance, NULL);

    if (Pnl_hWnd == NULL)
    {   /* No window. */
        LOG_Error("CreateWindow failed (Windows error %lu)", (unsigned long)GetLastError());
        PNL_Close();
        return(FAILURE);
    }

    /* The frame bitmap: 32 bits a pixel, uncompressed, top-down (a negative */
    /* height), so its rows run as a frame's do and a frame copies straight */
    /* in.  Its memory is Windows', freed with the bitmap.                   */
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize        = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth       = Pnl_iWidth;
    bmi.bmiHeader.biHeight      = -Pnl_iHeight;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    Pnl_hbmFrame = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
    Pnl_hdcFrame = CreateCompatibleDC(NULL);

    if ((Pnl_hbmFrame == NULL) || (Pnl_hdcFrame == NULL))
    {   /* No bitmap, or no context to paint it from. */
        LOG_Error("the frame bitmap could not be made (Windows error %lu)", (unsigned long)GetLastError());
        PNL_Close();
        return(FAILURE);
    }

    /* The bitmap selected into its context, starting black, and the window */
    /* shown with it.                                                       */
    Pnl_pBits       = (uint32_t *)pvBits;
    Pnl_hbmOriginal = SelectObject(Pnl_hdcFrame, Pnl_hbmFrame);
    memset(Pnl_pBits, 0, (size_t)Pnl_iWidth * (size_t)Pnl_iHeight * sizeof(uint32_t));
    ShowWindow(Pnl_hWnd, SW_SHOW);
    UpdateWindow(Pnl_hWnd);

    LOG_Info("panel: board %s, a %dx%d window", BRD_NAME, Pnl_iWidth, Pnl_iHeight);
    *piWidth  = Pnl_iWidth;
    *piHeight = Pnl_iHeight;

    /* The window is up and black. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* PNL_Show:                                                                */
/*                                                                          */
/* Windows: the frame into the bitmap, then the window repainted.  See      */
/* panel.h.                                                                 */
/*                                                                          */
/* Arguments:                                                               */
/*     pFrame  : the frame.                                                 */
/*     pFormat : its pixel format.                                          */
/*     iWidth  : its width.                                                 */
/*     iHeight : its height.                                                */
/*                                                                          */
/* Returns:                                                                 */
/*     void : the window shows the frame.                                   */
/*--------------------------------------------------------------------------*/

void PNL_Show(const uint32_t *pFrame, const PIX_Format *pFormat, int iWidth, int iHeight)
{
    PIX_Format fmtDib;                       // the bitmap's own pixel format
    int        y;

    Pnl_DibFormat(&fmtDib);

    if (PIX_SameLayout(&fmtDib, pFormat))
    {   /* Laid out as the bitmap is (the form's frames are): one copy. */
        memcpy(Pnl_pBits, pFrame, (size_t)iWidth * (size_t)iHeight * sizeof(uint32_t));
    }
    else
    {   /* Another layout: converted a row at a time. */
        for (y = 0; y < iHeight; y++)
        {   /* One row per iteration, frame row to bitmap row. */
            PIX_ConvertRow((unsigned char *)(Pnl_pBits + ((size_t)y * (size_t)iWidth)), &fmtDib,
                           (const unsigned char *)pFrame + ((size_t)y * (size_t)iWidth * (size_t)pFormat->pix_iBytesPerPixel),
                           pFormat, iWidth);
        }
    }

    /* Repainted now, not at the next pump: UpdateWindow sends the paint */
    /* straight to the window procedure.                                 */
    InvalidateRect(Pnl_hWnd, NULL, FALSE);
    UpdateWindow(Pnl_hWnd);
}

/*--------------------------------------------------------------------------*/
/* PNL_Wait:                                                                */
/*                                                                          */
/* Windows: pumps the messages, hands back what the window procedure        */
/* recorded, and otherwise sleeps until a message, the stop event or the    */
/* time given.  See panel.h.                                                */
/*                                                                          */
/* Arguments:                                                               */
/*     iTimeoutMs : the longest to sleep, in ms.                            */
/*     pArrOut    : receives the events.                                    */
/*     iMaxOut    : its capacity.                                           */
/*     piCount    : out; how many were written.                             */
/*                                                                          */
/* Returns:                                                                 */
/*     PNL_enmWait : EVENTS, TIMEOUT or STOP (never FAILED on Windows).     */
/*--------------------------------------------------------------------------*/

PNL_enmWait PNL_Wait(int iTimeoutMs, INP_PointerEvent *pArrOut, int iMaxOut, int *piCount)
{
    long long llDeadline;                    // when this wait gives up, monotonic ms
    long long llRemaining;                   // the time still left, ms
    int       iTaken;                        // events handed back

    *piCount   = 0;
    llDeadline = PNL_NowMs() + (long long)iTimeoutMs;

    for (;;)
    {   /* One pump, one look at what it brought, and at most one sleep, per iteration. */

        /* Every waiting message to the window procedure, which records. */
        Pnl_Pump();

        if (Pnl_iQueued > 0)
        {   /* Events recorded: the oldest, as many as fit, handed back; any */
            /* left move to the front for the next call, which takes them    */
            /* before it sleeps.                                             */
            iTaken = Pnl_iQueued;

            if (iTaken > iMaxOut)
            {   /* More than the caller can take this time. */
                iTaken = iMaxOut;
            }

            memcpy(pArrOut, Pnl_arrQueue, (size_t)iTaken * sizeof(INP_PointerEvent));
            memmove(Pnl_arrQueue, Pnl_arrQueue + iTaken, (size_t)(Pnl_iQueued - iTaken) * sizeof(INP_PointerEvent));
            Pnl_iQueued -= iTaken;
            *piCount     = iTaken;
            return(PNL_WAIT_EVENTS);
        }

        if (Pnl_lStop != 0)
        {   /* The window was closed, or Ctrl+C pressed. */
            return(PNL_WAIT_STOP);
        }

        llRemaining = llDeadline - PNL_NowMs();

        if (llRemaining <= 0)
        {   /* The time given is up, with nothing recorded. */
            return(PNL_WAIT_TIMEOUT);
        }

        /* Sleep until a message for this thread, the stop event, or the     */
        /* time left - the clock is compared again at the top, so a wake for */
        /* a message that records nothing (a hover, a repaint) just loops.   */
        MsgWaitForMultipleObjects(1, &Pnl_hStopEvent, FALSE, (DWORD)llRemaining, QS_ALLINPUT);
    }
}

/*--------------------------------------------------------------------------*/
/* PNL_Blank:                                                               */
/*                                                                          */
/* Windows: the bitmap black, the window repainted.  See panel.h.           */
/*                                                                          */
/* Arguments:                                                               */
/*     None.                                                                */
/*                                                                          */
/* Returns:                                                                 */
/*     void : the window shows black.                                       */
/*--------------------------------------------------------------------------*/

void PNL_Blank(void)
{
    /* All zero is black in a BI_RGB bitmap. */
    memset(Pnl_pBits, 0, (size_t)Pnl_iWidth * (size_t)Pnl_iHeight * sizeof(uint32_t));
    InvalidateRect(Pnl_hWnd, NULL, FALSE);
    UpdateWindow(Pnl_hWnd);
}

/*--------------------------------------------------------------------------*/
/* PNL_Close:                                                               */
/*                                                                          */
/* Windows: the window, the bitmap, the class, the Ctrl+C handler and the   */
/* event released, each only if it was made.  See panel.h.                  */
/*                                                                          */
/* Arguments:                                                               */
/*     None.                                                                */
/*                                                                          */
/* Returns:                                                                 */
/*     void : nothing of the panel remains.                                 */
/*--------------------------------------------------------------------------*/

void PNL_Close(void)
{
    if (Pnl_hWnd != NULL)
    {   /* The window first, while the bitmap it paints from still exists. */
        DestroyWindow(Pnl_hWnd);
        Pnl_hWnd = NULL;
        Pnl_Pump();
    }

    if (Pnl_hdcFrame != NULL)
    {   /* The memory context, its own bitmap put back so ours is free. */
        if (Pnl_hbmOriginal != NULL)
        {   /* Ours was selected: swap the original back in. */
            SelectObject(Pnl_hdcFrame, Pnl_hbmOriginal);
            Pnl_hbmOriginal = NULL;
        }

        DeleteDC(Pnl_hdcFrame);
        Pnl_hdcFrame = NULL;
    }

    if (Pnl_hbmFrame != NULL)
    {   /* The bitmap, and with it the pixel memory. */
        DeleteObject(Pnl_hbmFrame);
        Pnl_hbmFrame = NULL;
        Pnl_pBits    = NULL;
    }

    if (Pnl_bClassRegistered)
    {   /* The window class, now no window uses it. */
        UnregisterClassA(PNL_CLASS_NAME, GetModuleHandleA(NULL));
        Pnl_bClassRegistered = FALSE;
    }

    if (Pnl_bCtrlHandler)
    {   /* Ctrl+C back to its default: the program is leaving. */
        SetConsoleCtrlHandler(Pnl_OnConsoleCtrl, FALSE);
        Pnl_bCtrlHandler = FALSE;
    }

    if (Pnl_hStopEvent != NULL)
    {   /* The stop event, last: nothing can set it now. */
        CloseHandle(Pnl_hStopEvent);
        Pnl_hStopEvent = NULL;
    }
}

/*--------------------------------------------------------------------------*/
/* PNL_NowMs:                                                               */
/*                                                                          */
/* Windows: milliseconds since boot, a count that never jumps with the      */
/* wall clock.  See panel.h.                                                */
/*                                                                          */
/* Arguments:                                                               */
/*     None.                                                                */
/*                                                                          */
/* Returns:                                                                 */
/*     long long : the count, in ms.                                        */
/*--------------------------------------------------------------------------*/

long long PNL_NowMs(void)
{
    /* The 64-bit count, which does not wrap after 49 days as the 32-bit one does. */
    return((long long)GetTickCount64());
}

#else

/* The Linux side: the framebuffer, the touchscreen's reader and its        */
/* pointer events; errno; ppoll (poll); the signals and their masks         */
/* (signal); and the monotonic clock (time).                                */
#include "framebuffer.h"
#include "input.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <time.h>

/*--------------------------------------------------------------------------*/
/* The panel's state on a Linux board - one panel per process.  The stop    */
/* flag is the one object the signal handler writes; a volatile             */
/* sig_atomic_t is the kind a handler may portably write, and it holds the  */
/* number of the signal that arrived (signal numbers are never 0).          */
/*--------------------------------------------------------------------------*/

static volatile sig_atomic_t Pnl_bStop    = 0;       // 0, or the number of the SIGINT / SIGTERM / SIGHUP that arrived
static sigset_t              Pnl_setWait;            // the signal mask from before the stop signals were blocked: the one the wait sleeps with
static FB_Device             Pnl_fb;                 // the framebuffer
static INP_Device            Pnl_inp;                // the touchscreen
static int                   Pnl_bFbOpen  = FALSE;   // TRUE while Pnl_fb is open (PNL_Close's guard)
static int                   Pnl_bInpOpen = FALSE;   // TRUE while Pnl_inp is open

/*--------------------------------------------------------------------------*/
/* Pnl_OnSignal:                                                            */
/*                                                                          */
/* The handler for the signals that end the wait: it records the request   */
/* and returns.  The signals are blocked except while PNL_Wait sleeps in    */
/* ppoll(), so the handler only ever runs there; it is installed without    */
/* SA_RESTART, so the ppoll() fails with EINTR, and the wait reports the    */
/* stop at once - the program then leaves through its normal path, which   */
/* blanks the panel and restores the framebuffer, where dying on the spot   */
/* would leave the prompt on screen.                                        */
/*                                                                          */
/* Arguments:                                                               */
/*     iSignal : the signal number; every handled signal means the same,    */
/*               and it is stored as the flag.                              */
/*                                                                          */
/* Returns:                                                                 */
/*     void : sets Pnl_bStop.                                               */
/*--------------------------------------------------------------------------*/

static void Pnl_OnSignal(int iSignal)
{
    /* The number itself is the non-zero flag, which also says which signal. */
    Pnl_bStop = (sig_atomic_t)iSignal;
}

/*--------------------------------------------------------------------------*/
/* PNL_Open:                                                                */
/*                                                                          */
/* Linux: the stop signals, the framebuffer, the touchscreen, the grab and  */
/* the backlight.  See panel.h.                                             */
/*                                                                          */
/* Arguments:                                                               */
/*     pConfig  : the command line's choices.                               */
/*     piWidth  : out; the panel's width.                                   */
/*     piHeight : out; its height.                                          */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged; everything opened is closed).     */
/*--------------------------------------------------------------------------*/

int PNL_Open(const FBM_Config *pConfig, int *piWidth, int *piHeight)
{
    struct sigaction saStop;                 // the handler for SIGINT / SIGTERM / SIGHUP
    sigset_t         setStop;                // those three: the signals that end the wait
    const char      *sInputPath;             // the touchscreen path as INP_Open takes it ("" = find it)

    if ((pConfig->FBMC_iWindowWidth != 0) || (pConfig->FBMC_iWindowHeight != 0))
    {   /* --window was given to a panel that has a real size. */
        LOG_Warn("--window applies to the windows board only; ignored on the %s board", BRD_NAME);
    }

    /* The stop signals, without SA_RESTART so a sleeping ppoll() returns   */
    /* at once when one arrives.                                            */
    memset(&saStop, 0, sizeof(saStop));
    saStop.sa_handler = Pnl_OnSignal;
    sigemptyset(&saStop.sa_mask);
    saStop.sa_flags = 0;
    sigaction(SIGINT,  &saStop, NULL);
    sigaction(SIGTERM, &saStop, NULL);
    sigaction(SIGHUP,  &saStop, NULL);

    /* Then blocked, from here to the exit, keeping the mask they replace:  */
    /* PNL_Wait hands that mask to ppoll(), which opens it only while it    */
    /* sleeps.  One that arrives while blocked - before the wait, or        */
    /* between the caller's look at the clock and the sleep - is held       */
    /* pending and ends the very next sleep, never lost.  After the last    */
    /* wait a held one simply goes unhandled: the program is leaving        */
    /* anyway, by the normal path.                                          */
    sigemptyset(&setStop);
    sigaddset(&setStop, SIGINT);
    sigaddset(&setStop, SIGTERM);
    sigaddset(&setStop, SIGHUP);
    sigprocmask(SIG_BLOCK, &setStop, &Pnl_setWait);

    /* The framebuffer: the panel's size and format come from it. */
    if (FB_Open(&Pnl_fb, pConfig->FBMC_sFbPath) != SUCCESS)
    {   /* No panel (already logged). */
        return(FAILURE);
    }

    Pnl_bFbOpen = TRUE;

    if (pConfig->FBMC_sInputPath == NULL)
    {   /* No --input: find the touchscreen. */
        sInputPath = "";
    }
    else
    {   /* The node given. */
        sInputPath = pConfig->FBMC_sInputPath;
    }

    if (INP_Open(&Pnl_inp, sInputPath, Pnl_fb.fb_iWidth, Pnl_fb.fb_iHeight, pConfig->FBMC_iRotate) != SUCCESS)
    {   /* No touchscreen (already logged): a prompt nobody can answer is no */
        /* prompt, so the panel is given back untouched.                     */
        PNL_Close();
        return(FAILURE);
    }

    Pnl_bInpOpen = TRUE;

    if (pConfig->FBMC_bGrab && (INP_Grab(&Pnl_inp) != SUCCESS))
    {   /* --grab, refused (already logged): another program holds the      */
        /* touchscreen, so no touch would ever reach this prompt.  Fail now */
        /* rather than wait out the timeout, the panel given back untouched. */
        PNL_Close();
        return(FAILURE);
    }

    /* A panel whose last owner turned it off would show nothing; light it,  */
    /* where the board can (a board without the control says so; not fatal). */
    FB_BacklightTake(&Pnl_fb, FB_BACKLIGHT_ON, 0);

    LOG_Info("panel: board %s, %dx%d", BRD_NAME, Pnl_fb.fb_iWidth, Pnl_fb.fb_iHeight);
    *piWidth  = Pnl_fb.fb_iWidth;
    *piHeight = Pnl_fb.fb_iHeight;

    /* The panel is taken. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* PNL_Show:                                                                */
/*                                                                          */
/* Linux: the frame blitted whole into the hidden page, then presented.     */
/* See panel.h.                                                             */
/*                                                                          */
/* Arguments:                                                               */
/*     pFrame  : the frame.                                                 */
/*     pFormat : its pixel format.                                          */
/*     iWidth  : its width.                                                 */
/*     iHeight : its height.                                                */
/*                                                                          */
/* Returns:                                                                 */
/*     void : the panel shows the frame.                                    */
/*--------------------------------------------------------------------------*/

void PNL_Show(const uint32_t *pFrame, const PIX_Format *pFormat, int iWidth, int iHeight)
{
    /* A full frame every time is simpler than tracking what changed, and */
    /* it happens only at the start and when the pressed look changes.   */
    FB_BlitRaw(&Pnl_fb, 0, 0, iWidth, iHeight, (const unsigned char *)pFrame, pFormat);
    FB_Present(&Pnl_fb);
}

/*--------------------------------------------------------------------------*/
/* PNL_Wait:                                                                */
/*                                                                          */
/* Linux: sleeps in ppoll() on the touchscreen with the stop signals open,  */
/* then reads what arrived.  See panel.h.                                   */
/*                                                                          */
/* Arguments:                                                               */
/*     iTimeoutMs : the longest to sleep, in ms.                            */
/*     pArrOut    : receives the events.                                    */
/*     iMaxOut    : its capacity.                                           */
/*     piCount    : out; how many were written.                             */
/*                                                                          */
/* Returns:                                                                 */
/*     PNL_enmWait : EVENTS, TIMEOUT, STOP or FAILED (logged).              */
/*--------------------------------------------------------------------------*/

PNL_enmWait PNL_Wait(int iTimeoutMs, INP_PointerEvent *pArrOut, int iMaxOut, int *piCount)
{
    struct pollfd   pfdTouch;                // the touchscreen, for ppoll()
    struct timespec tsWait;                  // the time given, as ppoll() takes it
    int             iRc;                     // ppoll()'s result
    int             iCount;                  // events from one read

    *piCount = 0;

    if (Pnl_bStop != 0)
    {   /* A stop arrived during an earlier sleep: report it again. */
        return(PNL_WAIT_STOP);
    }

    /* Sleep until the touchscreen has data, no longer than the time given. */
    pfdTouch.fd      = INP_GetFd(&Pnl_inp);
    pfdTouch.events  = POLLIN;
    pfdTouch.revents = 0;

    tsWait.tv_sec  = (time_t)(iTimeoutMs / 1000);
    tsWait.tv_nsec = (long)(iTimeoutMs % 1000) * 1000000L;

    /* ppoll() swaps in the mask the stop signals are open in for the       */
    /* length of the sleep alone, in one step with the sleep itself.        */
    /* Everywhere else they are blocked, so one that arrives before this    */
    /* call is held, not lost: it is delivered the moment this call opens   */
    /* the mask, and the call returns at once with EINTR.                   */
    iRc = ppoll(&pfdTouch, 1, &tsWait, &Pnl_setWait);

    if (iRc < 0)
    {   /* Interrupted, or a real error. */
        if (errno == EINTR)
        {   /* A signal: a stop if it was one of ours, otherwise nothing yet. */
            if (Pnl_bStop != 0)
            {   /* One of the stop signals. */
                return(PNL_WAIT_STOP);
            }

            return(PNL_WAIT_EVENTS);
        }

        LOG_Error("poll on the touchscreen failed: %s", strerror(errno));
        return(PNL_WAIT_FAILED);
    }

    if (iRc == 0)
    {   /* The time given ran out. */
        return(PNL_WAIT_TIMEOUT);
    }

    if ((pfdTouch.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0)
    {   /* The device went away. */
        LOG_Error("the touchscreen stopped responding");
        return(PNL_WAIT_FAILED);
    }

    /* The touch data, as pointer events in panel pixels; what does not fit */
    /* stays queued on the device, and the next sleep returns at once.      */
    iCount = INP_ReadEvents(&Pnl_inp, pArrOut, iMaxOut);

    if (iCount < 0)
    {   /* A read error (already logged by the input module). */
        return(PNL_WAIT_FAILED);
    }

    *piCount = iCount;

    /* Woke with touch data: the events read, possibly none that changed anything. */
    return(PNL_WAIT_EVENTS);
}

/*--------------------------------------------------------------------------*/
/* PNL_Blank:                                                               */
/*                                                                          */
/* Linux: BOTH pages cleared to opaque black and presented in turn.  See    */
/* panel.h.                                                                 */
/*                                                                          */
/* Arguments:                                                               */
/*     None.                                                                */
/*                                                                          */
/* Returns:                                                                 */
/*     void : both pages are black, the original front one on screen.      */
/*--------------------------------------------------------------------------*/

void PNL_Blank(void)
{
    /* Twice: each clear is of the hidden page, and each present shows it, */
    /* so after two both pages are black.  PNL_Close then pans back to the  */
    /* page that was showing at open, which may be either one.             */
    FB_Clear(&Pnl_fb);
    FB_Present(&Pnl_fb);
    FB_Clear(&Pnl_fb);
    FB_Present(&Pnl_fb);
}

/*--------------------------------------------------------------------------*/
/* PNL_Close:                                                               */
/*                                                                          */
/* Linux: the touchscreen, then the framebuffer, each only if open.  See    */
/* panel.h.                                                                 */
/*                                                                          */
/* Arguments:                                                               */
/*     None.                                                                */
/*                                                                          */
/* Returns:                                                                 */
/*     void : both devices are given back.                                  */
/*--------------------------------------------------------------------------*/

void PNL_Close(void)
{
    if (Pnl_bInpOpen)
    {   /* The touchscreen, its grab (if any) released. */
        INP_Close(&Pnl_inp);
        Pnl_bInpOpen = FALSE;
    }

    if (Pnl_bFbOpen)
    {   /* The framebuffer: panned back, the backlight and the board's      */
        /* mapping mode restored, unmapped and closed.                      */
        FB_Close(&Pnl_fb);
        Pnl_bFbOpen = FALSE;
    }
}

/*--------------------------------------------------------------------------*/
/* PNL_NowMs:                                                               */
/*                                                                          */
/* Linux: the monotonic clock.  See panel.h.                                */
/*                                                                          */
/* Arguments:                                                               */
/*     None.                                                                */
/*                                                                          */
/* Returns:                                                                 */
/*     long long : milliseconds since an arbitrary fixed point.             */
/*--------------------------------------------------------------------------*/

long long PNL_NowMs(void)
{
    struct timespec tsNow;                   // the clock reading

    /* The monotonic clock cannot fail with a valid clock id and pointer. */
    clock_gettime(CLOCK_MONOTONIC, &tsNow);

    /* Seconds and nanoseconds folded into one millisecond count. */
    return(((long long)tsNow.tv_sec * 1000LL) + ((long long)tsNow.tv_nsec / 1000000LL));
}

#endif
