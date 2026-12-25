/*--------------------------------------------------------------------------*/
/* SPDX-License-Identifier: GPL-2.0-or-later                                */
/* Copyright (c) 2026 B. C. Services                                        */
/*                                                                          */
/* Licensed under the GNU General Public License version 2 or later --      */
/* see LICENSE beside this source.  GPL-2.0 full text in GPL-2.0.txt.       */
/*--------------------------------------------------------------------------*/
/* form.h:                                                                  */
/*                                                                          */
/* The prompt's picture: where the buttons are, what is drawn, and which    */
/* button a touch lands on.  It composes the whole frame in memory, in a    */
/* 32-bit buffer the framebuffer can take as a straight copy, and knows     */
/* nothing about the framebuffer or the touchscreen themselves - so it can  */
/* be driven, and its output checked, on any machine.                       */
/*                                                                          */
/* THE BUTTON POSITIONS ARE FIXED.  They follow from the panel size and the */
/* button count alone (FORM_LayoutButtons), so a person drawing a whole     */
/* form as one image knows where to put its buttons, and the touch regions  */
/* are the same rectangles whatever is drawn in them.  One row along the    */
/* bottom:                                                                  */
/*                                                                          */
/*     row_y  = H - FORM_BOTTOM_MARGIN - FORM_ROW_HEIGHT                    */
/*     usable = W - 2 * FORM_SIDE_MARGIN - (N - 1) * FORM_BUTTON_GAP        */
/*     each button is usable / N wide, at x = FORM_SIDE_MARGIN + i *        */
/*     (width + FORM_BUTTON_GAP), and the last one also takes the           */
/*     remainder of the division so the row ends exactly at the margin.     */
/*                                                                          */
/* On a 532x300 panel that is (16,228,500,56) for one button;               */
/* (16,228,244,56) and (272,228,244,56) for two; and (16,228,158,56),       */
/* (186,228,158,56) and (356,228,160,56) for three.  The message area is    */
/* everything above the row, inside the side margins - and, with           */
/* --countdown, below the countdown's line at the top, so the message never */
/* runs under it.                                                           */
/*                                                                          */
/* What is drawn, in order:                                                 */
/*     1. the background - the --background image over a dark fill, or the  */
/*        fill alone;                                                       */
/*     2. the message, word-wrapped and centred, in the largest of the      */
/*        font's faces (font.h) that fits;                                  */
/*     3. the buttons - UNLESS a background was given with no labels at     */
/*        all, which is a pre-drawn form whose image already has them.      */
/*        Otherwise each button gets its art (the --button-frame image,     */
/*        stretched to the button as a 9-slice; or, with no background, a   */
/*        button fbMorden draws itself in the theme's style - flat,         */
/*        rounded, shaded or outline - and color; or, over a background     */
/*        with no frame, none) and its text: its label, or its number when  */
/*        it has no label.                                                  */
/*                                                                          */
/* A button held down is shown pressed: the --button-frame-pressed image if */
/* there is one, the pressed color on a button fbMorden draws, and otherwise */
/* the button's rectangle darkened - which is what gives a pre-drawn form   */
/* touch feedback without any extra art.                                    */
/*                                                                          */
/* With --countdown, every frame composed also carries the time left, as    */
/* M:SS, right-aligned in the top right corner over whatever is there (on a */
/* pre-drawn form, the image's own corner): the caller passes the seconds   */
/* to show each time it composes a frame.                                   */
/*--------------------------------------------------------------------------*/

#ifndef FBMORDEN_FORM_H
#define FBMORDEN_FORM_H

#include <stdint.h>

#include "fbmorden.h"
#include "pixfmt.h"
#include "png.h"

/*--------------------------------------------------------------------------*/
/* The fixed layout, in screen pixels (see the header above).               */
/*--------------------------------------------------------------------------*/

#define FORM_SIDE_MARGIN      16             // left and right margin of the button row and the message area
#define FORM_BUTTON_GAP       12             // space between two buttons
#define FORM_ROW_HEIGHT       56             // height of every button
#define FORM_BOTTOM_MARGIN    16             // space between the button row and the bottom edge
#define FORM_LABEL_PADDING     8             // least space kept between a label and its button's edges
#define FORM_COUNTDOWN_TOP     8             // --countdown: the top of its line, below the panel's top edge
#define FORM_COUNTDOWN_FACE    1             // --countdown: the font face it is drawn in (font.h; 1 = the 24-pixel face)

/*--------------------------------------------------------------------------*/
/* The default theme, "dark" (0x00RRGGBB) - the colors and button shape a   */
/* prompt has with no --theme and no --color- option; FORM_ApplyTheme's     */
/* table holds them and the other themes.                                   */
/*--------------------------------------------------------------------------*/

