/*--------------------------------------------------------------------------*/
/* SPDX-License-Identifier: GPL-2.0-or-later                                */
/* Copyright (c) 2026 B. C. Services                                        */
/*                                                                          */
/* Licensed under the GNU General Public License version 2 or later --      */
/* see LICENSE beside this source.  GPL-2.0 full text in GPL-2.0.txt.       */
/*--------------------------------------------------------------------------*/
/* fbmorden.h:                                                              */
/*                                                                          */
/* Shared definitions for fbMorden - a small touch prompt for a Linux       */
/* framebuffer panel (developed on an Allwinner sunxi disp2 panel, 532x300, */
/* ARMv7-A hard-float).  It shows a message and one to three buttons on     */
/* /dev/fb0, waits for a tap on the touchscreen or for a timeout, prints    */
/* the chosen button on stdout for the calling shell script, blanks the     */
/* panel and exits with a code that says what happened.  It has no network, */
/* no threads and no external libraries, so it builds to one small static   */
/* ELF.                                                                     */
/*                                                                          */
/* This header is included by every module.  It carries only what the whole */
/* program shares: the truth and status values, the version, the exit       */
/* codes, the option limits, and the FBM_Config struct that main() fills    */
/* from the command line and hands to the form code.                        */
/*--------------------------------------------------------------------------*/

#ifndef FBMORDEN_H
#define FBMORDEN_H

/* The fixed-width type the config's 0x00RRGGBB colors are held in. */
#include <stdint.h>

/*--------------------------------------------------------------------------*/
/* Boolean and status conventions (project coding style).  SUCCESS is 0 so  */
/* a function can be tested with a plain "if (CALL() != SUCCESS)", and      */
/* FAILURE is its logical negation.  These are the only truth values used.  */
/*--------------------------------------------------------------------------*/

#define TRUE     (!FALSE)                    // logical true
#define FALSE    0                           // logical false
#define SUCCESS  0                           // a function completed its job
#define FAILURE  (!SUCCESS)                  // a function did not

/*--------------------------------------------------------------------------*/
/* Version string, reported by --version.  Bumped by hand at each           */
/* functional change; nothing stamps it at build time.                      */
/*--------------------------------------------------------------------------*/

#define FBM_VERSION  "1.0.0"                // bumped by hand at each functional change

/*--------------------------------------------------------------------------*/
/* Exit codes - the script contract, with stdout: the chosen button's       */
/* number (1..3) under FBM_EXIT_PRESSED, 0 under FBM_EXIT_TIMEOUT, nothing  */
/* under the error codes.  With --label, stdout is the chosen button's      */
/* label under FBM_EXIT_PRESSED and empty under every other code.           */
/* 10 for a timeout is deliberately far from 1 and 2, so a script can tell  */
/* "nobody answered" from "the prompt never appeared".                      */
/*--------------------------------------------------------------------------*/

#define FBM_EXIT_PRESSED   0                 // a button was chosen (a tap, or a timeout under --default); stdout names it
#define FBM_EXIT_USAGE     1                 // the command line was wrong; nothing was shown
#define FBM_EXIT_DEVICE    2                 // the framebuffer, the touchscreen or a PNG could not be used
#define FBM_EXIT_TIMEOUT  10                 // the timeout ran out (or a signal ended the wait) with no press and no --default

/*--------------------------------------------------------------------------*/
/* Option limits and defaults.                                               */
/*--------------------------------------------------------------------------*/

#define FBM_MAX_BUTTONS          3           // most buttons a prompt can offer (one row along the bottom)
#define FBM_TIMEOUT_MIN_SEC      5           // shortest --timeout accepted, in seconds
#define FBM_TIMEOUT_MAX_SEC   3600           // longest --timeout accepted, in seconds (an hour); its milliseconds must fit an int, as the wait takes them
#define FBM_TIMEOUT_DEFAULT_SEC 30           // --timeout when the option is not given
#define FBM_DEFAULT_FB_PATH     "/dev/fb0"   // framebuffer device when --fb is not given
#define FBM_NO_DEFAULT          (-1)         // FBMC_iDefaultButton when --default was not given
#define FBM_WINDOW_DEFAULT_WIDTH   532       // the windows board's panel width when --window is not given (the Centauri 2's)
#define FBM_WINDOW_DEFAULT_HEIGHT  300       // its height likewise
#define FBM_WINDOW_MIN            64         // smallest --window side accepted, pixels (the layout refuses a panel too small for it anyway)
#define FBM_WINDOW_MAX          4096         // largest --window side accepted, pixels (the PNG decoder's own side limit)
#define FBM_RADIUS_MAX            28         // largest --button-radius accepted, pixels (half the button row's height)

