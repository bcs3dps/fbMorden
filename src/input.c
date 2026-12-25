/*----------------------------------------------------------------------------*/
/* SPDX-License-Identifier: GPL-2.0-or-later                                  */
/* Copyright (c) 2026 B. C. Services                                          */
/*                                                                            */
/* Licensed under the GNU General Public License version 2 or later --        */
/* see LICENSE beside this source.  GPL-2.0 full text in GPL-2.0.txt.         */
/*----------------------------------------------------------------------------*/
/* input.c:                                                                   */
/*                                                                            */
/* Implementation of the evdev touchscreen reader declared in input.h.        */
/* Raw device axes are read once at open (EVIOCGABS) and every touch packet   */
/* is normalized into that range, rotated per the configured orientation, and */
/* scaled to framebuffer pixels.  Both the single-touch and multitouch-B      */
/* event vocabularies are handled; slot 0 is the pointer.  A kernel overrun   */
/* (SYN_DROPPED) is recovered by reading the contact's state back from the    */
/* device, so a lift lost in it is still reported.                            */
/*----------------------------------------------------------------------------*/

#include "input.h"
#include "log.h"
#include "fbmorden.h"

#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdint.h>

#include <sys/ioctl.h>
#include <linux/input.h>

/*---------------------------------------------------------------------------*/
/* Bit-array helpers for the EVIOCGBIT capability queries.  The kernel       */
/* returns capability bitmaps as arrays of unsigned long; INP_TESTBIT checks */
/* whether a given code's bit is set.                                        */
/*---------------------------------------------------------------------------*/

#define INP_BITS_PER_LONG   (sizeof(unsigned long) * 8)                                                  // bits in one word
#define INP_NLONGS(nbits)   (((nbits) + INP_BITS_PER_LONG - 1) / INP_BITS_PER_LONG)                      // words for nbits
#define INP_TESTBIT(bit, arr) (((arr)[(bit) / INP_BITS_PER_LONG] >> ((bit) % INP_BITS_PER_LONG)) & 1UL)  // nonzero when bit is set in the array

/*--------------------------------------------------------------------------*/
/* File-private functions declared ahead, where a caller comes before the   */
/* definition - documentation table.                                        */
/*--------------------------------------------------------------------------*/

static int Inp_ReadState(INP_Device *pInp);   // read the contact's state back from the device (INP_Open, and after an overrun)

/*---------------------------------------------------------------------------*/
/* INP_DeviceIsTouch:                                                        */
/*                                                                           */
/* Reports whether an already-open event fd looks like a touchscreen.  Every */
/* candidate must support EV_ABS with ABS_X or ABS_MT_POSITION_X.  On the    */
/* STRICT pass it must also carry a touch signature: INPUT_PROP_DIRECT (the  */
/* surface is the display, per the kernel's input properties) or a BTN_TOUCH */
/* capability (the contact button every touch driver emits).  Without that   */
/* an accelerometer or a joystick would pass, which is why the strict pass   */
/* runs first and the loose one only if nothing declared itself.  Local.     */
/*                                                                           */
/* Arguments:                                                                */
/*     iFd     : an open event device fd.                                    */
/*     bStrict : TRUE to require the touch signature as well as the axes.    */
/*                                                                           */
/* Returns:                                                                  */
/*     int : TRUE if it qualifies on this pass, else FALSE.                  */
/*---------------------------------------------------------------------------*/

static int INP_DeviceIsTouch(int iFd, int bStrict)
{
    unsigned long arrEvBits[INP_NLONGS(EV_MAX)];         // supported event types
    unsigned long arrAbsBits[INP_NLONGS(ABS_MAX)];       // supported ABS axes
    unsigned long arrKeyBits[INP_NLONGS(KEY_MAX)];       // supported keys/buttons (BTN_TOUCH lives here)
    unsigned long arrProps[INP_NLONGS(INPUT_PROP_MAX)];  // device properties (INPUT_PROP_DIRECT)

    /* Query the set of event types this device emits. */
    memset(arrEvBits, 0, sizeof(arrEvBits));

    if (ioctl(iFd, EVIOCGBIT(0, sizeof(arrEvBits)), arrEvBits) < 0)
    {   /* Cannot even query capabilities; not a candidate. */
        return(FALSE);
    }

    if (INP_TESTBIT(EV_ABS, arrEvBits) == 0)
    {   /* No absolute axes: a keyboard or mouse, not a touch panel. */
        return(FALSE);
    }

    /* Query which absolute axes it carries. */
    memset(arrAbsBits, 0, sizeof(arrAbsBits));

    if (ioctl(iFd, EVIOCGBIT(EV_ABS, sizeof(arrAbsBits)), arrAbsBits) < 0)
    {   /* ABS supported but the axis map was unreadable; skip it. */
        return(FALSE);
    }

    if ((INP_TESTBIT(ABS_MT_POSITION_X, arrAbsBits) == 0) &&
        (INP_TESTBIT(ABS_X, arrAbsBits) == 0))
    {   /* ABS device with no positional X (e.g. a jog dial); not what we want. */
        return(FALSE);
    }

    if (bStrict == FALSE)
    {   /* Loose pass: any absolute-positioning device qualifies. */
        return(TRUE);
    }

    /* Strict pass: a touch panel also DECLARES itself.  INPUT_PROP_DIRECT    */
    /* means the surface is the display itself (a touchscreen, not a tablet   */
    /* or trackpad); BTN_TOUCH is the contact button every touch driver       */
    /* emits.  Either is enough; an accelerometer or joystick has neither.    */
    memset(arrProps, 0, sizeof(arrProps));

    if ((ioctl(iFd, EVIOCGPROP(sizeof(arrProps)), arrProps) >= 0) &&
        (INP_TESTBIT(INPUT_PROP_DIRECT, arrProps) != 0))
    {   /* Declares a direct-input surface: a touchscreen. */
        return(TRUE);
    }

    memset(arrKeyBits, 0, sizeof(arrKeyBits));

    if ((ioctl(iFd, EVIOCGBIT(EV_KEY, sizeof(arrKeyBits)), arrKeyBits) >= 0) &&
        (INP_TESTBIT(BTN_TOUCH, arrKeyBits) != 0))
    {   /* Emits the touch contact button: a touchscreen. */
        return(TRUE);
    }

    /* Absolute axes but no touch signature: not accepted on the strict pass. */
    return(FALSE);
}