#define FORM_COLOR_BACKGROUND  0x101418u     // the flat fill: near-black with a little blue
#define FORM_COLOR_MESSAGE     0xECEFF1u     // message text: off-white, softer than pure white on the dark fill
#define FORM_COLOR_BUTTON      0x2196F3u     // a drawn button: the blue of the Grumpy family of screens
#define FORM_COLOR_PRESSED     0x1565C0u     // a drawn button held down: the same blue, darker
#define FORM_COLOR_LABEL       0xFFFFFFu     // button text: white, on blue or on art
#define FORM_COLOR_COUNTDOWN   0xB0BEC5u     // --countdown's text: a blue-grey, quieter than the message
#define FORM_RADIUS_DEFAULT    8             // the default theme's button corner radius, pixels
#define FORM_DARKEN_NUM        3             // a darkened press keeps 3/5 of each channel ...
#define FORM_DARKEN_DEN        5             // ... (the pressed look for art without a pressed image, and a derived pressed color)
#define FORM_OUTLINE_WIDTH     2             // an outline button's rim, pixels
#define FORM_THEME_NAMES       "dark, light, contrast, slate, outline, lime"   // FORM_ApplyTheme's names, for the usage text

/*--------------------------------------------------------------------------*/
/* FORM_Rect:                                                               */
/*                                                                          */
/* A rectangle in screen pixels: its top-left corner and its size.          */
/*--------------------------------------------------------------------------*/

typedef struct
{
    int FRCT_iX;                             // left edge
    int FRCT_iY;                             // top edge
    int FRCT_iW;                             // width
    int FRCT_iH;                             // height
} FORM_Rect;

/*--------------------------------------------------------------------------*/
/* FORM_Form:                                                               */
/*                                                                          */
/* A built prompt: the layout, the loaded art and three frame buffers of    */
/* FRM_iWidth * FRM_iHeight 0x00RRGGBB pixels.  FRM_pPlate is everything    */
/* under the buttons (background and message); FRM_pBase adds the buttons   */
/* in their normal state; FRM_pFrame is what FORM_Render last composed for  */
/* the panel.  The plate is kept so a pressed button can be redrawn from    */
/* what lies beneath it instead of over its own normal art.  The config is  */
/* borrowed, not copied, and must outlive the form.                         */
/*--------------------------------------------------------------------------*/

typedef struct
{
    int               FRM_iWidth;                              // panel width in pixels
    int               FRM_iHeight;                             // panel height in pixels
    const FBM_Config *FRM_pConfig;                             // the command line's choices (borrowed)

    int               FRM_iButtons;                            // touch regions, 1..FBM_MAX_BUTTONS
    FORM_Rect         FRM_arrButtons[FBM_MAX_BUTTONS];         // their fixed rectangles, left to right
    int               FRM_bDrawButtons;                        // FALSE for a pre-drawn form: the image has the buttons
    int               FRM_iLabelFace;                          // the one font face every button's text is drawn in (font.h)

    PNG_Image         FRM_imgBackground;                       // --background, or empty
    PNG_Image         FRM_imgFrame;                            // --button-frame, or empty
    PNG_Image         FRM_imgFramePressed;                     // --button-frame-pressed, or empty

    uint32_t         *FRM_pPlate;                              // background + message
    uint32_t         *FRM_pBase;                               // plate + buttons, none pressed
    uint32_t         *FRM_pFrame;                              // the frame last composed by FORM_Render
} FORM_Form;

/*--------------------------------------------------------------------------*/
/* FORM_LayoutButtons:                                                      */
/*                                                                          */
/* Computes the fixed button rectangles for a panel size and a button       */
/* count (the formula in the header above).  Exposed so a test or a form    */
/* designer can print the positions for a panel.                            */
/*                                                                          */
/* Arguments:                                                               */
/*     iWidth   : panel width.                                              */
/*     iHeight  : panel height.                                             */
/*     iButtons : button count, 1..FBM_MAX_BUTTONS.                         */
/*     pArrOut  : receives iButtons rectangles, left to right.              */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE when the panel is too small for the row    */
/*           (a button narrower than one pixel, or no room above it).       */
/*--------------------------------------------------------------------------*/

int FORM_LayoutButtons(int iWidth, int iHeight, int iButtons, FORM_Rect *pArrOut);

/*--------------------------------------------------------------------------*/
/* FORM_GetPixelFormat:                                                     */
/*                                                                          */
/* Describes the form's buffers to the framebuffer blit: 4 bytes per pixel, */
/* 8 bits each of red at bit 16, green at 8 and blue at 0, in the machine's */
/* own byte order (read at run time, so a big-endian machine is described   */
/* truthfully too).  On the sunxi panel this equals the framebuffer's own   */
/* layout, so a frame is copied rather than converted.                      */
/*                                                                          */
/* Arguments:                                                               */
/*     pOut : receives the format.                                          */
/*                                                                          */
/* Returns:                                                                 */
/*     void : fills *pOut.                                                  */
/*--------------------------------------------------------------------------*/

void FORM_GetPixelFormat(PIX_Format *pOut);

