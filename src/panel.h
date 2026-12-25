/*--------------------------------------------------------------------------*/
/* SPDX-License-Identifier: GPL-2.0-or-later                                */
/* Copyright (c) 2026 B. C. Services                                        */
/*                                                                          */
/* Licensed under the GNU General Public License version 2 or later --      */
/* see LICENSE beside this source.  GPL-2.0 full text in GPL-2.0.txt.       */
/*--------------------------------------------------------------------------*/
/* panel.h:                                                                 */
/*                                                                          */
/* The panel: the program's ONE interface to whatever it shows on and       */
/* listens to.  The program logic (main.c, and the form, PNG and font code  */
/* that compose a frame in memory) knows nothing of framebuffers, touch     */
/* devices, signals, windows or clocks; it opens the panel and learns its   */
/* size, shows finished frames, waits for pointer events, blanks the panel  */
/* and closes it.                                                           */
/*                                                                          */
/* panel.c holds the one split by operating system, chosen at build time   */
/* by the board (board.h):                                                  */
/*     the Linux boards  - the framebuffer (framebuffer.c), the evdev touch */
/*                         (input.c), the stop signals and ppoll();         */
/*     the Windows board - a test window of a size given on the command     */
/*                         line, the mouse as the finger, the window's      */
/*                         close and Ctrl+C as the stop.                    */
/* There is one panel per process, so its state is panel.c's own and this  */
/* header carries no platform type.                                         */
/*--------------------------------------------------------------------------*/

#ifndef FBMORDEN_PANEL_H
#define FBMORDEN_PANEL_H

#include <stdint.h>

#include "fbmorden.h"
#include "input.h"
#include "pixfmt.h"

/*--------------------------------------------------------------------------*/
/* PNL_enmWait: what ended one PNL_Wait - documentation table.               */
/*--------------------------------------------------------------------------*/

typedef enum
{
    PNL_WAIT_EVENTS,                         // woke with pointer events (*piCount of them, possibly 0)
    PNL_WAIT_TIMEOUT,                        // the time given ran out with nothing to report
    PNL_WAIT_STOP,                           // a stop was asked for (a signal; on Windows, the window closed or Ctrl+C)
    PNL_WAIT_FAILED                          // the touch device failed (logged); nothing more will come
} PNL_enmWait;

/*--------------------------------------------------------------------------*/
/* PNL_Open:                                                                */
/*                                                                          */
/* Takes the panel: on a Linux board installs the stop signals and blocks   */
/* them (they are opened only inside PNL_Wait), opens the framebuffer and   */
/* the touchscreen, takes the grab if --grab asked, and lights a dark       */
/* backlight; on Windows opens the test window at --window's size (the      */
/* reference panel's 532x300 when not given).  On failure everything it     */
/* opened is closed again, so the caller has nothing to release.            */
/*                                                                          */
/* Arguments:                                                               */
/*     pConfig   : the command line's choices (device paths, rotation,      */
/*                 grab, window size).                                      */
/*     piWidth   : out; the panel's width in pixels.                        */
/*     piHeight  : out; its height.                                         */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS with the panel taken, or FAILURE (logged): nothing     */
/*           could be shown or nothing could be touched.                    */
/*--------------------------------------------------------------------------*/

int PNL_Open(const FBM_Config *pConfig, int *piWidth, int *piHeight);

/*--------------------------------------------------------------------------*/
/* PNL_Show:                                                                */
/*                                                                          */
/* Puts one whole frame on the panel: copied (converted where its pixel     */
/* format differs) into the display, then made visible - on a page-flipped  */
/* framebuffer by a present, on Windows by a repaint.                       */
/*                                                                          */
/* Arguments:                                                               */
/*     pFrame   : the frame, iWidth x iHeight pixels, rows packed.          */
/*     pFormat  : the frame's pixel format.                                 */
/*     iWidth   : its width (the panel's).                                  */
/*     iHeight  : its height (the panel's).                                 */
/*                                                                          */
/* Returns:                                                                 */
/*     void : the panel shows the frame (a refused present is logged).      */
/*--------------------------------------------------------------------------*/

void PNL_Show(const uint32_t *pFrame, const PIX_Format *pFormat, int iWidth, int iHeight);

/*--------------------------------------------------------------------------*/
/* PNL_Wait:                                                                */
/*                                                                          */
/* Sleeps until there are pointer events, a stop, or iTimeoutMs has        */
/* passed, whichever is first, and hands back up to iMaxOut events in      */
/* order; any beyond that stay queued for the next call, which returns     */
/* them at once.  The events are in panel pixels, bit 0 of the mask set    */
/* while the finger (or the left mouse button) is down.                    */
/*                                                                          */
/* Arguments:                                                               */
/*     iTimeoutMs : the longest to sleep, in ms.                            */
/*     pArrOut    : receives the events.                                    */
/*     iMaxOut    : its capacity.                                           */
/*     piCount    : out; how many were written (0 unless EVENTS).          */
/*                                                                          */
/* Returns:                                                                 */
/*     PNL_enmWait : what ended the wait (the table above).                 */
/*--------------------------------------------------------------------------*/

PNL_enmWait PNL_Wait(int iTimeoutMs, INP_PointerEvent *pArrOut, int iMaxOut, int *piCount);

/*--------------------------------------------------------------------------*/
/* PNL_Blank:                                                               */
/*                                                                          */
/* Leaves the panel opaque black - on a page-flipped framebuffer BOTH       */
/* pages, since PNL_Close pans back to the page that was showing at open    */
/* and it must not come back holding the prompt.                            */
/*                                                                          */
/* Arguments:                                                               */
/*     None.                                                                */
/*                                                                          */
/* Returns:                                                                 */
/*     void : the panel shows black.                                        */
/*--------------------------------------------------------------------------*/

void PNL_Blank(void);

/*--------------------------------------------------------------------------*/
/* PNL_Close:                                                               */
/*                                                                          */
/* Gives the panel back: on a Linux board the touchscreen (its grab         */
/* released) and the framebuffer (panned back, the backlight and the        */
/* board's mapping mode restored); on Windows the window and its bitmap.    */
/* Safe after a failed PNL_Open.                                            */
/*                                                                          */
/* Arguments:                                                               */
/*     None.                                                                */
/*                                                                          */
/* Returns:                                                                 */
/*     void : everything PNL_Open took is released.                         */
/*--------------------------------------------------------------------------*/

void PNL_Close(void);

/*--------------------------------------------------------------------------*/
/* PNL_NowMs:                                                               */
/*                                                                          */
/* A monotonic clock in milliseconds, the one the timeout is measured on -  */
/* never the wall clock, which can jump (a device with no network often     */
/* boots with the wrong date and has it corrected while the prompt is up).  */
/*                                                                          */
/* Arguments:                                                               */
/*     None.                                                                */
/*                                                                          */
/* Returns:                                                                 */
/*     long long : milliseconds since an arbitrary fixed point.             */
/*--------------------------------------------------------------------------*/

long long PNL_NowMs(void);

#endif // FBMORDEN_PANEL_H
