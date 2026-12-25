/*--------------------------------------------------------------------------*/
/* SPDX-License-Identifier: GPL-2.0-or-later                                */
/* Copyright (c) 2026 B. C. Services                                        */
/*                                                                          */
/* Licensed under the GNU General Public License version 2 or later --      */
/* see LICENSE beside this source.  GPL-2.0 full text in GPL-2.0.txt.       */
/*--------------------------------------------------------------------------*/
/* board.c:                                                                 */
/*                                                                          */
/* The Linux boards' differences, declared in board.h: one branch per       */
/* board, chosen at build time by its FBM_BOARD_<name>, each defining the   */
/* same BRD_ functions.  This file is the one place a board difference      */
/* lives; framebuffer.c calls these functions at fixed points and is        */
/* otherwise plain fbdev.  The Windows build does not compile this file.    */
/*                                                                          */
/* THE SUNXI BOARD (the Allwinner disp2 driver, Tina Linux 5.4, sun8iw20 /  */
/* T113 / R528 and its siblings; the Centauri 2's 532x300 panel).  The      */
/* framebuffer is one ION allocation scanned out of physical RAM by the     */
/* display engine, which never sees a CPU cache.  Whether a user mapping    */
/* is cached is decided inside the driver's mmap from a kernel-global flag  */
/* (FBIO_ENABLE_CACHE) that outlives every process, so it is set before     */
/* every map and restored at close; a cached mapping is cleaned to RAM      */
/* (FBIO_CACHE_SYNC) before every pan, or the panel keeps showing stale     */
/* memory.  The backlight belongs to the display engine, not to fbdev: it   */
/* is read and set through /dev/disp, and its value survives the process    */
/* that set it.                                                             */
/*                                                                          */
/* THE GENERIC BOARD: a plain fbdev panel and evdev touch.  No step before  */
/* the map, before a pan or at close; no backlight control.                 */
/*--------------------------------------------------------------------------*/

/* The board's declarations and the build's choice of board, the logger,    */
/* the shared truth values; and for the device calls the C library's errno  */
/* and strerror (errno, string), open (fcntl), close (unistd) and ioctl.    */
#include "board.h"
#include "log.h"
#include "fbmorden.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <sys/ioctl.h>

#if defined(FBM_BOARD_SUNXI)

/*--------------------------------------------------------------------------*/
/* The sunxi disp2 framebuffer ioctls - documentation table.  Not in a      */
/* standard toolchain's linux/fb.h: the numbers are the driver's own        */
/* custom block.  0x4632 and 0x4633 are ION-fd and physical-address         */
/* queries, not cache operations, and are deliberately not defined.         */
/*--------------------------------------------------------------------------*/

#define FBIO_CACHE_SYNC      0x4630          // clean the WHOLE fb to RAM; the driver ignores the region argument
#define FBIO_ENABLE_CACHE    0x4631          // arg: unsigned long[2]; word 0: 1 = cached mmap, 0 = uncached

/*--------------------------------------------------------------------------*/
/* The sunxi display-engine ioctls, issued on /dev/disp - documentation     */
/* table.  Each takes an unsigned long[4]: word 0 the screen (0), word 1    */
/* the value (0..255) for a set; a get returns the brightness as the        */
/* ioctl's result.  The numbers and the argument layout were read from the  */
/* reference device's own GUI, which turns its screen off with a            */
/* brightness of 0.                                                         */
/*--------------------------------------------------------------------------*/

#define BRD_DISP_DEVICE          "/dev/disp"  // the display-engine control node (root only)
#define DISP_LCD_SET_BRIGHTNESS  0x102        // arg[1] = brightness 0..255 for screen arg[0]; returns 0
#define DISP_LCD_GET_BRIGHTNESS  0x103        // returns the brightness of screen arg[0]

/*--------------------------------------------------------------------------*/
/* BRD_BeforeMap:                                                           */
/*                                                                          */
/* Sunxi: asks for a cached mapping.  See board.h.                          */
/*                                                                          */
/* Arguments:                                                               */
/*     iFd : the open framebuffer.                                          */
/*                                                                          */
/* Returns:                                                                 */
/*     void : the cached mode is requested (a refusal is logged).           */
/*--------------------------------------------------------------------------*/

void BRD_BeforeMap(int iFd)
{
    unsigned long arrCacheArg[2];              // FBIO_ENABLE_CACHE argument: {1, 0}

    /* Cached, because the framebuffer module READS the fb (its page seed  */
    /* copy); the price is one FBIO_CACHE_SYNC per pan (BRD_BeforePan).     */
    /* Issued now, before the map, since the driver reads the flag only     */
    /* inside its mmap handler.                                             */
    arrCacheArg[0] = 1;
    arrCacheArg[1] = 0;

    if (ioctl(iFd, FBIO_ENABLE_CACHE, arrCacheArg) != 0)
    {   /* Not fatal, but it is the first place a black panel can be traced to. */
        LOG_Warn("FBIO_ENABLE_CACHE(1) failed: %s (mapping will use the driver default)",
                 strerror(errno));
    }
    else
    {   /* Accepted: the map that follows is a cached mapping. */
        LOG_Info("FBIO_ENABLE_CACHE(1) ok: cached mapping selected");
    }
}