/*--------------------------------------------------------------------------*/
/* INP_AutoDetect:                                                          */
/*                                                                          */
/* Scans /dev/input/event0..31 for a touchscreen and copies its path into   */
/* the caller's buffer.  Two passes: the first accepts only a device with a */
/* touch signature (see INP_DeviceIsTouch), the second any device with an   */
/* absolute X axis, so an odd driver still works while a sensor cannot      */
/* outrank a real panel.  Used when no --input path was given.  Local.      */
/*                                                                          */
/* Arguments:                                                               */
/*     pOutPath : buffer to receive the chosen device path.                 */
/*     iOutLen  : size of pOutPath.                                         */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS with pOutPath set, or FAILURE if none was found.       */
/*--------------------------------------------------------------------------*/

static int INP_AutoDetect(char *pOutPath, size_t iOutLen)
{
    char sPath[64];                            // candidate device path
    int  iFd;                                  // candidate fd
    int  bIsTouch;                             // classification result
    int  iPass;                                // 0 = strict (touch signature), 1 = loose (any ABS+X)
    int  i;

    for (iPass = 0; iPass < 2; iPass++)
    {   /* Strict pass first; the loose pass runs only if nothing declared itself. */
        for (i = 0; i < 32; i++)
        {   /* Probe each event node in turn; the first match on this pass wins. */
            snprintf(sPath, sizeof(sPath), "/dev/input/event%d", i);

            iFd = open(sPath, O_RDONLY | O_NONBLOCK);

            if (iFd < 0)
            {   /* No such node (or no permission); move on. */
                continue;
            }

            bIsTouch = INP_DeviceIsTouch(iFd, (iPass == 0) ? TRUE : FALSE);
            close(iFd);

            if (bIsTouch != FALSE)
            {   /* Found one: hand its path back to the caller. */
                snprintf(pOutPath, iOutLen, "%s", sPath);

                if (iPass == 0)
                {   /* Matched on the touch signature: the confident case. */
                    LOG_Info("autodetected touch device %s (touch signature)", sPath);
                }
                else
                {   /* Matched only on absolute axes: say so, in case it is wrong. */
                    LOG_Warn("autodetected %s by absolute axes only (no touch signature)", sPath);
                }

                return(SUCCESS);
            }
        }
    }

    LOG_Error("no touchscreen device found under /dev/input/event*");
    /* No node matched on either pass; there is no device to hand back. */
    return(FAILURE);
}

/*----------------------------------------------------------------------------*/
/* INP_QueryAxis:                                                             */
/*                                                                            */
/* Reads the min/max of one absolute axis, preferring the multitouch axis and */
/* falling back to the single-touch axis.  Local to this file.                */
/*                                                                            */
/* Arguments:                                                                 */
/*     iFd     : open device fd.                                              */
/*     iMtCode : the multitouch axis code (ABS_MT_POSITION_X/Y).              */
/*     iStCode : the single-touch axis code (ABS_X/Y).                        */
/*     piMin   : out; axis minimum.                                           */
/*     piMax   : out; axis maximum.                                           */
/*                                                                            */
/* Returns:                                                                   */
/*     int : SUCCESS if a usable range was read (max > min), else FAILURE.    */
/*----------------------------------------------------------------------------*/