/*--------------------------------------------------------------------------*/
/* FBM_enmButtonStyle: how fbMorden draws a button it draws itself (no      */
/* --button-frame art) - documentation table.                               */
/*--------------------------------------------------------------------------*/

typedef enum
{
    FBM_STYLE_FLAT = 0,                      // a plain rectangle in the button color, square corners
    FBM_STYLE_ROUNDED,                       // the same with rounded, antialiased corners (FBMC_iButtonRadius)
    FBM_STYLE_SHADED,                        // rounded, shaded top to bottom (lighter above, darker below) with a darker rim
    FBM_STYLE_OUTLINE                        // rounded, a dark fill tinted toward the button color inside a rim in the button color
} FBM_enmButtonStyle;

/*--------------------------------------------------------------------------*/
/* FBM_Config:                                                              */
/*                                                                          */
/* Everything main() resolves from the command line before any device is    */
/* opened.  The strings point into argv (or at string literals for the      */
/* defaults), so the struct owns no memory and is valid for the life of the */
/* process.  A NULL path means "not given".                                 */
/*                                                                          */
/* Button count and labels are separate on purpose: a pre-drawn form image  */
/* carries its own button art and passes --buttons with no labels at all,  */
/* so FBMC_iButtons is the number of touch regions and FBMC_iLabelCount is  */
/* how many of them have text (always the first FBMC_iLabelCount).          */
/*--------------------------------------------------------------------------*/

typedef struct
{
    const char *FBMC_sMessage;                        // the prompt text; "" draws none (a pre-drawn form, or labels only)
    const char *FBMC_arrLabels[FBM_MAX_BUTTONS];      // button labels, left to right; NULL past FBMC_iLabelCount
    int         FBMC_iLabelCount;                     // how many labels were given (0..FBMC_iButtons)
    int         FBMC_iButtons;                        // active buttons / touch regions (1..FBM_MAX_BUTTONS)

    const char *FBMC_sBackgroundPath;                 // --background PNG, drawn first over the whole panel; NULL = none
    const char *FBMC_sFramePath;                      // --button-frame PNG, 9-slice art under each label; NULL = flat buttons
    const char *FBMC_sFramePressedPath;               // --button-frame-pressed PNG for a button held down; NULL = darken instead

    int         FBMC_iTimeoutSec;                     // seconds to wait for a tap (FBM_TIMEOUT_MIN_SEC..MAX)
    int         FBMC_iDefaultButton;                  // 0-based button a timeout picks, or FBM_NO_DEFAULT
    int         FBMC_bCountdown;                      // --countdown: TRUE shows the time left in the top right corner, each second

    uint32_t    FBMC_uColorBackground;                // the flat fill under everything, 0x00RRGGBB (--theme, --color-bg)
    uint32_t    FBMC_uColorText;                      // the message text (--color-text)
    uint32_t    FBMC_uColorButton;                    // a drawn button (--color-button)
    uint32_t    FBMC_uColorPressed;                   // a drawn button held down (--color-button-pressed; else derived from the button color)
    uint32_t    FBMC_uColorLabel;                     // button text (--color-label)
    uint32_t    FBMC_uColorCountdown;                 // the countdown's text (--color-countdown)
    uint32_t    FBMC_arrButtonColor[FBM_MAX_BUTTONS]; // --button-color N=RRGGBB: button N's own color, where FBMC_arrHasButtonColor says so
    int         FBMC_arrHasButtonColor[FBM_MAX_BUTTONS]; // TRUE where --button-color gave that button its own color (its pressed look derived from it)
    FBM_enmButtonStyle FBMC_enmButtonStyle;           // how a drawn button looks (--button-style; the theme's otherwise)
    int         FBMC_iButtonRadius;                   // corner radius of a rounded, shaded or outline button, pixels (--button-radius)
    int         FBMC_bDrawButtons;                    // --draw-buttons: TRUE draws fbMorden's own buttons over a --background (one with no buttons of its own)

    const char *FBMC_sFbPath;                         // framebuffer device, default FBM_DEFAULT_FB_PATH
    const char *FBMC_sInputPath;                      // touch event node; NULL = autodetect
    int         FBMC_iRotate;                         // touch rotation 0/90/180/270 for a panel mounted turned
    int         FBMC_bGrab;                           // --grab: TRUE takes the touchscreen exclusively for the prompt's life
    int         FBMC_bPrintLabel;                     // --label: TRUE prints the chosen label; FALSE (default) the number, 0 for none
    int         FBMC_iWindowWidth;                    // --window's width on the windows board; 0 = not given (FBM_WINDOW_DEFAULT_WIDTH)
    int         FBMC_iWindowHeight;                   // --window's height; 0 = not given

    int         FBMC_bVerbose;                        // TRUE enables the diagnostic log on stderr
} FBM_Config;

#endif // FBMORDEN_H
