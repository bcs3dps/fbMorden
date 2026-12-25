/*--------------------------------------------------------------------------*/
/* SPDX-License-Identifier: GPL-2.0-or-later                                */
/* Copyright (c) 2026 B. C. Services                                        */
/*                                                                          */
/* Licensed under the GNU General Public License version 2 or later --      */
/* see LICENSE beside this source.  GPL-2.0 full text in GPL-2.0.txt.       */
/*--------------------------------------------------------------------------*/
/* board.h:                                                                 */
/*                                                                          */
/* The board fbMorden is built for, and the few things that differ from     */
/* one board to the next.  The board is chosen at BUILD time, by the one    */
/* FBM_BOARD_<name> the build script defines, so each binary carries only   */
/* its own board's code; nothing here is detected at run time.  What the    */
/* device itself reports and that varies within a board family - the panel  */
/* size, the pixel format, the pages, the touch axes - is still read from   */
/* the device by the generic code.                                          */
/*                                                                          */
/* The boards:                                                              */
/*     FBM_BOARD_SUNXI   - an Allwinner sunxi disp2 panel (the Centauri 2). */
/*     FBM_BOARD_GENERIC - any plain Linux fbdev panel and evdev touch,     */
/*                         with no board-specific steps at all.             */
/*     FBM_BOARD_WINDOWS - a test window on Windows, sized from --window:   */
/*                         no framebuffer and no touch device; the mouse    */
/*                         is the finger.                                   */
/*                                                                          */
/* The Linux boards' differences are functions in board.c, called by the    */
/* generic framebuffer code at fixed points (before the map, before a pan,  */
/* at close, the backlight); a board with nothing to do there does          */
/* nothing.  The Windows board has no board.c at all: its whole display     */
/* is the Windows branch of panel.c.  A board added later (a Raspberry Pi,  */
/* an i.MX, an x86 framebuffer, the AD5M / AD5X) is one more name here and  */
/* one more branch in board.c - and, where its touch needs it, a            */
/* calibration or a fixed rotation at a new fixed point.                    */
/*--------------------------------------------------------------------------*/

#ifndef FBMORDEN_BOARD_H
#define FBMORDEN_BOARD_H

/*--------------------------------------------------------------------------*/
/* The board's name and constants - documentation table.  Exactly one       */
/* FBM_BOARD_<name> must be defined by the build; none, and the build stops */
/* here with the list of boards there are.                                  */
/*--------------------------------------------------------------------------*/

#if defined(FBM_BOARD_SUNXI)

#define BRD_NAME               "sunxi"       // reported by --version and logged at open
#define BRD_BACKLIGHT_DEFAULT  175           // brightness that lights a dark panel: the reference device's factory level
#define BRD_BACKLIGHT_MAX      255           // largest brightness the disp2 driver accepts

#elif defined(FBM_BOARD_GENERIC)

#define BRD_NAME               "generic"     // reported by --version and logged at open
#define BRD_BACKLIGHT_DEFAULT  0             // no backlight control on a generic board: never used
#define BRD_BACKLIGHT_MAX      0             // likewise

#elif defined(FBM_BOARD_WINDOWS)

#define BRD_NAME               "windows"     // reported by --version and logged at open
#define BRD_BACKLIGHT_DEFAULT  0             // a window has no backlight: never used
#define BRD_BACKLIGHT_MAX      0             // likewise

#else

#error "no board chosen: the build must define FBM_BOARD_SUNXI, FBM_BOARD_GENERIC or FBM_BOARD_WINDOWS"

#endif

/*--------------------------------------------------------------------------*/
/* BRD_BeforeMap:                                                           */
/*                                                                          */
/* The board's step after the framebuffer is opened and before it is       */
/* mapped.  On sunxi it asks for a CACHED mapping: the driver decides       */
/* inside its mmap whether a mapping is cached, from a kernel-global flag   */
/* that only this request sets and that outlives every process, so an       */
/* inherited value is never relied on.  Best effort: a refusal is logged    */
/* and the mapping uses the driver's own default.  Nothing elsewhere.       */
/*                                                                          */
/* Arguments:                                                               */
/*     iFd : the open framebuffer.                                          */
/*                                                                          */
/* Returns:                                                                 */
/*     void : the board's mapping mode is requested.                        */
/*--------------------------------------------------------------------------*/

void BRD_BeforeMap(int iFd);

/*--------------------------------------------------------------------------*/
/* BRD_BeforePan:                                                           */
/*                                                                          */
/* The board's step before every pan.  On sunxi it cleans the cached        */
/* mapping to RAM, since the display engine reads only RAM and a pan alone  */
/* would show stale memory.  Nothing elsewhere.                             */
/*                                                                          */
/* Arguments:                                                               */
/*     iFd      : the open framebuffer.                                     */
/*     ulMemLen : the mapped length, the region handed to the clean.        */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE with errno set (the caller logs it; it is  */
/*           not fatal on its own).                                         */
/*--------------------------------------------------------------------------*/

int BRD_BeforePan(int iFd, unsigned long ulMemLen);

/*--------------------------------------------------------------------------*/
/* BRD_AtClose:                                                             */
/*                                                                          */
/* The board's step as the framebuffer is closed, before it is unmapped.    */
/* On sunxi it restores the driver's default (uncached) mapping mode, so    */
/* the next process to map the device starts from a known mode rather than  */
/* inheriting this one's.  Best effort.  Nothing elsewhere.                 */
/*                                                                          */
/* Arguments:                                                               */
/*     iFd : the open framebuffer.                                          */
/*                                                                          */
/* Returns:                                                                 */
/*     void : the board's close step is made.                               */
/*--------------------------------------------------------------------------*/

void BRD_AtClose(int iFd);

/*--------------------------------------------------------------------------*/
/* BRD_BacklightGet:                                                        */
/*                                                                          */
/* Reads the panel's brightness, where the board can.  On sunxi that is the */
/* display-engine node /dev/disp, not the framebuffer: the value survives   */
/* whatever last owned the panel, so a panel its last owner turned off is   */
/* dark whatever is drawn.  A board with no backlight control answers       */
/* FAILURE (logged as information, not a fault).                            */
/*                                                                          */
/* Arguments:                                                               */
/*     piLevel : out; the brightness, 0 (off) to BRD_BACKLIGHT_MAX.         */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS with *piLevel set, or FAILURE.                         */
/*--------------------------------------------------------------------------*/

int BRD_BacklightGet(int *piLevel);

/*--------------------------------------------------------------------------*/
/* BRD_BacklightSet:                                                        */
/*                                                                          */
/* Sets the panel's brightness, where the board can; the caller has        */
/* already clamped it to 0..BRD_BACKLIGHT_MAX.  A board with no backlight   */
/* control answers FAILURE.                                                 */
/*                                                                          */
/* Arguments:                                                               */
/*     iLevel : the brightness wanted, 0 = off.                             */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS or FAILURE.                                            */
/*--------------------------------------------------------------------------*/

int BRD_BacklightSet(int iLevel);

#endif // FBMORDEN_BOARD_H