static int INP_QueryAxis(int iFd, int iMtCode, int iStCode, int *piMin, int *piMax)
{
    struct input_absinfo abs;                  // kernel axis descriptor

    /* Prefer the multitouch axis range when the device reports one. */
    if (ioctl(iFd, EVIOCGABS(iMtCode), &abs) == 0)
    {   /* A usable range needs max strictly above min. */
        if (abs.maximum > abs.minimum)
        {   /* Multitouch axis is calibrated; take it. */
            *piMin = abs.minimum;
            *piMax = abs.maximum;
            return(SUCCESS);
        }
    }

    /* Fall back to the single-touch axis. */
    if (ioctl(iFd, EVIOCGABS(iStCode), &abs) == 0)
    {   /* Same usability test on the fallback axis. */
        if (abs.maximum > abs.minimum)
        {   /* Single-touch axis is calibrated; take it. */
            *piMin = abs.minimum;
            *piMax = abs.maximum;
            return(SUCCESS);
        }
    }

    /* Neither axis gave a usable range. */
    return(FAILURE);
}

/*--------------------------------------------------------------------------*/
/* INP_LogDeviceName:                                                       */
/*                                                                          */
/* Logs the driver-reported name of an open event device (EVIOCGNAME) next  */
/* to its path, so a wrong autodetect pick is visible in the log instead of */
/* showing up only as touches that land nowhere.  Local to this file.       */
/*                                                                          */
/* Arguments:                                                               */
/*     iFd   : open event device fd.                                        */
/*     sPath : the path it was opened from, for the log line.               */
/*                                                                          */
/* Returns:                                                                 */
/*     void : writes one info line.                                         */
/*--------------------------------------------------------------------------*/

static void INP_LogDeviceName(int iFd, const char *sPath)
{
    char sName[80];                            // driver-reported device name

    /* EVIOCGNAME fills up to the given length; leave one byte for the NUL   */
    /* in case the name is exactly that long.                                */
    memset(sName, 0, sizeof(sName));

    if (ioctl(iFd, EVIOCGNAME(sizeof(sName) - 1), sName) < 0)
    {   /* No name available; say so rather than print an empty string. */
        snprintf(sName, sizeof(sName), "%s", "(unnamed)");
    }

    LOG_Info("touch device %s reports itself as '%s'", sPath, sName);
}

/*--------------------------------------------------------------------------*/
/* INP_Open:                                                                */
/*                                                                          */
/* Resolves the device, opens it non-blocking, logs the driver's name for   */
/* the device, reads the axis ranges and stores the mapping parameters.     */
/* See input.h for the contract.                                            */
/*                                                                          */
/* Arguments:                                                               */
/*     pInp     : device to populate.                                       */
/*     sPath    : device path, or "" to autodetect.                         */
/*     iScreenW : framebuffer width.                                        */
/*     iScreenH : framebuffer height.                                       */
/*     iRotate  : rotation applied to touch.                                */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS or FAILURE.                                            */
/*--------------------------------------------------------------------------*/

