/*--------------------------------------------------------------------------*/
/* SPDX-License-Identifier: GPL-2.0-or-later                                */
/* Copyright (c) 2026 B. C. Services                                        */
/*                                                                          */
/* Licensed under the GNU General Public License version 2 or later --      */
/* see LICENSE beside this source.  GPL-2.0 full text in GPL-2.0.txt.       */
/*--------------------------------------------------------------------------*/
/* main.c:                                                                  */
/*                                                                          */
/* fbMorden's entry point: the command line, the wait for a tap, and the    */
/* answer.  It knows nothing of the device it runs on: everything it shows  */
/* and everything it hears goes through the panel (panel.h), which is a     */
/* framebuffer and a touchscreen on a Linux board and a test window on the  */
/* Windows board.                                                           */
/*                                                                          */
/*     fbmorden [options] ["message"] ["button1"] ["button2"] ["button3"]   */
/*                                                                          */
/* It shows the message and one to three buttons on the panel,              */
/* waits up to --timeout seconds for a TAP (a press and a release inside    */
/* the same button, so a stray brush while the panel wakes does nothing),   */
/* blanks the panel, and reports:                                           */
/*                                                                          */
/*     exit 0  - a button was chosen; stdout is its number, 1..3 (with      */
/*               --label: its label instead, or its number when it has no   */
/*               label).  A timeout under --default also exits 0, printing  */
/*               the default button the same way.                           */
/*     exit 10 - the time ran out with no tap and no --default, or a stop   */
/*               ended the wait (a signal; on Windows the window's close    */
/*               or Ctrl+C); stdout is 0 (with --label: empty).             */
/*     exit 2  - the panel (framebuffer, touchscreen or window) or a PNG    */
/*               could not be used; nothing was chosen.                     */
/*     exit 1  - the command line was wrong; nothing was shown.             */
/*                                                                          */
/* The program only draws and listens.  Stopping the device's own UI        */
/* before it runs, and starting whatever comes next, is the caller's job;   */
/* the panel is left blank and lit for that next owner, showing the page    */
/* it showed when the prompt started.                                       */
/*--------------------------------------------------------------------------*/

/* The shared definitions and the board's name (for --version); the panel,  */
/* the form, the logger; and from the C library errno, INT_MIN / INT_MAX    */
/* (limits), printing (stdio), strtol (stdlib) and the string calls.        */
#include "fbmorden.h"
#include "board.h"
#include "panel.h"
#include "form.h"
#include "log.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*--------------------------------------------------------------------------*/
/* Fixed values of the wait loop.                                           */
/*--------------------------------------------------------------------------*/

#define MAIN_MAX_EVENTS  32                  // pointer events taken from the panel in one wait

/*--------------------------------------------------------------------------*/
/* MAIN_PrintUsage:                                                         */
/*                                                                          */
/* Prints the command-line summary.                                         */
/*                                                                          */
/* Arguments:                                                               */
/*     pOut : where to print (stderr for --help and for a usage error).     */
/*                                                                          */
/* Returns:                                                                 */
/*     void : prints only.                                                  */
/*--------------------------------------------------------------------------*/

static void MAIN_PrintUsage(FILE *pOut)
{
    fprintf(pOut,
        "usage: fbmorden [options] [\"message\"] [\"button1\"] [\"button2\"] [\"button3\"]\n"
        "\n"
        "Shows a message and 1-3 buttons on the panel, waits for a tap, prints the\n"
        "chosen button's number (1-3, or 0 for none) on stdout, and blanks the\n"
        "panel.  This build is for the %s board.\n"
        "\n"
        "options:\n"
        "  --buttons N                   active buttons / touch regions, 1..3 (default:\n"
        "                                the number of labels; required with no labels)\n"
        "  --background PNG              full-panel image drawn first; with no labels it\n"
        "                                is a pre-drawn form holding its own buttons\n"
        "  --button-frame PNG            9-slice button art drawn under each label\n"
        "  --button-frame-pressed PNG    9-slice art for a button held down\n"
        "  --timeout SEC                 seconds to wait, %d..%d (default %d)\n"
        "  --default LABEL|N             on timeout, answer as if this button was tapped\n"
        "  --countdown                   show the time left (M:SS) in the top right\n"
        "                                corner, counting down each second\n"
        "  --theme NAME                  the look: " FORM_THEME_NAMES "\n"
        "                                (default dark); the options below override it\n"
        "  --color-bg RRGGBB             the fill under everything\n"
        "  --color-text RRGGBB           the message\n"
        "  --color-button RRGGBB         a button fbMorden draws\n"
        "  --color-button-pressed RRGGBB a drawn button held down (default: the\n"
        "                                button color darkened)\n"
        "  --color-label RRGGBB          button text\n"
        "  --color-countdown RRGGBB      the countdown\n"
        "  --button-color N=RRGGBB       button N's own color (repeat for each)\n"
        "  --button-style STYLE          flat, rounded, shaded or outline\n"
        "  --button-radius PX            corner radius, 0..%d\n"
        "  --draw-buttons                draw the buttons over a --background that\n"
        "                                has none of its own\n"
        "  --label                       print the chosen button's label instead of its\n"
        "                                number (its number if it has none; nothing\n"
        "                                when none was chosen)\n"
        "  --fb PATH                     framebuffer device (default %s; Linux boards)\n"
        "  --input PATH                  touchscreen event node (default: autodetect;\n"
        "                                Linux boards)\n"
        "  --rotate 0|90|180|270         touch rotation for a panel mounted turned\n"
        "                                (Linux boards)\n"
        "  --grab                        take the touchscreen exclusively while the\n"
        "                                prompt is up, for a prompt over a running UI\n"
        "                                (Linux boards)\n"
        "  --window WxH                  the test window's size, %d..%d each way\n"
        "                                (default %dx%d; the windows board)\n"
        "  --verbose                     diagnostic lines on stderr\n"
        "  --version                     print the version and exit\n"
        "  --help, -h                    print this and exit\n"
        "  --                            end of options (for a message starting with '-')\n"
        "\n"
        "exit: 0 a button was chosen (stdout names it) | 10 timed out, no --default,\n"
        "      or stopped | 2 panel or PNG error | 1 usage error\n",
        BRD_NAME,
        FBM_TIMEOUT_MIN_SEC, FBM_TIMEOUT_MAX_SEC, FBM_TIMEOUT_DEFAULT_SEC, FBM_RADIUS_MAX, FBM_DEFAULT_FB_PATH,
        FBM_WINDOW_MIN, FBM_WINDOW_MAX, FBM_WINDOW_DEFAULT_WIDTH, FBM_WINDOW_DEFAULT_HEIGHT);
}