/*--------------------------------------------------------------------------*/
/* FORM_Build:                                                              */
/*                                                                          */
/* Lays out and draws the prompt for a panel: loads the PNG art the config  */
/* names, computes the button rectangles, chooses the text faces, and      */
/* composes the plate and the base frames.  Warnings (a background of the   */
/* wrong size, a message or label cut to fit) are logged and the build      */
/* goes on; anything that makes the prompt impossible is a failure.         */
/*                                                                          */
/* Arguments:                                                               */
/*     pForm   : the form to build; zeroed first.                           */
/*     pConfig : the command line's choices; borrowed for the form's life.  */
/*     iWidth  : panel width.                                               */
/*     iHeight : panel height.                                              */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS with the form ready to render, or FAILURE (logged): a  */
/*           PNG could not be used, the panel is too small, or memory ran   */
/*           out.  FORM_Free is safe after either result.                   */
/*--------------------------------------------------------------------------*/

int FORM_Build(FORM_Form *pForm, const FBM_Config *pConfig, int iWidth, int iHeight);

/*--------------------------------------------------------------------------*/
/* FORM_ApplyTheme:                                                         */
/*                                                                          */
/* Sets a config's look - the six colors, the button style and the corner   */
/* radius - to one of the named themes (FORM_THEME_NAMES), and clears any   */
/* per-button color.  main() applies the --theme named (or "dark") first   */
/* and the --color- and --button- options over it, so an option always     */
/* wins whatever order the command line gives them in.                      */
/*                                                                          */
/* Arguments:                                                               */
/*     pConfig : the config whose look is set.                              */
/*     sName   : the theme's name, as FORM_THEME_NAMES spells it.           */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (nothing changed) for a name not known.    */
/*--------------------------------------------------------------------------*/

int FORM_ApplyTheme(FBM_Config *pConfig, const char *sName);

/*--------------------------------------------------------------------------*/
/* FORM_DarkenColor:                                                        */
/*                                                                          */
/* A color darkened as a press darkens art: each channel kept at            */
/* FORM_DARKEN_NUM / FORM_DARKEN_DEN.  It is the pressed look of a button   */
/* whose color was given without its own pressed color.                     */
/*                                                                          */
/* Arguments:                                                               */
/*     uColor : the color, 0x00RRGGBB.                                      */
/*                                                                          */
/* Returns:                                                                 */
/*     uint32_t : the darkened color.                                       */
/*--------------------------------------------------------------------------*/

uint32_t FORM_DarkenColor(uint32_t uColor);

/*--------------------------------------------------------------------------*/
/* FORM_Render:                                                             */
/*                                                                          */
/* Composes FRM_pFrame: the base frame, with one button shown pressed when  */
/* iPressed names one, and the countdown in the top right corner when       */
/* iSecondsLeft is 0 or more.  The frame is rebuilt whole from the base     */
/* each time, so the last countdown's digits never linger under the next.   */
/*                                                                          */
/* Arguments:                                                               */
/*     pForm        : a built form.                                         */
/*     iPressed     : 0-based button to show pressed, or -1 for none.       */
/*     iSecondsLeft : the seconds to show as M:SS, or -1 for no countdown.  */
/*                                                                          */
/* Returns:                                                                 */
/*     void : FRM_pFrame holds the frame to present.                        */
/*--------------------------------------------------------------------------*/

void FORM_Render(FORM_Form *pForm, int iPressed, int iSecondsLeft);

/*--------------------------------------------------------------------------*/
/* FORM_ButtonAt:                                                           */
/*                                                                          */
/* Which button a point on the panel falls in, by the fixed rectangles: a   */
/* button covers its left and top edges and stops one pixel before its      */
/* right and bottom edges, so the gaps and margins belong to no button.     */
/* main() asks it for every pointer event - a finger coming down, moving    */
/* and coming up - which is how a tap and the pressed look are decided.     */
/*                                                                          */
/* Arguments:                                                               */
/*     pForm : a built form.                                                */
/*     iX    : panel x.                                                     */
/*     iY    : panel y.                                                     */
/*                                                                          */
/* Returns:                                                                 */
/*     int : the 0-based button, or -1 when the point is in none.           */
/*--------------------------------------------------------------------------*/

int FORM_ButtonAt(const FORM_Form *pForm, int iX, int iY);

/*--------------------------------------------------------------------------*/
/* FORM_Free:                                                               */
/*                                                                          */
/* Releases the frames and the art.  Safe on a zeroed form and after a      */
/* failed FORM_Build.                                                       */
/*                                                                          */
/* Arguments:                                                               */
/*     pForm : the form.                                                    */
/*                                                                          */
/* Returns:                                                                 */
/*     void : every buffer is freed and every pointer NULL.                 */
/*--------------------------------------------------------------------------*/

void FORM_Free(FORM_Form *pForm);

#endif // FBMORDEN_FORM_H