int INP_Open(INP_Device *pInp, const char *sPath, int iScreenW, int iScreenH,
             int iRotate)
{
    char sResolved[64];                        // path actually opened

    /* Zero the struct so every field has a defined starting value. */
    memset(pInp, 0, sizeof(*pInp));
    pInp->inp_iFd = -1;

    /* Resolve the device path: explicit path if given, else autodetect. */
    if ((sPath != NULL) && (sPath[0] != '\0'))
    {   /* Caller named a specific node. */
        snprintf(sResolved, sizeof(sResolved), "%s", sPath);
    }
    else
    {   /* No path: scan for a touchscreen. */
        if (INP_AutoDetect(sResolved, sizeof(sResolved)) != SUCCESS)
        {   /* Nothing usable found; the reason was logged. */
            return(FAILURE);
        }
    }

    /* Open non-blocking so INP_ReadEvents can drain to EAGAIN and stop. */
    pInp->inp_iFd = open(sResolved, O_RDONLY | O_NONBLOCK);

    if (pInp->inp_iFd < 0)
    {   /* Device vanished between detect and open, or no permission. */
        LOG_Error("open('%s') failed: %s", sResolved, strerror(errno));
        return(FAILURE);
    }

    /* Say which driver this is, so a wrong pick is visible before it is used. */
    INP_LogDeviceName(pInp->inp_iFd, sResolved);

    /* Read the raw axis ranges used to normalize touch coordinates. */
    if (INP_QueryAxis(pInp->inp_iFd, ABS_MT_POSITION_X, ABS_X,
                      &pInp->inp_iAbsXMin, &pInp->inp_iAbsXMax) != SUCCESS)
    {   /* Without a calibrated X range the mapping cannot work. */
        LOG_Error("could not read a usable X axis range from %s", sResolved);
        close(pInp->inp_iFd);
        pInp->inp_iFd = -1;
        return(FAILURE);
    }

    if (INP_QueryAxis(pInp->inp_iFd, ABS_MT_POSITION_Y, ABS_Y,
                      &pInp->inp_iAbsYMin, &pInp->inp_iAbsYMax) != SUCCESS)
    {   /* Same for Y. */
        LOG_Error("could not read a usable Y axis range from %s", sResolved);
        close(pInp->inp_iFd);
        pInp->inp_iFd = -1;
        return(FAILURE);
    }

    /* Store the mapping geometry. */
    pInp->inp_iScreenW = iScreenW;
    pInp->inp_iScreenH = iScreenH;
    pInp->inp_iRotate  = iRotate;
    pInp->inp_iCurSlot = 0;                     // slot 0 until the device or an ABS_MT_SLOT says otherwise

    /* The contact as it stands now, read from the device: the current slot */
    /* (the one the next position events will name), the position, and     */
    /* whether a finger is down.  A finger already down - a hand resting on */
    /* the panel as the prompt appears - is ignored until it lifts: counted */
    /* as a press, its lift would choose whatever button it rests on, with  */
    /* nobody having chosen it.  A device that answers none of the queries  */
    /* leaves the contact up, the state the stream then builds on.          */
    if ((Inp_ReadState(pInp) == SUCCESS) && pInp->inp_bPressed)
    {   /* A finger is on the panel already: wait for it to lift. */
        pInp->inp_bWaitLift = TRUE;
        LOG_Info("a finger is already on the touchscreen; it is ignored until it lifts");
    }

    LOG_Info("touch %s: X[%d..%d] Y[%d..%d] -> %dx%d rotate %d",
             sResolved, pInp->inp_iAbsXMin, pInp->inp_iAbsXMax,
             pInp->inp_iAbsYMin, pInp->inp_iAbsYMax, iScreenW, iScreenH, iRotate);

    /* Device is open and calibrated. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* INP_Grab:                                                                */
/*                                                                          */
/* Takes the device exclusively.  See input.h.                              */
/*                                                                          */
/* Arguments:                                                               */
/*     pInp : the open device.                                              */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS or FAILURE.                                            */
/*--------------------------------------------------------------------------*/

int INP_Grab(INP_Device *pInp)
{
    /* EVIOCGRAB's argument is the request itself: non-zero takes the      */
    /* grab, zero releases it.  The grab belongs to this open file, so the */
    /* kernel also drops it if the program dies without releasing it.      */
    if (ioctl(pInp->inp_iFd, EVIOCGRAB, 1) != 0)
    {   /* Refused: most often another program already holds the device. */
        LOG_Error("could not take the touchscreen exclusively (EVIOCGRAB): %s", strerror(errno));
        return(FAILURE);
    }

    pInp->inp_bGrabbed = TRUE;
    LOG_Info("touchscreen held exclusively until exit");

    /* Held: no other reader sees its events now. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* INP_Close:                                                               */
/*                                                                          */
/* Releases a grab, then closes the device fd.  See input.h.                */
/*                                                                          */
/* Arguments:                                                               */
/*     pInp : device to release.                                            */
/*                                                                          */
/* Returns:                                                                 */
/*     void : leaves the device closed.                                     */
/*--------------------------------------------------------------------------*/

void INP_Close(INP_Device *pInp)
{
    if (pInp->inp_bGrabbed)
    {   /* Hand the device back before closing, so the release is a step of */
        /* its own rather than a side effect of the close (which would also */
        /* release it).  Best effort: the close below releases it anyway.   */
        ioctl(pInp->inp_iFd, EVIOCGRAB, 0);
        pInp->inp_bGrabbed = FALSE;
    }

    if (pInp->inp_iFd >= 0)
    {   /* Only close a real descriptor. */
        close(pInp->inp_iFd);
        pInp->inp_iFd = -1;
    }
}

/*--------------------------------------------------------------------------*/
/* INP_GetFd:                                                               */
/*                                                                          */
/* Accessor for the control loop's poll set.  See input.h.                  */
/*                                                                          */
/* Arguments:                                                               */
/*     pInp : device.                                                       */
/*                                                                          */
/* Returns:                                                                 */
/*     int : the event fd.                                                  */
/*--------------------------------------------------------------------------*/

int INP_GetFd(const INP_Device *pInp)
{
    /* The control loop needs this to add the device to its poll array. */
    return(pInp->inp_iFd);
}

/*--------------------------------------------------------------------------*/
/* INP_Clampi:                                                              */
/*                                                                          */
/* Clamps an integer to an inclusive range.  Local helper for the mapping.  */
/*                                                                          */
/* Arguments:                                                               */
/*     iVal : value to clamp.                                               */
/*     iLo  : lower bound.                                                  */
/*     iHi  : upper bound.                                                  */
/*                                                                          */
/* Returns:                                                                 */
/*     int : iVal confined to [iLo, iHi].                                   */
/*--------------------------------------------------------------------------*/

static int INP_Clampi(int iVal, int iLo, int iHi)
{
    if (iVal < iLo)
    {   /* Below the range: pin to the low bound. */
        return(iLo);
    }

    if (iVal > iHi)
    {   /* Above the range: pin to the high bound. */
        return(iHi);
    }

    /* Already inside the range. */
    return(iVal);
}

/*--------------------------------------------------------------------------*/
/* INP_MapToScreen:                                                         */
/*                                                                          */
/* Normalizes the latest raw contact coordinates into [0,1], applies the    */
/* configured rotation, scales to framebuffer pixels and clamps.  The       */
/* rotation set is the four right angles clockwise; the value for the       */
/* panel is passed as --rotate.  Local to this file.                        */
/*                                                                          */
/* Arguments:                                                               */
/*     pInp : device holding the raw coords, ranges, geometry and rotation. */
/*     piX  : out; mapped framebuffer x.                                    */
/*     piY  : out; mapped framebuffer y.                                    */
/*                                                                          */
/* Returns:                                                                 */
/*     void : writes the mapped coordinates.                                */
/*--------------------------------------------------------------------------*/

static void INP_MapToScreen(const INP_Device *pInp, int *piX, int *piY)
{
    double dNormX;                             // raw x normalized to [0,1]
    double dNormY;                             // raw y normalized to [0,1]
    int    iRangeX;                            // raw x span
    int    iRangeY;                            // raw y span
    int    iSx;                                // mapped screen x
    int    iSy;                                // mapped screen y

    /* Guard the axis spans so a mis-read range cannot divide by zero. */
    iRangeX = pInp->inp_iAbsXMax - pInp->inp_iAbsXMin;
    iRangeY = pInp->inp_iAbsYMax - pInp->inp_iAbsYMin;

    if (iRangeX <= 0)
    {   /* Degenerate X range: treat everything as the left edge. */
        dNormX = 0.0;
    }
    else
    {   /* Normal case: fraction of the way across the raw span. */
        dNormX = (double)(pInp->inp_iRawX - pInp->inp_iAbsXMin) / (double)iRangeX;
    }

    if (iRangeY <= 0)
    {   /* Degenerate Y range: treat everything as the top edge. */
        dNormY = 0.0;
    }
    else
    {   /* Normal case. */
        dNormY = (double)(pInp->inp_iRawY - pInp->inp_iAbsYMin) / (double)iRangeY;
    }

    /* Apply the panel rotation.  These four transforms are a consistent    */
    /* clockwise set; the one matching the physical mount is chosen live.   */
    if (pInp->inp_iRotate == 90)
    {   /* 90 degrees clockwise. */
        iSx = (int)(dNormY * (double)(pInp->inp_iScreenW - 1));
        iSy = (int)((1.0 - dNormX) * (double)(pInp->inp_iScreenH - 1));
    }
    else if (pInp->inp_iRotate == 180)
    {   /* 180 degrees. */
        iSx = (int)((1.0 - dNormX) * (double)(pInp->inp_iScreenW - 1));
        iSy = (int)((1.0 - dNormY) * (double)(pInp->inp_iScreenH - 1));
    }
    else if (pInp->inp_iRotate == 270)
    {   /* 270 degrees clockwise. */
        iSx = (int)((1.0 - dNormY) * (double)(pInp->inp_iScreenW - 1));
        iSy = (int)(dNormX * (double)(pInp->inp_iScreenH - 1));
    }
    else
    {   /* 0 degrees (default and the unrecognised-value fallback). */
        iSx = (int)(dNormX * (double)(pInp->inp_iScreenW - 1));
        iSy = (int)(dNormY * (double)(pInp->inp_iScreenH - 1));
    }

    /* Confine to the visible screen regardless of any raw out-of-range value. */
    *piX = INP_Clampi(iSx, 0, pInp->inp_iScreenW - 1);
    *piY = INP_Clampi(iSy, 0, pInp->inp_iScreenH - 1);
}

/*--------------------------------------------------------------------------*/
/* INP_Finalize:                                                            */
/*                                                                          */
/* Called on each SYN_REPORT: maps the current contact, and if the mapped   */
/* position or button differs from the last emitted state, appends one      */
/* pointer event - except while a contact found down at open is waiting to */
/* lift, when it appends nothing.  Local to this file.                      */
/*                                                                          */
/* Arguments:                                                               */
/*     pInp    : device with the accumulated packet state.                  */
/*     pArrOut : output array to append to.                                 */
/*     iMaxOut : capacity of pArrOut.                                       */
/*     piCount : in/out count of events already written.                    */
/*                                                                          */
/* Returns:                                                                 */
/*     void : may append one event and update the last-emitted state.       */
/*--------------------------------------------------------------------------*/

static void INP_Finalize(INP_Device *pInp, INP_PointerEvent *pArrOut, int iMaxOut,
                         int *piCount)
{
    int iX;                                    // mapped x this packet
    int iY;                                    // mapped y this packet
    int iButton;                               // button mask this packet

    if (pInp->inp_bWaitLift)
    {   /* The contact found down at open has not been seen to lift: none */
        /* of its packets is reported, so it can neither press a button   */
        /* nor, lifting, choose one.                                      */
        if (!pInp->inp_bPressed)
        {   /* It has lifted now: from the next packet on, contacts count. */
            pInp->inp_bWaitLift = FALSE;
        }

        return;
    }

    /* Map the latest raw contact position to the screen. */
    INP_MapToScreen(pInp, &iX, &iY);

    /* Button mask bit 0 tracks the finger-down state. */
    if (pInp->inp_bPressed != FALSE)
    {   /* A finger is down: bit 0 set. */
        iButton = 1;
    }
    else
    {   /* No finger down: no bits set. */
        iButton = 0;
    }

    if ((pInp->inp_bHaveLast != FALSE) &&
        (iX == pInp->inp_iLastX) &&
        (iY == pInp->inp_iLastY) &&
        (iButton == pInp->inp_iLastButton))
    {   /* No change since the last emitted event: nothing to send. */
        return;
    }

    if (*piCount < iMaxOut)
    {   /* Room in the caller's array: record this pointer event.  A guard     */
        /* only - INP_ReadEvents never reads more raw events than there are  */
        /* free slots, so a SYN_REPORT always finds room.                    */
        pArrOut[*piCount].pe_iX          = iX;
        pArrOut[*piCount].pe_iY          = iY;
        pArrOut[*piCount].pe_iButtonMask = iButton;
        (*piCount)++;
    }

    /* Remember this state so the next SYN_REPORT can detect a change. */
    pInp->inp_iLastX      = iX;
    pInp->inp_iLastY      = iY;
    pInp->inp_iLastButton = iButton;
    pInp->inp_bHaveLast   = TRUE;
}

/*--------------------------------------------------------------------------*/
/* Inp_ReadState:                                                           */
/*                                                                          */
/* Reads the tracked contact's state back from the device itself - whether  */
/* it is down, where it is, and which multitouch slot is current - rather   */
/* than from the event stream.  Two callers need that: INP_Open, which has  */
/* seen no stream yet and must know whether a finger is already down; and   */
/* the reader after the kernel reports an overrun (SYN_DROPPED), when the   */
/* stream cannot be trusted - events were lost, a lift among them perhaps,  */
/* and only the device knows the truth now.  The answer is the state the    */
/* stream would have left had nothing been lost.  Local.                    */
/*                                                                          */
/* Arguments:                                                               */
/*     pInp : the open device; its contact state is overwritten with what   */
/*            the device reports.                                           */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS when the press state was read (the position too, where */
/*           the device gives it), or FAILURE when the device answered none */
/*           of the queries - the state is then left as it was.             */
/*--------------------------------------------------------------------------*/

static int Inp_ReadState(INP_Device *pInp)
{
    struct input_absinfo absInfo;                          // one axis's current value, from EVIOCGABS
    unsigned long        arrKeyBits[INP_NLONGS(KEY_MAX)];  // the keys the device has
    unsigned long        arrKeyDown[INP_NLONGS(KEY_MAX)];  // the keys down now
    int32_t              aiSlot[2];                        // EVIOCGMTSLOTS: [0] the code asked, [1] slot 0's value
    int                  bMulti;                           // TRUE when the device answered as a multitouch-B device
    int                  bSlotDown;                        // slot 0's contact down, from its tracking id
    int                  bHaveTouchKey;                    // TRUE when the device has BTN_TOUCH

    /* Multitouch first: slot 0's tracking id.  EVIOCGMTSLOTS writes the     */
    /* values of as many slots as the buffer after the code word holds, so  */
    /* a buffer of one value asks for slot 0 alone.  The kernel refuses it  */
    /* outright on a device with no slots, which makes it the test of       */
    /* whether this is a multitouch-B device at all - EVIOCGABS is no such  */
    /* test, since it answers zeros for an axis the device does not have.   */
    bMulti    = FALSE;
    bSlotDown = FALSE;
    aiSlot[0] = ABS_MT_TRACKING_ID;
    aiSlot[1] = -1;

    if (ioctl(pInp->inp_iFd, EVIOCGMTSLOTS(sizeof(aiSlot)), aiSlot) == 0)
    {   /* A multitouch-B device: slot 0 holds a contact unless its id is -1. */
        bMulti = TRUE;

        if (aiSlot[1] != -1)
        {   /* A tracking id is assigned: a finger is on slot 0. */
            bSlotDown = TRUE;
        }

        /* Slot 0's position, each axis asked the same way.  A refusal here */
        /* is not expected once the tracking id was answered; the position  */
        /* then keeps its last value from the stream.                       */
        aiSlot[0] = ABS_MT_POSITION_X;

        if (ioctl(pInp->inp_iFd, EVIOCGMTSLOTS(sizeof(aiSlot)), aiSlot) == 0)
        {   /* Slot 0's x as the device holds it now. */
            pInp->inp_iRawX = aiSlot[1];
        }

        aiSlot[0] = ABS_MT_POSITION_Y;

        if (ioctl(pInp->inp_iFd, EVIOCGMTSLOTS(sizeof(aiSlot)), aiSlot) == 0)
        {   /* Slot 0's y. */
            pInp->inp_iRawY = aiSlot[1];
        }

        /* The current slot - the one the next position events will name   */
        /* until an ABS_MT_SLOT changes it - is ABS_MT_SLOT's value.         */
        if (ioctl(pInp->inp_iFd, EVIOCGABS(ABS_MT_SLOT), &absInfo) == 0)
        {   /* The slot the kernel will report into next. */
            pInp->inp_iCurSlot = absInfo.value;
        }
    }
    else
    {   /* No slots: a single-touch device, its position on ABS_X / ABS_Y. */
        if (ioctl(pInp->inp_iFd, EVIOCGABS(ABS_X), &absInfo) == 0)
        {   /* The contact's x as the device holds it now. */
            pInp->inp_iRawX = absInfo.value;
        }

        if (ioctl(pInp->inp_iFd, EVIOCGABS(ABS_Y), &absInfo) == 0)
        {   /* Its y. */
            pInp->inp_iRawY = absInfo.value;
        }
    }

    /* The press.  The stream sets the pressed state from BTN_TOUCH and from */
    /* slot 0's tracking id alike, and a driver that sends both sends        */
    /* BTN_TOUCH after the slots in each packet, so BTN_TOUCH is what the    */
    /* stream leaves in force; reading it back gives the same answer.  A     */
    /* device without the key falls back on slot 0's tracking id.            */
    memset(arrKeyBits, 0, sizeof(arrKeyBits));
    bHaveTouchKey = FALSE;

    if ((ioctl(pInp->inp_iFd, EVIOCGBIT(EV_KEY, sizeof(arrKeyBits)), arrKeyBits) >= 0) &&
        (INP_TESTBIT(BTN_TOUCH, arrKeyBits) != 0))
    {   /* The device has the contact button. */
        bHaveTouchKey = TRUE;
    }

    memset(arrKeyDown, 0, sizeof(arrKeyDown));

    if (bHaveTouchKey && (ioctl(pInp->inp_iFd, EVIOCGKEY(sizeof(arrKeyDown)), arrKeyDown) >= 0))
    {   /* The contact button's state now is the press state. */
        if (INP_TESTBIT(BTN_TOUCH, arrKeyDown) != 0)
        {   /* Down. */
            pInp->inp_bPressed = TRUE;
        }
        else
        {   /* Up. */
            pInp->inp_bPressed = FALSE;
        }

        /* The press, and the position where the device gave it, are read. */
        return(SUCCESS);
    }

    if (bMulti)
    {   /* No contact button to ask: slot 0's tracking id decides. */
        pInp->inp_bPressed = bSlotDown;
        return(SUCCESS);
    }

    /* Neither the contact button nor a slot could be read: the press state */
    /* is unknown, and the last state from the stream is left standing.    */
    return(FAILURE);
}

/*----------------------------------------------------------------------------*/
/* INP_ReadEvents:                                                            */
/*                                                                            */
/* Drains and interprets pending evdev events.  See input.h for the contract. */
/*                                                                            */
/* Arguments:                                                                 */
/*     pInp    : open device.                                                 */
/*     pArrOut : output pointer-event array.                                  */
/*     iMaxOut : capacity of pArrOut.                                         */
/*                                                                            */
/* Returns:                                                                   */
/*     int : number of pointer events written, or -1 on device error.         */
/*----------------------------------------------------------------------------*/

int INP_ReadEvents(INP_Device *pInp, INP_PointerEvent *pArrOut, int iMaxOut)
{
    struct input_event arrEv[64];              // one read()'s worth of raw events
    ssize_t            iBytes;                 // bytes from read()
    int                iNumEv;                 // events in this batch
    int                iCount;                 // pointer events produced
    int                iRoom;                  // raw events this read may take: the output slots still free, at most the batch array
    struct input_event *pEv;                   // the raw event being interpreted
    int                i;

    iCount = 0;

    for (;;)
    {   /* Drain the fd in batches until it would block or errors. */

        /* A raw event yields at most one pointer event (only a SYN_REPORT  */
        /* makes one), so a read of no more raw events than there are free  */
        /* output slots can never overflow the caller's array.  Every event */
        /* this call reads is therefore interpreted, and whatever it does   */
        /* not read stays in the kernel's queue for the next call: a lift   */
        /* at the end of a long burst of moves is delivered late, never     */
        /* lost.  The poll() that follows sees the queue still readable and */
        /* returns at once, so nothing waits on the leftovers.              */
        iRoom = iMaxOut - iCount;

        if (iRoom <= 0)
        {   /* The output is full: stop here, the rest stays queued. */
            break;
        }

        if (iRoom > (int)(sizeof(arrEv) / sizeof(arrEv[0])))
        {   /* More room than one batch holds: one full batch this read. */
            iRoom = (int)(sizeof(arrEv) / sizeof(arrEv[0]));
        }

        iBytes = read(pInp->inp_iFd, arrEv, (size_t)iRoom * sizeof(struct input_event));

        if (iBytes < 0)
        {   /* EAGAIN means drained; EINTR means retry; else a real error. */
            if (errno == EAGAIN)
            {   /* No more events queued right now. */
                break;
            }

            if (errno == EINTR)
            {   /* Interrupted before any bytes; read again. */
                continue;
            }

            LOG_Error("read from input device failed: %s", strerror(errno));
            return(-1);
        }

        if (iBytes == 0)
        {   /* Device closed / removed underneath us. */
            LOG_Warn("input device returned EOF");
            return(-1);
        }

        /* Whole events only; a partial event should never occur on evdev. */
        iNumEv = (int)(iBytes / (ssize_t)sizeof(struct input_event));

        for (i = 0; i < iNumEv; i++)
        {   /* Interpret each raw event, accumulating packet state. */

            /* This iteration's event. */
            pEv = &arrEv[i];

            if (pInp->inp_bDropping && ((pEv->type != EV_SYN) || (pEv->code != SYN_REPORT)))
            {   /* Inside a packet the kernel's overrun broke: events were   */
                /* lost from it, so none of what remains can be applied.    */
                /* Discarded up to the SYN_REPORT that ends it (below).     */
                continue;
            }

            if (pEv->type == EV_ABS)
            {   /* Absolute-axis update. */
                if (pEv->code == ABS_MT_SLOT)
                {   /* Switch the active multitouch slot. */
                    pInp->inp_iCurSlot = pEv->value;
                }
                else if (pEv->code == ABS_MT_TRACKING_ID)
                {   /* Slot 0's tracking id: -1 lifts the contact, >=0 places it. */
                    if (pInp->inp_iCurSlot == 0)
                    {   /* Only slot 0 drives the pointer. */
                        if (pEv->value != -1)
                        {   /* A tracking id placed: the contact is down. */
                            pInp->inp_bPressed = TRUE;
                        }
                        else
                        {   /* Tracking id -1: the contact has lifted. */
                            pInp->inp_bPressed = FALSE;
                        }
                    }
                }
                else if (pEv->code == ABS_MT_POSITION_X)
                {   /* Slot 0 X position. */
                    if (pInp->inp_iCurSlot == 0)
                    {   /* Track only the first contact. */
                        pInp->inp_iRawX = pEv->value;
                    }
                }
                else if (pEv->code == ABS_MT_POSITION_Y)
                {   /* Slot 0 Y position. */
                    if (pInp->inp_iCurSlot == 0)
                    {   /* Track only the first contact. */
                        pInp->inp_iRawY = pEv->value;
                    }
                }
                else if (pEv->code == ABS_X)
                {   /* Single-touch X. */
                    pInp->inp_iRawX = pEv->value;
                }
                else if (pEv->code == ABS_Y)
                {   /* Single-touch Y. */
                    pInp->inp_iRawY = pEv->value;
                }
            }
            else if (pEv->type == EV_KEY)
            {   /* Key-style events; only the touch contact matters here. */
                if (pEv->code == BTN_TOUCH)
                {   /* Single-touch down/up. */
                    if (pEv->value != 0)
                    {   /* Value 1 (or a repeat): the finger is down. */
                        pInp->inp_bPressed = TRUE;
                    }
                    else
                    {   /* Value 0: the finger has lifted. */
                        pInp->inp_bPressed = FALSE;
                    }
                }
            }
            else if (pEv->type == EV_SYN)
            {   /* A packet boundary, or the kernel's overrun report. */
                if (pEv->code == SYN_DROPPED)
                {   /* The kernel's buffer for this device filled and events  */
                    /* were dropped.  Everything up to the next SYN_REPORT is */
                    /* discarded (the test at the top of this loop).          */
                    pInp->inp_bDropping = TRUE;
                }
                else if (pEv->code == SYN_REPORT)
                {   /* End of a packet: commit the accumulated state. */
                    if (pInp->inp_bDropping)
                    {   /* The end of the broken packet.  The stream can be */
                        /* trusted again from here, but what was lost is     */
                        /* unknown, so the contact's state is read back from */
                        /* the device; if it cannot be, the last state from  */
                        /* the stream stands, and the next packet corrects   */
                        /* the position at least.                            */
                        pInp->inp_bDropping = FALSE;

                        if (Inp_ReadState(pInp) != SUCCESS)
                        {   /* The device answered none of the queries. */
                            LOG_Warn("touch events were dropped and the touch state could not be read back; keeping the last state");
                        }
                    }

                    /* Emit a pointer event if the mapped state changed - */
                    /* after an overrun, the state just read back.  The    */
                    /* read above was sized so there is always room for it. */
                    INP_Finalize(pInp, pArrOut, iMaxOut, &iCount);
                }
            }
        }
    }

    /* Number of pointer events produced this call. */
    return(iCount);
}