/*--------------------------------------------------------------------------*/
/* BRD_BeforePan:                                                           */
/*                                                                          */
/* Sunxi: cleans the cached mapping to RAM.  See board.h.                   */
/*                                                                          */
/* Arguments:                                                               */
/*     iFd      : the open framebuffer.                                     */
/*     ulMemLen : the mapped length.                                        */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE with errno set.                            */
/*--------------------------------------------------------------------------*/

int BRD_BeforePan(int iFd, unsigned long ulMemLen)
{
    unsigned long arrRegion[2];                // FBIO_CACHE_SYNC region: the whole mapping

    /* The driver cleans the WHOLE buffer and ignores the region; a build   */
    /* that honours it is handed the whole mapping, so either is satisfied. */
    arrRegion[0] = 0;
    arrRegion[1] = ulMemLen;

    if (ioctl(iFd, FBIO_CACHE_SYNC, arrRegion) != 0)
    {   /* Refused; errno says why, and the caller logs it. */
        return(FAILURE);
    }

    /* Clean: the pan that follows shows what was written. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* BRD_AtClose:                                                             */
/*                                                                          */
/* Sunxi: restores the uncached default.  See board.h.                      */
/*                                                                          */
/* Arguments:                                                               */
/*     iFd : the open framebuffer.                                          */
/*                                                                          */
/* Returns:                                                                 */
/*     void : the default mode is requested (best effort, unlogged).        */
/*--------------------------------------------------------------------------*/

void BRD_AtClose(int iFd)
{
    unsigned long arrCacheArg[2];              // FBIO_ENABLE_CACHE argument: {0, 0}

    /* The flag outlives this process, so the next mapper that does not set */
    /* its own mode would inherit this one's; the boot default is uncached. */
    arrCacheArg[0] = 0;
    arrCacheArg[1] = 0;
    ioctl(iFd, FBIO_ENABLE_CACHE, arrCacheArg);
}

/*--------------------------------------------------------------------------*/
/* Brd_DispIoctl:                                                           */
/*                                                                          */
/* Opens the display-engine node, issues one ioctl with the four-word       */
/* argument the disp2 driver expects ({screen 0, value, 0, 0}), and closes  */
/* it again.  The node is opened per call rather than held: the calls are   */
/* rare (takeover and exit) and holding a second device open for the life  */
/* of the process buys nothing.  Local.                                     */
/*                                                                          */
/* Arguments:                                                               */
/*     uRequest : the ioctl request (a DISP_LCD_* value).                   */
/*     uValue   : word 1 of the argument: the brightness for a set, 0 for   */
/*                a get.                                                    */
/*     piResult : out; the ioctl's return value on success.                 */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS with *piResult set, or FAILURE (logged with errno).    */
/*--------------------------------------------------------------------------*/

static int Brd_DispIoctl(unsigned long uRequest, unsigned long uValue, int *piResult)
{
    unsigned long arrArg[4];                   // {screen, value, 0, 0}
    int           iFd;                         // /dev/disp descriptor
    int           iRc;                         // ioctl result
    int           iErr;                        // errno from the ioctl, saved across close()

    iFd = open(BRD_DISP_DEVICE, O_RDWR);

    if (iFd < 0)
    {   /* No display-engine node: not this driver, or not root.  Say which. */
        LOG_Warn("open('%s') failed: %s", BRD_DISP_DEVICE, strerror(errno));
        return(FAILURE);
    }

    /* Screen 0 in word 0, the value in word 1, the rest zero. */
    arrArg[0] = 0;
    arrArg[1] = uValue;
    arrArg[2] = 0;
    arrArg[3] = 0;

    /* The call, its errno kept before the close can change it. */
    iRc  = ioctl(iFd, uRequest, arrArg);
    iErr = errno;
    close(iFd);

    if (iRc < 0)
    {   /* The driver refused it: the number is wrong for this driver, or the node is not disp2. */
        LOG_Warn("ioctl(0x%lx) on %s failed: %s", uRequest, BRD_DISP_DEVICE, strerror(iErr));
        return(FAILURE);
    }

    *piResult = iRc;

    /* Success; the value in *piResult is the brightness for a get, 0 for a set. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* BRD_BacklightGet:                                                        */
/*                                                                          */
/* Sunxi: reads the brightness from /dev/disp.  See board.h.                */
/*                                                                          */
/* Arguments:                                                               */
/*     piLevel : out; the brightness 0..BRD_BACKLIGHT_MAX.                  */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS or FAILURE.                                            */
/*--------------------------------------------------------------------------*/

int BRD_BacklightGet(int *piLevel)
{
    int iRc;                                   // the driver's answer: the brightness

    if (Brd_DispIoctl(DISP_LCD_GET_BRIGHTNESS, 0, &iRc) != SUCCESS)
    {   /* Already logged. */
        return(FAILURE);
    }

    *piLevel = iRc;

    /* Success; the brightness is in *piLevel. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* BRD_BacklightSet:                                                        */
/*                                                                          */
/* Sunxi: sets the brightness through /dev/disp.  See board.h.              */
/*                                                                          */
/* Arguments:                                                               */
/*     iLevel : the brightness wanted, already clamped by the caller.       */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS or FAILURE.                                            */
/*--------------------------------------------------------------------------*/

int BRD_BacklightSet(int iLevel)
{
    int iRc;                                   // the driver's answer (0 on success)

    if (Brd_DispIoctl(DISP_LCD_SET_BRIGHTNESS, (unsigned long)iLevel, &iRc) != SUCCESS)
    {   /* Already logged. */
        return(FAILURE);
    }

    /* Success; the panel's brightness is now iLevel. */
    return(SUCCESS);
}

#elif defined(FBM_BOARD_GENERIC)

/*--------------------------------------------------------------------------*/
/* BRD_BeforeMap:                                                           */
/*                                                                          */
/* Generic: nothing to do before the map; the driver's own mapping mode     */
/* stands.  See board.h.                                                    */
/*                                                                          */
/* Arguments:                                                               */
/*     iFd : the open framebuffer (unused here).                            */
/*                                                                          */
/* Returns:                                                                 */
/*     void : nothing is done.                                              */
/*--------------------------------------------------------------------------*/

void BRD_BeforeMap(int iFd)
{
    int iUnused;                               // takes the argument a generic board has no use for

    /* A plain fbdev driver maps as it maps; the argument is taken only so */
    /* every board answers the same call.                                  */
    iUnused = iFd;
    iFd     = iUnused;
}

/*--------------------------------------------------------------------------*/
/* BRD_BeforePan:                                                           */
/*                                                                          */
/* Generic: nothing to clean before a pan - a plain fbdev mapping is the    */
/* memory the panel shows.  See board.h.                                    */
/*                                                                          */
/* Arguments:                                                               */
/*     iFd      : the open framebuffer (unused here).                       */
/*     ulMemLen : the mapped length (unused here).                          */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS always.                                                */
/*--------------------------------------------------------------------------*/

int BRD_BeforePan(int iFd, unsigned long ulMemLen)
{
    int           iUnused;                     // takes the arguments a generic board has no use for
    unsigned long ulUnused;

    /* Taken only so every board answers the same call. */
    iUnused  = iFd;
    ulUnused = ulMemLen;
    iFd      = iUnused;
    ulMemLen = ulUnused;

    /* Nothing to do, so nothing can fail. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* BRD_AtClose:                                                             */
/*                                                                          */
/* Generic: nothing to restore at close.  See board.h.                      */
/*                                                                          */
/* Arguments:                                                               */
/*     iFd : the open framebuffer (unused here).                            */
/*                                                                          */
/* Returns:                                                                 */
/*     void : nothing is done.                                              */
/*--------------------------------------------------------------------------*/

void BRD_AtClose(int iFd)
{
    int iUnused;                               // takes the argument a generic board has no use for

    /* Taken only so every board answers the same call. */
    iUnused = iFd;
    iFd     = iUnused;
}

/*--------------------------------------------------------------------------*/
/* BRD_BacklightGet:                                                        */
/*                                                                          */
/* Generic: no backlight control; said once as information.  See board.h.  */
/*                                                                          */
/* Arguments:                                                               */
/*     piLevel : out; not written.                                          */
/*                                                                          */
/* Returns:                                                                 */
/*     int : FAILURE always.                                                */
/*--------------------------------------------------------------------------*/

int BRD_BacklightGet(int *piLevel)
{
    int *piUnused;                             // takes the argument a generic board has no use for

    /* Taken only so every board answers the same call. */
    piUnused = piLevel;
    piLevel  = piUnused;

    /* No control to read: the panel's brightness is left as it is. */
    LOG_Info("this board has no backlight control; the brightness is left as it is");
    return(FAILURE);
}

/*--------------------------------------------------------------------------*/
/* BRD_BacklightSet:                                                        */
/*                                                                          */
/* Generic: no backlight control.  See board.h.                             */
/*                                                                          */
/* Arguments:                                                               */
/*     iLevel : the brightness wanted (unused here).                        */
/*                                                                          */
/* Returns:                                                                 */
/*     int : FAILURE always.                                                */
/*--------------------------------------------------------------------------*/

int BRD_BacklightSet(int iLevel)
{
    int iUnused;                               // takes the argument a generic board has no use for

    /* Taken only so every board answers the same call. */
    iUnused = iLevel;
    iLevel  = iUnused;

    /* No control to set. */
    return(FAILURE);
}

#else

#error "board.c is for the Linux boards: build it with FBM_BOARD_SUNXI or FBM_BOARD_GENERIC"

#endif