/*--------------------------------------------------------------------------*/
/* MAIN_ParseInt:                                                           */
/*                                                                          */
/* Reads a whole decimal integer from an option value.  The WHOLE string    */
/* must be the number - "30s" or "3x" is refused, not read as 30 or 3 - so  */
/* a typo on a boot prompt's command line is an error the caller sees, not  */
/* a different prompt.                                                      */
/*                                                                          */
/* Arguments:                                                               */
/*     sText  : the value.                                                  */
/*     piOut  : receives the number.                                        */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE when sText is not a whole int.             */
/*--------------------------------------------------------------------------*/

static int MAIN_ParseInt(const char *sText, int *piOut)
{
    char *pEnd;                              // where the number stopped
    long  lValue;                            // the number as read

    /* strtol reports overflow only through errno, so errno is cleared first. */
    errno  = 0;
    lValue = strtol(sText, &pEnd, 10);

    if ((sText[0] == '\0') || (*pEnd != '\0') || (errno != 0) ||
        (lValue < (long)INT_MIN) || (lValue > (long)INT_MAX))
    {   /* Empty, trailing text, or out of range. */
        return(FAILURE);
    }

    *piOut = (int)lValue;

    /* A whole integer. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* Main_ParseSize:                                                          */
/*                                                                          */
/* Reads --window's WIDTHxHEIGHT: two whole decimal numbers joined by an x  */
/* (either case), each FBM_WINDOW_MIN to FBM_WINDOW_MAX, nothing before,    */
/* between or after - so "800x480" is a size and "800 x480" or "800x480p"   */
/* is an error the caller sees.                                             */
/*                                                                          */
/* Arguments:                                                               */
/*     sText    : the value.                                                */
/*     piWidth  : receives the width.                                       */
/*     piHeight : receives the height.                                      */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE when sText is not such a size (nothing is  */
/*           written then).                                                 */
/*--------------------------------------------------------------------------*/

static int Main_ParseSize(const char *sText, int *piWidth, int *piHeight)
{
    char *pEnd;                              // where a number stopped
    long  lWidth;                            // the width as read
    long  lHeight;                           // the height as read

    /* The width: digits, stopped by the x.  A leading sign or space is not */
    /* a size, so the first character must be a digit.                      */
    if ((sText[0] < '0') || (sText[0] > '9'))
    {   /* Not starting with a number. */
        return(FAILURE);
    }

    errno  = 0;
    lWidth = strtol(sText, &pEnd, 10);

    if ((errno != 0) || ((*pEnd != 'x') && (*pEnd != 'X')))
    {   /* Out of range, or not followed by the x. */
        return(FAILURE);
    }

    /* The height: digits straight after the x, to the end of the value. */
    if ((pEnd[1] < '0') || (pEnd[1] > '9'))
    {   /* Nothing numeric after the x. */
        return(FAILURE);
    }

    lHeight = strtol(pEnd + 1, &pEnd, 10);

    if ((errno != 0) || (*pEnd != '\0'))
    {   /* Out of range, or trailing text. */
        return(FAILURE);
    }

    if ((lWidth < FBM_WINDOW_MIN) || (lWidth > FBM_WINDOW_MAX) ||
        (lHeight < FBM_WINDOW_MIN) || (lHeight > FBM_WINDOW_MAX))
    {   /* A side the window cannot have. */
        return(FAILURE);
    }

    *piWidth  = (int)lWidth;
    *piHeight = (int)lHeight;

    /* A size. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* Main_ParseColor:                                                         */
/*                                                                          */
/* A color as the --color- and --button-color options take it: exactly six  */
/* hex digits, RRGGBB, with or without a leading '#' (which a shell needs   */
/* quoted, so both are accepted).  Anything else - a short or long string,  */
/* a non-hex character, a sign - is refused, and *puOut is left alone.      */
/*                                                                          */
/* Arguments:                                                               */
/*     sText : the text, NUL-terminated.                                    */
/*     puOut : receives the color, 0x00RRGGBB.                              */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE when sText is not a color.                 */
/*--------------------------------------------------------------------------*/

static int Main_ParseColor(const char *sText, uint32_t *puOut)
{
    uint32_t uColor;                         // the color built so far
    int      iDigit;                         // one hex digit's value
    int      i;

    if (sText[0] == '#')
    {   /* The '#' form: the digits follow it. */
        sText++;
    }

    if (strlen(sText) != 6)
    {   /* Not six characters: not RRGGBB. */
        return(FAILURE);
    }

    /* Six hex digits, most significant first, each four bits of the color. */
    uColor = 0;

    for (i = 0; i < 6; i++)
    {   /* One digit per iteration. */
        if ((sText[i] >= '0') && (sText[i] <= '9'))
        {   /* A decimal digit. */
            iDigit = sText[i] - '0';
        }
        else if ((sText[i] >= 'a') && (sText[i] <= 'f'))
        {   /* A lower-case hex digit. */
            iDigit = (sText[i] - 'a') + 10;
        }
        else if ((sText[i] >= 'A') && (sText[i] <= 'F'))
        {   /* An upper-case hex digit. */
            iDigit = (sText[i] - 'A') + 10;
        }
        else
        {   /* Anything else: not a color. */
            return(FAILURE);
        }

        uColor = (uColor << 4) | (uint32_t)iDigit;
    }

    /* A color. */
    *puOut = uColor;
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* MAIN_ParseArgs:                                                          */
/*                                                                          */
/* Fills the config from the command line and checks it, so nothing is     */
/* opened for a command line that cannot work.  Options may come in any     */
/* order before the positional words; "--" ends the options, so a message   */
/* that begins with '-' can follow it.  --help and --version are answered   */
/* here and reported back so main() exits without touching a device.        */
/*                                                                          */
/* After the options: buttons default to the label count; more labels than */
/* buttons, or no buttons at all, is an error; --default is resolved to a   */
/* button - a label spelled exactly first, else a number 1..N.              */
/*                                                                          */
/* Arguments:                                                               */
/*     iArgc     : argc.                                                    */
/*     arrArgv   : argv.                                                    */
/*     pConfig   : the config to fill.                                      */
/*     pbExitNow : set TRUE when --help or --version was answered.          */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS (check *pbExitNow), or FAILURE after printing what is  */
/*           wrong on stderr - followed by the usage summary when the       */
/*           command line's SHAPE was wrong (an unknown option, a missing   */
/*           value, a fourth or empty label, no buttons), and alone when    */
/*           one option's value was out of range.                          */
/*--------------------------------------------------------------------------*/

static int MAIN_ParseArgs(int iArgc, char **arrArgv, FBM_Config *pConfig, int *pbExitNow)
{
    const char *sArg;                        // the argument being read
    const char *sValue;                      // an option's value
    const char *sDefault;                    // --default's value, resolved after the labels are known
    int         bOptionsDone;                // TRUE after "--": everything else is positional
    int         iPositional;                 // positional words seen (message, then labels)
    int         iNumber;                     // a parsed number
    int         bButtonGiven;                // TRUE once --color-button is given
    int         bPressedGiven;               // TRUE once --color-button-pressed is given
    uint32_t    uColor;                      // a parsed color
    int         i;
    int         j;

    /* Defaults for everything not given. */
    memset(pConfig, 0, sizeof(*pConfig));
    pConfig->FBMC_sMessage       = "";
    pConfig->FBMC_iButtons       = 0;
    pConfig->FBMC_iTimeoutSec    = FBM_TIMEOUT_DEFAULT_SEC;
    pConfig->FBMC_iDefaultButton = FBM_NO_DEFAULT;
    pConfig->FBMC_bCountdown     = FALSE;
    pConfig->FBMC_sFbPath        = FBM_DEFAULT_FB_PATH;
    pConfig->FBMC_sInputPath     = NULL;
    pConfig->FBMC_iRotate        = 0;
    pConfig->FBMC_bGrab          = FALSE;
    pConfig->FBMC_bPrintLabel    = FALSE;
    pConfig->FBMC_iWindowWidth   = 0;
    pConfig->FBMC_iWindowHeight  = 0;
    pConfig->FBMC_bVerbose       = FALSE;

    /* The look: the default theme, then the one --theme names, if any.    */
    /* The theme is found by a scan ahead of the main loop, up to a "--",   */
    /* so that every --color- and --button- option below lands OVER it     */
    /* whatever order the command line gives them in - "--color-bg 000000  */
    /* --theme light" keeps the black.  The main loop then takes --theme    */
    /* and its value as already done.                                       */
    FORM_ApplyTheme(pConfig, "dark");

    for (j = 1; j < iArgc; j++)
    {   /* One argument per iteration, looking only for --theme. */
        if (strcmp(arrArgv[j], "--") == 0)
        {   /* The end of the options: no theme past it. */
            break;
        }

        if ((strcmp(arrArgv[j], "--theme") == 0) && ((j + 1) < iArgc))
        {   /* A theme named: applied now, or refused. */
            if (FORM_ApplyTheme(pConfig, arrArgv[j + 1]) != SUCCESS)
            {   /* No such theme. */
                fprintf(stderr, "fbmorden: --theme must be one of: %s\n", FORM_THEME_NAMES);
                return(FAILURE);
            }

            j++;
        }
    }

    bButtonGiven  = FALSE;
    bPressedGiven = FALSE;

    /* The parse's own state: no early exit yet, no --default, options open, */
    /* no positional word seen, starting after the program name.             */
    *pbExitNow   = FALSE;
    sDefault     = NULL;
    bOptionsDone = FALSE;
    iPositional  = 0;
    i            = 1;

    while (i < iArgc)
    {   /* One argument (or option and value) per iteration. */
        sArg = arrArgv[i];

        if ((bOptionsDone != FALSE) || (sArg[0] != '-') || (sArg[1] == '\0'))
        {   /* A positional word: the message first, then the labels. */
            if (iPositional == 0)
            {   /* The message. */
                pConfig->FBMC_sMessage = sArg;
            }
            else if (iPositional <= FBM_MAX_BUTTONS)
            {   /* A button label. */
                if (sArg[0] == '\0')
                {   /* An empty label would print nothing when chosen - the same */
                    /* as a timeout to the caller - so it is not allowed.        */
                    fprintf(stderr, "fbmorden: a button label may not be empty\n");
                    MAIN_PrintUsage(stderr);
                    return(FAILURE);
                }

                pConfig->FBMC_arrLabels[iPositional - 1] = sArg;
                pConfig->FBMC_iLabelCount = iPositional;
            }
            else
            {   /* A fourth label. */
                fprintf(stderr, "fbmorden: at most %d button labels\n", FBM_MAX_BUTTONS);
                MAIN_PrintUsage(stderr);
                return(FAILURE);
            }

            iPositional++;
            i++;
            continue;
        }

        if (strcmp(sArg, "--") == 0)
        {   /* End of options. */
            bOptionsDone = TRUE;
            i++;
            continue;
        }

        if ((strcmp(sArg, "--help") == 0) || (strcmp(sArg, "-h") == 0))
        {   /* Help: print and stop. */
            MAIN_PrintUsage(stderr);
            *pbExitNow = TRUE;
            return(SUCCESS);
        }

        if (strcmp(sArg, "--version") == 0)
        {   /* Version: print and stop. */
            printf("fbmorden %s (%s)\n", FBM_VERSION, BRD_NAME);
            *pbExitNow = TRUE;
            return(SUCCESS);
        }

        if (strcmp(sArg, "--verbose") == 0)
        {   /* Diagnostic logging on. */
            pConfig->FBMC_bVerbose = TRUE;
            i++;
            continue;
        }

        if (strcmp(sArg, "--grab") == 0)
        {   /* The touchscreen taken exclusively once it is open. */
            pConfig->FBMC_bGrab = TRUE;
            i++;
            continue;
        }

        if (strcmp(sArg, "--label") == 0)
        {   /* The answer as the chosen button's label, not its number. */
            pConfig->FBMC_bPrintLabel = TRUE;
            i++;
            continue;
        }

        if (strcmp(sArg, "--countdown") == 0)
        {   /* The time left shown in the top right corner, each second. */
            pConfig->FBMC_bCountdown = TRUE;
            i++;
            continue;
        }

        if (strcmp(sArg, "--draw-buttons") == 0)
        {   /* fbMorden's own buttons drawn over a background that has none. */
            pConfig->FBMC_bDrawButtons = TRUE;
            i++;
            continue;
        }

        /* Every other option takes one value. */
        if ((i + 1) >= iArgc)
        {   /* The value is missing (or the option is unknown and last). */
            fprintf(stderr, "fbmorden: %s needs a value (or is not an option)\n", sArg);
            MAIN_PrintUsage(stderr);
            return(FAILURE);
        }

        sValue = arrArgv[i + 1];

        if (strcmp(sArg, "--buttons") == 0)
        {   /* How many touch regions. */
            if ((MAIN_ParseInt(sValue, &iNumber) != SUCCESS) ||
                (iNumber < 1) || (iNumber > FBM_MAX_BUTTONS))
            {   /* Not 1..3. */
                fprintf(stderr, "fbmorden: --buttons must be 1 to %d\n", FBM_MAX_BUTTONS);
                return(FAILURE);
            }

            pConfig->FBMC_iButtons = iNumber;
        }
        else if (strcmp(sArg, "--background") == 0)
        {   /* The background / form image. */
            pConfig->FBMC_sBackgroundPath = sValue;
        }
        else if (strcmp(sArg, "--button-frame") == 0)
        {   /* Button art. */
            pConfig->FBMC_sFramePath = sValue;
        }
        else if (strcmp(sArg, "--button-frame-pressed") == 0)
        {   /* Pressed-button art. */
            pConfig->FBMC_sFramePressedPath = sValue;
        }
        else if (strcmp(sArg, "--timeout") == 0)
        {   /* The wait, in seconds. */
            if ((MAIN_ParseInt(sValue, &iNumber) != SUCCESS) ||
                (iNumber < FBM_TIMEOUT_MIN_SEC) || (iNumber > FBM_TIMEOUT_MAX_SEC))
            {   /* Outside the allowed range. */
                fprintf(stderr, "fbmorden: --timeout must be %d to %d seconds\n",
                        FBM_TIMEOUT_MIN_SEC, FBM_TIMEOUT_MAX_SEC);
                return(FAILURE);
            }

            pConfig->FBMC_iTimeoutSec = iNumber;
        }
        else if (strcmp(sArg, "--default") == 0)
        {   /* Resolved below, once the labels are all known. */
            sDefault = sValue;
        }
        else if (strcmp(sArg, "--fb") == 0)
        {   /* The framebuffer device. */
            pConfig->FBMC_sFbPath = sValue;
        }
        else if (strcmp(sArg, "--input") == 0)
        {   /* The touchscreen node. */
            pConfig->FBMC_sInputPath = sValue;
        }
        else if (strcmp(sArg, "--rotate") == 0)
        {   /* Touch rotation. */
            if ((MAIN_ParseInt(sValue, &iNumber) != SUCCESS) ||
                ((iNumber != 0) && (iNumber != 90) && (iNumber != 180) && (iNumber != 270)))
            {   /* Not a quarter turn. */
                fprintf(stderr, "fbmorden: --rotate must be 0, 90, 180 or 270\n");
                return(FAILURE);
            }

            pConfig->FBMC_iRotate = iNumber;
        }
        else if (strcmp(sArg, "--window") == 0)
        {   /* The windows board's window size, WIDTHxHEIGHT. */
            if (Main_ParseSize(sValue, &pConfig->FBMC_iWindowWidth, &pConfig->FBMC_iWindowHeight) != SUCCESS)
            {   /* Not two whole numbers in range, joined by an x. */
                fprintf(stderr, "fbmorden: --window must be WIDTHxHEIGHT, each %d to %d\n",
                        FBM_WINDOW_MIN, FBM_WINDOW_MAX);
                return(FAILURE);
            }
        }
        else if (strcmp(sArg, "--theme") == 0)
        {   /* The theme: already applied by the scan before this loop. */
        }
        else if ((strcmp(sArg, "--color-bg") == 0) || (strcmp(sArg, "--color-text") == 0) ||
                 (strcmp(sArg, "--color-button") == 0) || (strcmp(sArg, "--color-button-pressed") == 0) ||
                 (strcmp(sArg, "--color-label") == 0) || (strcmp(sArg, "--color-countdown") == 0))
        {   /* One of the six colors: parsed once here, then stored by name. */
            if (Main_ParseColor(sValue, &uColor) != SUCCESS)
            {   /* Not RRGGBB. */
                fprintf(stderr, "fbmorden: %s must be a color as RRGGBB (six hex digits, '#' optional)\n", sArg);
                return(FAILURE);
            }

            if (strcmp(sArg, "--color-bg") == 0)
            {   /* The fill under everything. */
                pConfig->FBMC_uColorBackground = uColor;
            }
            else if (strcmp(sArg, "--color-text") == 0)
            {   /* The message. */
                pConfig->FBMC_uColorText = uColor;
            }
            else if (strcmp(sArg, "--color-button") == 0)
            {   /* A drawn button; its pressed color follows below unless given. */
                pConfig->FBMC_uColorButton = uColor;
                bButtonGiven = TRUE;
            }
            else if (strcmp(sArg, "--color-button-pressed") == 0)
            {   /* A drawn button held down. */
                pConfig->FBMC_uColorPressed = uColor;
                bPressedGiven = TRUE;
            }
            else if (strcmp(sArg, "--color-label") == 0)
            {   /* Button text. */
                pConfig->FBMC_uColorLabel = uColor;
            }
            else
            {   /* --color-countdown, the one left. */
                pConfig->FBMC_uColorCountdown = uColor;
            }
        }
        else if (strcmp(sArg, "--button-color") == 0)
        {   /* One button's own color, N=RRGGBB: a digit 1..FBM_MAX_BUTTONS, */
            /* an '=', then the color.                                         */
            if ((sValue[0] < '1') || (sValue[0] > ('0' + FBM_MAX_BUTTONS)) || (sValue[1] != '=') ||
                (Main_ParseColor(sValue + 2, &uColor) != SUCCESS))
            {   /* Not N=RRGGBB. */
                fprintf(stderr, "fbmorden: --button-color must be N=RRGGBB, N 1 to %d\n", FBM_MAX_BUTTONS);
                return(FAILURE);
            }

            pConfig->FBMC_arrButtonColor[sValue[0] - '1']    = uColor;
            pConfig->FBMC_arrHasButtonColor[sValue[0] - '1'] = TRUE;
        }
        else if (strcmp(sArg, "--button-style") == 0)
        {   /* How a drawn button is shaped. */
            if (strcmp(sValue, "flat") == 0)
            {   /* Square corners. */
                pConfig->FBMC_enmButtonStyle = FBM_STYLE_FLAT;
            }
            else if (strcmp(sValue, "rounded") == 0)
            {   /* Smooth rounded corners. */
                pConfig->FBMC_enmButtonStyle = FBM_STYLE_ROUNDED;
            }
            else if (strcmp(sValue, "shaded") == 0)
            {   /* Rounded, shaded, with a rim. */
                pConfig->FBMC_enmButtonStyle = FBM_STYLE_SHADED;
            }
            else if (strcmp(sValue, "outline") == 0)
            {   /* Rounded, a dark fill ringed in the color. */
                pConfig->FBMC_enmButtonStyle = FBM_STYLE_OUTLINE;
            }
            else
            {   /* Not a style. */
                fprintf(stderr, "fbmorden: --button-style must be flat, rounded, shaded or outline\n");
                return(FAILURE);
            }
        }
        else if (strcmp(sArg, "--button-radius") == 0)
        {   /* The corner radius, pixels. */
            if ((MAIN_ParseInt(sValue, &iNumber) != SUCCESS) || (iNumber < 0) || (iNumber > FBM_RADIUS_MAX))
            {   /* Outside the allowed range. */
                fprintf(stderr, "fbmorden: --button-radius must be 0 to %d pixels\n", FBM_RADIUS_MAX);
                return(FAILURE);
            }

            pConfig->FBMC_iButtonRadius = iNumber;
        }
        else
        {   /* Not an option this program has. */
            fprintf(stderr, "fbmorden: unknown option %s\n", sArg);
            MAIN_PrintUsage(stderr);
            return(FAILURE);
        }

        /* The option and its value are consumed. */
        i += 2;
    }

    if ((bButtonGiven != FALSE) && (bPressedGiven == FALSE))
    {   /* A button color with no pressed color of its own: the theme's    */
        /* pressed color would belong to another button color, so the press */
        /* is this one darkened instead, the way a pressed look is made     */
        /* for art.                                                         */
        pConfig->FBMC_uColorPressed = FORM_DarkenColor(pConfig->FBMC_uColorButton);
    }

    /* The button count: the labels' count unless --buttons said otherwise. */
    if (pConfig->FBMC_iButtons == 0)
    {   /* Not given: one button per label. */
        pConfig->FBMC_iButtons = pConfig->FBMC_iLabelCount;
    }

    if (pConfig->FBMC_iButtons == 0)
    {   /* Neither labels nor --buttons: nothing to tap. */
        fprintf(stderr, "fbmorden: no buttons - give 1 to %d labels, or --buttons N\n", FBM_MAX_BUTTONS);
        MAIN_PrintUsage(stderr);
        return(FAILURE);
    }

    if (pConfig->FBMC_iLabelCount > pConfig->FBMC_iButtons)
    {   /* A label for a button that does not exist. */
        fprintf(stderr, "fbmorden: %d labels given for %d buttons\n",
                pConfig->FBMC_iLabelCount, pConfig->FBMC_iButtons);
        return(FAILURE);
    }

    if (sDefault != NULL)
    {   /* Resolve --default: a label spelled exactly, else a button number. */
        for (i = 0; i < pConfig->FBMC_iLabelCount; i++)
        {   /* One label per iteration; the first exact match wins. */
            if ((pConfig->FBMC_iDefaultButton == FBM_NO_DEFAULT) &&
                (strcmp(sDefault, pConfig->FBMC_arrLabels[i]) == 0))
            {   /* This label. */
                pConfig->FBMC_iDefaultButton = i;
            }
        }

        if ((pConfig->FBMC_iDefaultButton == FBM_NO_DEFAULT) &&
            (MAIN_ParseInt(sDefault, &iNumber) == SUCCESS) &&
            (iNumber >= 1) && (iNumber <= pConfig->FBMC_iButtons))
        {   /* Not a label, but a button number. */
            pConfig->FBMC_iDefaultButton = iNumber - 1;
        }

        if (pConfig->FBMC_iDefaultButton == FBM_NO_DEFAULT)
        {   /* Neither: it names no button. */
            fprintf(stderr, "fbmorden: --default \"%s\" is not a label or a button number 1 to %d\n",
                    sDefault, pConfig->FBMC_iButtons);
            return(FAILURE);
        }
    }

    /* The command line is complete and consistent. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* MAIN_Show:                                                               */
/*                                                                          */
/* Composes the frame (with one button pressed, or none, and the countdown  */
/* when one is shown) and puts it on the panel whole.  A full frame every   */
/* time is simpler than tracking what changed, and it happens only at the   */
/* start, when a finger goes down, moves off or comes up, and - with        */
/* --countdown - once a second, which a 532x300 panel copies with ease.     */
/*                                                                          */
/* Arguments:                                                               */
/*     pForm        : the built form.                                       */
/*     pFormat      : the form buffers' pixel format.                       */
/*     iPressed     : the button to show pressed, or -1.                    */
/*     iSecondsLeft : the countdown's seconds, or -1 for no countdown.      */
/*                                                                          */
/* Returns:                                                                 */
/*     void : the panel shows the frame.                                    */
/*--------------------------------------------------------------------------*/

static void MAIN_Show(FORM_Form *pForm, const PIX_Format *pFormat, int iPressed, int iSecondsLeft)
{
    /* Compose the frame in memory, then hand it to the panel. */
    FORM_Render(pForm, iPressed, iSecondsLeft);
    PNL_Show(pForm->FRM_pFrame, pFormat, pForm->FRM_iWidth, pForm->FRM_iHeight);
}

/*--------------------------------------------------------------------------*/
/* MAIN_WaitForTap:                                                         */
/*                                                                          */
/* The wait loop: wait on the panel until the deadline, turning its pointer */
/* events into a tap.  A finger going down notes the button under it; while */
/* it stays down the button is shown pressed only while the finger is still */
/* over it (sliding off un-presses it, so a person can change their mind);  */
/* coming up over the SAME button is the tap.  Coming up anywhere else      */
/* chooses nothing.  The deadline is the loop's own, compared on the        */
/* panel's monotonic clock at every wake.  With a countdown, the loop also  */
/* wakes each time the whole seconds left change, and redraws the frame     */
/* with the new count (keeping whatever button is shown pressed).           */
/*                                                                          */
/* Arguments:                                                               */
/*     pForm      : the built form.                                         */
/*     pFormat    : the form buffers' pixel format.                         */
/*     iTimeoutMs : how long to wait.                                       */
/*     bCountdown : TRUE to keep the countdown on the panel current; the    */
/*                  caller's first frame already shows the full count.      */
/*     piChosen   : receives the tapped button, or -1.                      */
/*     pbStopped  : receives TRUE when a stop ended the wait.               */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS when the wait ended normally (a tap, the deadline, or  */
/*           a stop - *piChosen and *pbStopped say which), or FAILURE       */
/*           (logged) when the touch device failed.                         */
/*--------------------------------------------------------------------------*/

static int MAIN_WaitForTap(FORM_Form *pForm, const PIX_Format *pFormat, int iTimeoutMs,
                           int bCountdown, int *piChosen, int *pbStopped)
{
    INP_PointerEvent arrEvents[MAIN_MAX_EVENTS];   // one wait's pointer events
    PNL_enmWait      enmWoke;                      // what ended one wait on the panel
    long long        llSleep;                      // how long one wait may sleep, ms
    int              iSecondsLeft;                 // whole seconds left, rounded up: what the countdown shows
    int              iSecondsShown;                // the count on the panel now, or -1 with no countdown
    long long        llDeadline;                   // when the wait ends, monotonic ms
    long long        llRemaining;                  // time left, ms
    int              bDown;                        // TRUE while a finger is down
    int              iDownButton;                  // the button the finger went down on, or -1
    int              iUnder;                       // the button under the finger now, or -1
    int              iShown;                       // the button currently shown pressed, or -1
    int              iWant;                        // the button that should be shown pressed, or -1
    int              iCount;                       // events from one wait
    int              i;

    /* Nothing chosen, not stopped, no finger down, nothing shown pressed    */
    /* (the caller has just shown the plain prompt), and the deadline fixed  */
    /* once, up front.  The count on the panel is the caller's first frame's: */
    /* the whole timeout in seconds, rounded up as below, or none.           */
    *piChosen   = -1;
    *pbStopped  = FALSE;
    bDown       = FALSE;
    iDownButton = -1;
    iShown      = -1;
    llDeadline  = PNL_NowMs() + (long long)iTimeoutMs;

    if (bCountdown != FALSE)
    {   /* A countdown: the full count is what the first frame shows. */
        iSecondsShown = (iTimeoutMs + 999) / 1000;
    }
    else
    {   /* No countdown: nothing is shown, and -1 tells FORM_Render so. */
        iSecondsShown = -1;
    }

    while ((*piChosen < 0) && !(*pbStopped))
    {   /* One wake-up (pointer events, a countdown tick, the deadline, or a */
        /* stop) per iteration.                                              */
        llRemaining = llDeadline - PNL_NowMs();

        if (llRemaining <= 0)
        {   /* The deadline has passed. */
            break;
        }

        /* Without a countdown the wait may sleep all the time left. */
        llSleep = llRemaining;

        if (bCountdown != FALSE)
        {   /* A countdown: show the whole seconds left, ROUNDED UP - 30 s */
            /* left shows 0:30 until it is under 29 s, and the last second  */
            /* shows 0:01, never 0:00, because at 0 the wait is over.  When */
            /* the count changed since the frame on the panel, the frame is */
            /* redrawn, keeping the button shown pressed.  The sleep then   */
            /* ends no later than the moment the count next drops, when the */
            /* time left reaches one second less than it shows (always more */
            /* than 0 ms away, by the rounding up), so each second wakes    */
            /* the loop once to redraw.                                     */
            iSecondsLeft = (int)((llRemaining + 999) / 1000);

            if (iSecondsLeft != iSecondsShown)
            {   /* The count moved on: redraw with the new one. */
                MAIN_Show(pForm, pFormat, iShown, iSecondsLeft);
                iSecondsShown = iSecondsLeft;
            }

            llSleep = llRemaining - ((long long)(iSecondsLeft - 1) * 1000);
        }

        /* Sleep on the panel until it has events or a stop, no longer than */
        /* llSleep: the time left, or the next countdown tick.  A wait that  */
        /* ends on a tick delivers no events, and the loop goes round.       */
        enmWoke = PNL_Wait((int)llSleep, arrEvents, MAIN_MAX_EVENTS, &iCount);

        if (enmWoke == PNL_WAIT_FAILED)
        {   /* The touch device failed (already logged). */
            return(FAILURE);
        }

        if (enmWoke == PNL_WAIT_STOP)
        {   /* A stop: the loop test ends the wait. */
            *pbStopped = TRUE;
            continue;
        }

        for (i = 0; (i < iCount) && (*piChosen < 0); i++)
        {   /* One pointer event per iteration, in order, until a tap. */
            iUnder = FORM_ButtonAt(pForm, arrEvents[i].pe_iX, arrEvents[i].pe_iY);

            if (((arrEvents[i].pe_iButtonMask & 1) != 0) && (bDown == FALSE))
            {   /* A finger came down: remember what it came down on. */
                bDown       = TRUE;
                iDownButton = iUnder;
            }
            else if (((arrEvents[i].pe_iButtonMask & 1) == 0) && (bDown != FALSE))
            {   /* The finger came up: a tap if it is still on its button. */
                bDown = FALSE;

                if ((iDownButton >= 0) && (iUnder == iDownButton))
                {   /* Down and up on the same button: chosen. */
                    *piChosen = iDownButton;
                }

                iDownButton = -1;
            }
            else
            {   /* A move with the finger down, or a move with it up. */
            }

            /* Show pressed only the button the finger went down on, and only */
            /* while the finger is still over it.                             */
            if ((bDown != FALSE) && (iDownButton >= 0) && (iUnder == iDownButton))
            {   /* Holding its own button. */
                iWant = iDownButton;
            }
            else
            {   /* Up, or slid off. */
                iWant = -1;
            }

            if ((iWant != iShown) && (*piChosen < 0))
            {   /* The pressed look changed: redraw.  (After a tap there is no */
                /* point - the panel is blanked next.)                          */
                MAIN_Show(pForm, pFormat, iWant, iSecondsShown);
                iShown = iWant;
            }
        }
    }

    /* The wait ended without a device failure.  (A timeout needs no case    */
    /* of its own above: it delivers no events, and the deadline test at    */
    /* the top of the loop ends the wait.)                                  */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* main:                                                                    */
/*                                                                          */
/* Parses the command line, takes the panel, builds and shows the prompt,   */
/* waits, then blanks the panel, gives it back and reports.  Every path     */
/* after the panel is taken goes through the same release, so the panel is  */
/* never left showing a prompt nobody is waiting on.                        */
/*                                                                          */
/* Arguments:                                                               */
/*     argc : argument count.                                               */
/*     argv : the arguments (see the file header).                          */
/*                                                                          */
/* Returns:                                                                 */
/*     int : FBM_EXIT_PRESSED, FBM_EXIT_TIMEOUT, FBM_EXIT_DEVICE or         */
/*           FBM_EXIT_USAGE (see fbmorden.h).                               */
/*--------------------------------------------------------------------------*/

int main(int argc, char **argv)
{
    FBM_Config config;                       // the command line's choices
    FORM_Form  form;                         // the prompt's picture
    PIX_Format fmtForm;                      // the form buffers' pixel format
    int        iWidth;                       // the panel's width, from the panel
    int        iHeight;                      // its height
    int        bExitNow;                     // TRUE after --help / --version
    int        bStopped;                     // TRUE when a stop ended the wait
    int        iChosen;                      // the tapped button, or -1
    int        iExit;                        // the exit code

    /* STEP 1: the command line - checked whole before any device is touched. */
    if (MAIN_ParseArgs(argc, argv, &config, &bExitNow) != SUCCESS)
    {   /* Wrong (already explained on stderr). */
        return(FBM_EXIT_USAGE);
    }

    if (bExitNow != FALSE)
    {   /* --help or --version was answered. */
        return(0);
    }

    /* Diagnostics on or off, before anything below can log. */
    LOG_SetVerbose(config.FBMC_bVerbose);

    /* STEP 2: the panel - on a Linux board the stop signals, the            */
    /* framebuffer, the touchscreen, the grab and the backlight; on Windows   */
    /* the test window.  Its size is the panel's own.                         */
    if (PNL_Open(&config, &iWidth, &iHeight) != SUCCESS)
    {   /* Nothing to show on or nothing to touch (already logged; the panel  */
        /* has given back whatever it had taken).                              */
        return(FBM_EXIT_DEVICE);
    }

    /* STEP 3: the prompt, built at the panel's size and shown. */
    FORM_GetPixelFormat(&fmtForm);

    if (FORM_Build(&form, &config, iWidth, iHeight) != SUCCESS)
    {   /* Bad art or no memory (already logged); nothing was drawn yet. */
        FORM_Free(&form);
        PNL_Close();
        return(FBM_EXIT_DEVICE);
    }

    /* The first frame: nothing pressed, and with --countdown the whole    */
    /* timeout as the count (the wait loop keeps it current from here).    */
    if (config.FBMC_bCountdown != FALSE)
    {   /* The full count shown from the first frame. */
        MAIN_Show(&form, &fmtForm, -1, config.FBMC_iTimeoutSec);
    }
    else
    {   /* No countdown. */
        MAIN_Show(&form, &fmtForm, -1, -1);
    }

    /* STEP 4: the wait, and what it ended in. */
    iChosen  = -1;
    bStopped = FALSE;

    if (MAIN_WaitForTap(&form, &fmtForm, config.FBMC_iTimeoutSec * 1000, config.FBMC_bCountdown,
                        &iChosen, &bStopped) != SUCCESS)
    {   /* The touch device failed mid-wait. */
        iExit = FBM_EXIT_DEVICE;
    }
    else if (iChosen >= 0)
    {   /* A tap. */
        iExit = FBM_EXIT_PRESSED;
    }
    else if (bStopped)
    {   /* A stop ended it: nobody chose, and --default is for a timeout,    */
        /* not for being stopped.                                             */
        iExit = FBM_EXIT_TIMEOUT;
    }
    else if (config.FBMC_iDefaultButton != FBM_NO_DEFAULT)
    {   /* Timed out, with a default to answer instead. */
        iChosen = config.FBMC_iDefaultButton;
        iExit   = FBM_EXIT_PRESSED;
    }
    else
    {   /* Timed out, no default. */
        iExit = FBM_EXIT_TIMEOUT;
    }

    /* STEP 5: blank the panel (on a page-flipped framebuffer, both pages:   */
    /* the close pans back to the page that was showing at the start, and    */
    /* it must not come back holding the prompt), then release everything.   */
    PNL_Blank();
    FORM_Free(&form);
    PNL_Close();

    /* STEP 6: the answer on stdout.  By default it is a number on every    */
    /* outcome the wait reached - the chosen button's, 1..3, or 0 for none  */
    /* (a timeout with no --default, or a stop) - so a script can test it   */
    /* without knowing the labels.  A device failure prints nothing: the    */
    /* exit code, 2, says the prompt never ran its course.                  */
    if (!config.FBMC_bPrintLabel)
    {   /* The number. */
        if (iExit == FBM_EXIT_PRESSED)
        {   /* A button: its 1-based number. */
            printf("%d\n", iChosen + 1);
        }
        else if (iExit == FBM_EXIT_TIMEOUT)
        {   /* No button: 0. */
            printf("0\n");
        }
        else
        {   /* The panel failed: nothing to say on stdout. */
        }
    }
    else if (iExit == FBM_EXIT_PRESSED)
    {   /* --label, and a button chosen: its label, or its number when it */
        /* has none.  Nothing is printed when none was chosen.            */
        if (iChosen < config.FBMC_iLabelCount)
        {   /* Labelled. */
            printf("%s\n", config.FBMC_arrLabels[iChosen]);
        }
        else
        {   /* Unlabelled: 1-based number. */
            printf("%d\n", iChosen + 1);
        }
    }
    else
    {   /* --label, and no button chosen: stdout stays empty. */
    }

    fflush(stdout);

    /* The exit code is the other half of the answer. */
    return(iExit);
}
