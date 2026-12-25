/*--------------------------------------------------------------------------*/
/* SPDX-License-Identifier: GPL-2.0-or-later                                */
/* Copyright (c) 2026 B. C. Services                                        */
/*                                                                          */
/* Licensed under the GNU General Public License version 2 or later --      */
/* see LICENSE beside this source.  GPL-2.0 full text in GPL-2.0.txt.       */
/*--------------------------------------------------------------------------*/
/* form.c:                                                                  */
/*                                                                          */
/* Implementation of the prompt's picture declared in form.h.  The drawing  */
/* primitives come first (fill, scaled alpha blend, 9-slice, darken, copy), */
/* then the text layout (word wrap and face choice), then the buttons, and  */
/* last the public entry points that tie them together.  Every primitive    */
/* clips to the canvas, so no rectangle, image or string - whatever its     */
/* size or position - can write outside the frame buffer.                   */
/*--------------------------------------------------------------------------*/

#include "form.h"
#include "font.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*--------------------------------------------------------------------------*/
/* Message layout limits.                                                   */
/*--------------------------------------------------------------------------*/

#define FORM_MAX_LINES  64                   // most message lines stored and drawn; on the reference panel a face fits 10 lines at most, so this is never reached there

/*--------------------------------------------------------------------------*/
/* Form_strctTheme: one named look for --theme - documentation table.       */
/*--------------------------------------------------------------------------*/

typedef struct
{
    const char        *fth_sName;            // the name --theme takes
    uint32_t           fth_uBackground;      // the flat fill, 0x00RRGGBB
    uint32_t           fth_uText;            // the message text
    uint32_t           fth_uButton;          // a drawn button
    uint32_t           fth_uPressed;         // a drawn button held down
    uint32_t           fth_uLabel;           // button text
    uint32_t           fth_uCountdown;       // the countdown's text
    FBM_enmButtonStyle fth_enmStyle;         // how a drawn button is shaped
    int                fth_iRadius;          // its corner radius, pixels
} Form_strctTheme;

/*--------------------------------------------------------------------------*/
/* The themes --theme offers (FORM_THEME_NAMES lists the names; "dark" is   */
/* the default and carries form.h's FORM_COLOR_ values).  Three are our     */
/* own reading of other screens' looks, not copies of them: "slate" the     */
/* GrumpyScreen family's grey buttons on its dark grey page, "outline"      */
/* HelixScreen's dark buttons ringed in the accent color, "lime" the stock  */
/* Elegoo screen's green on black - constant data, nothing writes it.       */
/*--------------------------------------------------------------------------*/

static Form_strctTheme FORM_arrThemes[] =
{
    /* name        background  text       button     pressed    label      countdown  style              radius */
    { "dark",     FORM_COLOR_BACKGROUND, FORM_COLOR_MESSAGE, FORM_COLOR_BUTTON, FORM_COLOR_PRESSED,
                  FORM_COLOR_LABEL, FORM_COLOR_COUNTDOWN, FBM_STYLE_ROUNDED, FORM_RADIUS_DEFAULT },   // the default: blue on near-black
    { "light",    0xF4F6F8u, 0x1F2933u, 0x1E88E5u, 0x1565C0u, 0xFFFFFFu, 0x52606Du, FBM_STYLE_ROUNDED, 8 },   // dark text on a pale page, for a bright room
    { "contrast", 0x000000u, 0xFFFFFFu, 0xFFD600u, 0xB39500u, 0x000000u, 0xFFFFFFu, FBM_STYLE_FLAT,    0 },   // white on black, yellow square buttons with black labels: read from across a room
    { "slate",    0x282B30u, 0xFAFAFAu, 0x3A3E45u, 0x24272Bu, 0xFAFAFAu, 0x9E9E9Eu, FBM_STYLE_ROUNDED, 7 },   // grey buttons on a dark grey page (GrumpyScreen's family)
    { "outline",  0x0E1013u, 0xF0F2F5u, 0x3D8BFDu, 0x2563C9u, 0xFFFFFFu, 0x8A94A6u, FBM_STYLE_OUTLINE, 10 },  // dark buttons ringed in blue on near-black (HelixScreen's look)
    { "lime",     0x000000u, 0xFFFFFFu, 0x2DBE4Eu, 0x1F8A38u, 0xFFFFFFu, 0x8C8C8Cu, FBM_STYLE_ROUNDED, 12 }   // green on black, well rounded (the stock Elegoo screen's look)
};

#define FORM_THEME_COUNT  ((int)(sizeof(FORM_arrThemes) / sizeof(FORM_arrThemes[0])))   // themes in the table

/*--------------------------------------------------------------------------*/
/* Drawing primitives.                                                      */
/*--------------------------------------------------------------------------*/

/*--------------------------------------------------------------------------*/
/* FORM_FillRect:                                                           */
/*                                                                          */
/* Fills a rectangle of the canvas with one colour, clipped to the canvas.  */
/*                                                                          */
/* Arguments:                                                               */
/*     pCanvas  : the canvas, iCanvasW * iCanvasH pixels.                   */
/*     iCanvasW : canvas width.                                             */
/*     iCanvasH : canvas height.                                            */
/*     pRect    : the rectangle (may lie partly or wholly off the canvas).  */
/*     uColor   : the colour, 0x00RRGGBB.                                   */
/*                                                                          */
/* Returns:                                                                 */
/*     void : writes the visible part of the rectangle.                     */
/*--------------------------------------------------------------------------*/

static void FORM_FillRect(uint32_t *pCanvas, int iCanvasW, int iCanvasH,
                          const FORM_Rect *pRect, uint32_t uColor)
{
    int       iLeft;                         // first column written
    int       iTop;                          // first row written
    int       iRight;                        // one past the last column
    int       iBottom;                       // one past the last row
    uint32_t *pRow;                          // the row being filled
    int       x;
    int       y;

    /* Clip the rectangle to the canvas. */
    iLeft   = pRect->FRCT_iX;
    iTop    = pRect->FRCT_iY;
    iRight  = pRect->FRCT_iX + pRect->FRCT_iW;
    iBottom = pRect->FRCT_iY + pRect->FRCT_iH;

    if (iLeft < 0)
    {   /* Off the left edge. */
        iLeft = 0;
    }

    if (iTop < 0)
    {   /* Off the top edge. */
        iTop = 0;
    }

    if (iRight > iCanvasW)
    {   /* Off the right edge. */
        iRight = iCanvasW;
    }

    if (iBottom > iCanvasH)
    {   /* Off the bottom edge. */
        iBottom = iCanvasH;
    }

    for (y = iTop; y < iBottom; y++)
    {   /* One row per iteration (none when the rectangle clipped away). */
        pRow = pCanvas + ((size_t)y * (size_t)iCanvasW);

        for (x = iLeft; x < iRight; x++)
        {   /* One pixel per iteration. */
            pRow[x] = uColor;
        }
    }
}

/*--------------------------------------------------------------------------*/
/* Form_Mix:                                                                */
/*                                                                          */
/* A color part of the way from one color to another: iNum / iDen of the    */
/* way from uFrom to uTo, each channel on its own (0 / n is uFrom, n / n is */
/* uTo).  It is how a shade is made lighter or darker (mixing toward white  */
/* or black), how an outline button's fill is tinted, and how a partly      */
/* covered edge pixel is blended with what lies under it.                   */
/*                                                                          */
/* Arguments:                                                               */
/*     uFrom : the starting color, 0x00RRGGBB.                              */
/*     uTo   : the color mixed toward.                                      */
/*     iNum  : how far, as a fraction's numerator (0..iDen).                */
/*     iDen  : the fraction's denominator (1 or more).                      */
/*                                                                          */
/* Returns:                                                                 */
/*     uint32_t : the mixed color, rounded down channel by channel.         */
/*--------------------------------------------------------------------------*/

static uint32_t Form_Mix(uint32_t uFrom, uint32_t uTo, int iNum, int iDen)
{
    uint32_t uNum;                           // the weight of uTo
    uint32_t uKeep;                          // the weight of uFrom
    uint32_t uDen;                           // the whole
    uint32_t uRed;                           // the mixed red channel
    uint32_t uGreen;                         // the mixed green channel
    uint32_t uBlue;                          // the mixed blue channel

    /* The two weights, which add up to the whole. */
    uNum  = (uint32_t)iNum;
    uDen  = (uint32_t)iDen;
    uKeep = uDen - uNum;

    /* Each 8-bit channel weighted and summed on its own; the top byte of  */
    /* the result stays 0, as every canvas pixel's does.                   */
    uRed   = ((((uFrom >> 16) & 0xFFu) * uKeep) + (((uTo >> 16) & 0xFFu) * uNum)) / uDen;
    uGreen = ((((uFrom >> 8) & 0xFFu) * uKeep) + (((uTo >> 8) & 0xFFu) * uNum)) / uDen;
    uBlue  = (((uFrom & 0xFFu) * uKeep) + ((uTo & 0xFFu) * uNum)) / uDen;

    /* The channels packed back into one color. */
    return((uRed << 16) | (uGreen << 8) | uBlue);
}

/*--------------------------------------------------------------------------*/
/* Form_FillRoundRect:                                                      */
/*                                                                          */
/* Fills a rectangle with rounded corners, shaded from one color at its top */
/* row to another at its bottom row (the same color twice for a solid       */
/* fill), clipped to the canvas.  Inside the corners' arcs and along the    */
/* straight edges every pixel is written whole; a pixel the arc crosses is  */
/* blended with what is already there by how much of it the shape covers,   */
/* measured on a 4 x 4 grid of points inside the pixel - so the corners are */
/* smooth over a flat fill, an image or a shape drawn just before (an       */
/* outline button draws its rim this way, then its fill inside it).  A      */
/* radius of 0 is a plain rectangle; one larger than half the rectangle's   */
/* shorter side is cut to that.                                             */
/*                                                                          */
/* Arguments:                                                               */
/*     pCanvas  : the canvas, iCanvasW * iCanvasH pixels.                   */
/*     iCanvasW : canvas width.                                             */
/*     iCanvasH : canvas height.                                            */
/*     pRect    : the rectangle (may lie partly or wholly off the canvas).  */
/*     iRadius  : the corners' radius, pixels (0 or more).                  */
/*     uTop     : the color of the top row, 0x00RRGGBB.                     */
/*     uBottom  : the color of the bottom row; the rows between shade       */
/*                evenly from one to the other.                             */
/*                                                                          */
/* Returns:                                                                 */
/*     void : writes or blends the visible part of the shape.               */
/*--------------------------------------------------------------------------*/

static void Form_FillRoundRect(uint32_t *pCanvas, int iCanvasW, int iCanvasH,
                               const FORM_Rect *pRect, int iRadius, uint32_t uTop, uint32_t uBottom)
{
    uint32_t *pPixel;                        // the canvas pixel being written
    uint32_t  uRow;                          // this row's color
    int       iW;                            // the rectangle's width
    int       iH;                            // its height
    int       iR;                            // the radius used, after the cut
    int       iPx;                           // a pixel's column within the rectangle
    int       iPy;                           // its row within the rectangle
    int       iCx8;                          // the nearest corner circle's centre x, in 1/8 pixel (or -1: not in a corner)
    int       iCy8;                          // its centre y, in 1/8 pixel
    int       iR8Sq;                         // the radius squared, in (1/8 pixel) squared
    int       iDx;                           // a sample point's distance from the centre across, 1/8 pixel
    int       iDy;                           // its distance down
    int       iCover;                        // samples inside the shape, 0..16
    int       x;
    int       y;
    int       i;
    int       j;

    iW = pRect->FRCT_iW;
    iH = pRect->FRCT_iH;

    if ((iW <= 0) || (iH <= 0))
    {   /* An empty rectangle: nothing to draw. */
        return;
    }

    /* The radius cut to what the rectangle can hold: half its shorter     */
    /* side makes its short ends full semicircles; more would overlap.     */
    iR = iRadius;

    if (iR > (iW / 2))
    {   /* Too wide a radius for the width. */
        iR = iW / 2;
    }

    if (iR > (iH / 2))
    {   /* Too wide a radius for the height. */
        iR = iH / 2;
    }

    if (iR < 0)
    {   /* A negative radius is taken as none. */
        iR = 0;
    }

    /* The corner test works in eighths of a pixel, so a sample point at a */
    /* pixel's (2k + 1) / 8 offsets falls on whole numbers and the circle   */
    /* test is integer arithmetic; (r * 8) squared fits an int for any r a  */
    /* panel could hold.                                                    */
    iR8Sq = (iR * 8) * (iR * 8);

    for (y = pRect->FRCT_iY; y < (pRect->FRCT_iY + iH); y++)
    {   /* One row of the rectangle per iteration. */
        if ((y < 0) || (y >= iCanvasH))
        {   /* The row is above or below the canvas: skipped whole. */
            continue;
        }

        /* This row's color: the shade iPy / (iH - 1) of the way from the  */
        /* top color to the bottom one (a one-row shape takes the top's).  */
        iPy = y - pRect->FRCT_iY;

        if (iH > 1)
        {   /* Shaded across the rows. */
            uRow = Form_Mix(uTop, uBottom, iPy, iH - 1);
        }
        else
        {   /* One row: the top color. */
            uRow = uTop;
        }

        for (x = pRect->FRCT_iX; x < (pRect->FRCT_iX + iW); x++)
        {   /* One pixel of the row per iteration. */
            if ((x < 0) || (x >= iCanvasW))
            {   /* Left or right of the canvas: not drawn. */
                continue;
            }

            /* Which corner's square, if any, the pixel lies in, and that  */
            /* corner circle's centre; outside the four squares the shape   */
            /* covers the pixel whole.                                      */
            iPx  = x - pRect->FRCT_iX;
            iCx8 = -1;
            iCy8 = 0;

            if ((iPx < iR) && (iPy < iR))
            {   /* The top left corner. */
                iCx8 = iR * 8;
                iCy8 = iR * 8;
            }
            else if ((iPx >= (iW - iR)) && (iPy < iR))
            {   /* The top right corner. */
                iCx8 = (iW - iR) * 8;
                iCy8 = iR * 8;
            }
            else if ((iPx < iR) && (iPy >= (iH - iR)))
            {   /* The bottom left corner. */
                iCx8 = iR * 8;
                iCy8 = (iH - iR) * 8;
            }
            else if ((iPx >= (iW - iR)) && (iPy >= (iH - iR)))
            {   /* The bottom right corner. */
                iCx8 = (iW - iR) * 8;
                iCy8 = (iH - iR) * 8;
            }
            else
            {   /* An edge or the middle: no corner to test. */
            }

            pPixel = pCanvas + ((size_t)y * (size_t)iCanvasW) + (size_t)x;

            if (iCx8 < 0)
            {   /* Wholly inside the shape: written outright. */
                *pPixel = uRow;
                continue;
            }

            /* In a corner: count the 16 sample points of the pixel inside */
            /* the corner circle.                                          */
            iCover = 0;

            for (j = 0; j < 4; j++)
            {   /* One row of sample points per iteration. */
                iDy = ((iPy * 8) + (2 * j) + 1) - iCy8;

                for (i = 0; i < 4; i++)
                {   /* One sample point per iteration. */
                    iDx = ((iPx * 8) + (2 * i) + 1) - iCx8;

                    if (((iDx * iDx) + (iDy * iDy)) <= iR8Sq)
                    {   /* Inside the circle: the shape covers it. */
                        iCover++;
                    }
                }
            }

            if (iCover == 16)
            {   /* Inside the arc throughout: written outright. */
                *pPixel = uRow;
            }
            else if (iCover > 0)
            {   /* The arc crosses the pixel: blended by the share covered. */
                *pPixel = Form_Mix(*pPixel, uRow, iCover, 16);
            }
            else
            {   /* Outside the arc: what is there shows through. */
            }
        }
    }
}

/*--------------------------------------------------------------------------*/
/* FORM_BlendScaled:                                                        */
/*                                                                          */
/* Draws one rectangle of an RGBA image into a rectangle of the canvas,     */
/* stretching or shrinking it by nearest-neighbour sampling and blending    */
/* each pixel by its alpha (0 leaves the canvas, 255 replaces it, anything  */
/* between mixes the two).  Nearest-neighbour is deliberate: button art is  */
/* drawn for the panel and a 9-slice only stretches the flat middles of an  */
/* image, where it looks the same as smoothing and costs nothing.  The      */
/* destination is clipped to the canvas; the source rectangle is the        */
/* caller's to keep inside the image.                                       */
/*                                                                          */
/* Arguments:                                                               */
/*     pCanvas  : the canvas.                                               */
/*     iCanvasW : canvas width.                                             */
/*     iCanvasH : canvas height.                                            */
/*     pImg     : the image (RGBA).                                         */
/*     iSrcX    : source rectangle's left edge in the image.                */
/*     iSrcY    : its top edge.                                             */
/*     iSrcW    : its width (0 draws nothing).                              */
/*     iSrcH    : its height (0 draws nothing).                             */
/*     iDstX    : destination rectangle's left edge on the canvas.          */
/*     iDstY    : its top edge.                                             */
/*     iDstW    : its width (0 draws nothing).                              */
/*     iDstH    : its height (0 draws nothing).                             */
/*                                                                          */
/* Returns:                                                                 */
/*     void : blends into the canvas.                                       */
/*--------------------------------------------------------------------------*/

static void FORM_BlendScaled(uint32_t *pCanvas, int iCanvasW, int iCanvasH,
                             const PNG_Image *pImg,
                             int iSrcX, int iSrcY, int iSrcW, int iSrcH,
                             int iDstX, int iDstY, int iDstW, int iDstH)
{
    const unsigned char *pSrc;               // the source pixel sampled for this canvas pixel
    uint32_t            *pDst;               // the canvas pixel
    uint32_t             uAlpha;             // the source pixel's alpha, 0..255
    uint32_t             uRed;               // blended channels
    uint32_t             uGreen;
    uint32_t             uBlue;
    int                  iSampleX;           // source column for this canvas column
    int                  iSampleY;           // source row for this canvas row
    int                  x;
    int                  y;
    int                  dx;
    int                  dy;

    if ((iSrcW <= 0) || (iSrcH <= 0) || (iDstW <= 0) || (iDstH <= 0))
    {   /* An empty rectangle on either side: nothing to draw (a 9-slice of a  */
        /* very small image or button has empty pieces, and that is fine).     */
        return;
    }

    for (dy = 0; dy < iDstH; dy++)
    {   /* One destination row per iteration. */
        y = iDstY + dy;

        if ((y < 0) || (y >= iCanvasH))
        {   /* Off the canvas vertically: skip the row. */
            continue;
        }

        /* The source row this destination row samples (rounding down). */
        iSampleY = iSrcY + (int)(((long)dy * (long)iSrcH) / (long)iDstH);

        for (dx = 0; dx < iDstW; dx++)
        {   /* One destination pixel per iteration. */
            x = iDstX + dx;

            if ((x < 0) || (x >= iCanvasW))
            {   /* Off the canvas horizontally: skip the pixel. */
                continue;
            }

            /* The source pixel this canvas pixel samples (rounding down, as  */
            /* for the row), the canvas pixel itself, and the source alpha.   */
            iSampleX = iSrcX + (int)(((long)dx * (long)iSrcW) / (long)iDstW);
            pSrc     = pImg->PNGI_pRgba + ((((size_t)iSampleY * (size_t)pImg->PNGI_iWidth) + (size_t)iSampleX) * 4);
            pDst     = pCanvas + ((size_t)y * (size_t)iCanvasW) + (size_t)x;
            uAlpha   = pSrc[3];

            if (uAlpha == 0)
            {   /* Fully transparent: the canvas shows through unchanged. */
                continue;
            }

            if (uAlpha == 255)
            {   /* Fully opaque: the image replaces the canvas. */
                *pDst = ((uint32_t)pSrc[0] << 16) | ((uint32_t)pSrc[1] << 8) | (uint32_t)pSrc[2];
            }
            else
            {   /* Partly transparent: mix each channel by alpha, rounded. */
                uRed   = (((uint32_t)pSrc[0] * uAlpha) + (((*pDst >> 16) & 0xFFu) * (255u - uAlpha)) + 127u) / 255u;
                uGreen = (((uint32_t)pSrc[1] * uAlpha) + (((*pDst >> 8)  & 0xFFu) * (255u - uAlpha)) + 127u) / 255u;
                uBlue  = (((uint32_t)pSrc[2] * uAlpha) + (( *pDst        & 0xFFu) * (255u - uAlpha)) + 127u) / 255u;
                *pDst  = (uRed << 16) | (uGreen << 8) | uBlue;
            }
        }
    }
}

/*--------------------------------------------------------------------------*/
/* FORM_DrawNineSlice:                                                      */
/*                                                                          */
/* Stretches a button image to a rectangle as a 9-slice: the image is cut   */
/* into a 3x3 grid whose corner cells are one third of its width and        */
/* height; the corners are drawn at their own size, the edges stretched     */
/* along their length, and the middle stretched both ways.  So rounded      */
/* corners and a border stay crisp at any button size.  When the button is  */
/* smaller than two corners the corners shrink to half the button, and an   */
/* image under three pixels on a side has no corners and simply stretches.  */
/*                                                                          */
/* Arguments:                                                               */
/*     pCanvas  : the canvas.                                               */
/*     iCanvasW : canvas width.                                             */
/*     iCanvasH : canvas height.                                            */
/*     pImg     : the button image.                                         */
/*     pRect    : the button rectangle.                                     */
/*                                                                          */
/* Returns:                                                                 */
/*     void : blends the stretched image into the rectangle.                */
/*--------------------------------------------------------------------------*/

static void FORM_DrawNineSlice(uint32_t *pCanvas, int iCanvasW, int iCanvasH,
                               const PNG_Image *pImg, const FORM_Rect *pRect)
{
    int arrSrcX[4];                          // the image's column cuts: left, corner, far corner, right
    int arrSrcY[4];                          // the image's row cuts
    int arrDstX[4];                          // the button's matching column cuts
    int arrDstY[4];                          // the button's matching row cuts
    int iCornerW;                            // corner width in the image
    int iCornerH;                            // corner height in the image
    int iDstCornerW;                         // corner width on the button (shrunk to fit)
    int iDstCornerH;                         // corner height on the button
    int i;
    int j;

    /* The image's corner size: a third of each side. */
    iCornerW = pImg->PNGI_iWidth / 3;
    iCornerH = pImg->PNGI_iHeight / 3;

    /* On the button the corners keep that size, unless the button cannot    */
    /* fit two of them, when each takes half the button instead.             */
    iDstCornerW = iCornerW;
    iDstCornerH = iCornerH;

    if (iDstCornerW > (pRect->FRCT_iW / 2))
    {   /* Button narrower than two corners. */
        iDstCornerW = pRect->FRCT_iW / 2;
    }

    if (iDstCornerH > (pRect->FRCT_iH / 2))
    {   /* Button shorter than two corners. */
        iDstCornerH = pRect->FRCT_iH / 2;
    }

    /* The cut lines, on the image and on the button. */
    arrSrcX[0] = 0;
    arrSrcX[1] = iCornerW;
    arrSrcX[2] = pImg->PNGI_iWidth - iCornerW;
    arrSrcX[3] = pImg->PNGI_iWidth;

    arrSrcY[0] = 0;
    arrSrcY[1] = iCornerH;
    arrSrcY[2] = pImg->PNGI_iHeight - iCornerH;
    arrSrcY[3] = pImg->PNGI_iHeight;

    arrDstX[0] = pRect->FRCT_iX;
    arrDstX[1] = pRect->FRCT_iX + iDstCornerW;
    arrDstX[2] = pRect->FRCT_iX + pRect->FRCT_iW - iDstCornerW;
    arrDstX[3] = pRect->FRCT_iX + pRect->FRCT_iW;

    arrDstY[0] = pRect->FRCT_iY;
    arrDstY[1] = pRect->FRCT_iY + iDstCornerH;
    arrDstY[2] = pRect->FRCT_iY + pRect->FRCT_iH - iDstCornerH;
    arrDstY[3] = pRect->FRCT_iY + pRect->FRCT_iH;

    for (j = 0; j < 3; j++)
    {   /* One row of the grid per iteration: top, middle, bottom. */
        for (i = 0; i < 3; i++)
        {   /* One cell of that row per iteration: left, middle, right. */
            FORM_BlendScaled(pCanvas, iCanvasW, iCanvasH, pImg,
                             arrSrcX[i], arrSrcY[j],
                             arrSrcX[i + 1] - arrSrcX[i], arrSrcY[j + 1] - arrSrcY[j],
                             arrDstX[i], arrDstY[j],
                             arrDstX[i + 1] - arrDstX[i], arrDstY[j + 1] - arrDstY[j]);
        }
    }
}

/*--------------------------------------------------------------------------*/
/* FORM_Darken:                                                             */
/*                                                                          */
/* Darkens a rectangle of the canvas to FORM_DARKEN_NUM / FORM_DARKEN_DEN   */
/* of its brightness - the pressed look for a button that has no pressed    */
/* art of its own.  Clipped to the canvas.                                  */
/*                                                                          */
/* Arguments:                                                               */
/*     pCanvas  : the canvas.                                               */
/*     iCanvasW : canvas width.                                             */
/*     iCanvasH : canvas height.                                            */
/*     pRect    : the rectangle.                                            */
/*                                                                          */
/* Returns:                                                                 */
/*     void : rewrites the rectangle's pixels.                              */
/*--------------------------------------------------------------------------*/

static void FORM_Darken(uint32_t *pCanvas, int iCanvasW, int iCanvasH, const FORM_Rect *pRect)
{
    uint32_t *pPixel;                        // the pixel being darkened
    uint32_t  uRed;                          // its channels, scaled
    uint32_t  uGreen;
    uint32_t  uBlue;
    int       x;
    int       y;

    for (y = pRect->FRCT_iY; y < (pRect->FRCT_iY + pRect->FRCT_iH); y++)
    {   /* One row per iteration. */
        if ((y < 0) || (y >= iCanvasH))
        {   /* Off the canvas. */
            continue;
        }

        for (x = pRect->FRCT_iX; x < (pRect->FRCT_iX + pRect->FRCT_iW); x++)
        {   /* One pixel per iteration. */
            if ((x < 0) || (x >= iCanvasW))
            {   /* Off the canvas. */
                continue;
            }

            /* Each channel scaled to NUM / DEN, rounding down, then packed back. */
            pPixel = pCanvas + ((size_t)y * (size_t)iCanvasW) + (size_t)x;
            uRed   = (((*pPixel >> 16) & 0xFFu) * FORM_DARKEN_NUM) / FORM_DARKEN_DEN;
            uGreen = (((*pPixel >> 8)  & 0xFFu) * FORM_DARKEN_NUM) / FORM_DARKEN_DEN;
            uBlue  = (( *pPixel        & 0xFFu) * FORM_DARKEN_NUM) / FORM_DARKEN_DEN;
            *pPixel = (uRed << 16) | (uGreen << 8) | uBlue;
        }
    }
}

/*--------------------------------------------------------------------------*/
/* FORM_CopyRegion:                                                         */
/*                                                                          */
/* Copies one rectangle from one frame buffer to the same place in another  */
/* of the same size - how a pressed button is redrawn from the plate that   */
/* lies under it.  Clipped to the frame.                                    */
/*                                                                          */
/* Arguments:                                                               */
/*     pDst   : the frame written.                                          */
/*     pSrc   : the frame read.                                             */
/*     iWidth : both frames' width.                                         */
/*     iHeight: both frames' height.                                        */
/*     pRect  : the rectangle.                                              */
/*                                                                          */
/* Returns:                                                                 */
/*     void : pDst holds pSrc's pixels inside the rectangle.                */
/*--------------------------------------------------------------------------*/

static void FORM_CopyRegion(uint32_t *pDst, const uint32_t *pSrc, int iWidth, int iHeight,
                            const FORM_Rect *pRect)
{
    int    iLeft;                            // first column copied
    int    iRight;                           // one past the last
    size_t uOffset;                          // the row's first copied pixel, as an index
    int    y;

    /* The rectangle's columns, clipped to the frame (rows are clipped one */
    /* by one in the loop below).                                          */
    iLeft  = pRect->FRCT_iX;
    iRight = pRect->FRCT_iX + pRect->FRCT_iW;

    if (iLeft < 0)
    {   /* Off the left edge. */
        iLeft = 0;
    }

    if (iRight > iWidth)
    {   /* Off the right edge. */
        iRight = iWidth;
    }

    if (iRight <= iLeft)
    {   /* Nothing of it is on the frame horizontally. */
        return;
    }

    for (y = pRect->FRCT_iY; y < (pRect->FRCT_iY + pRect->FRCT_iH); y++)
    {   /* One row per iteration. */
        if ((y < 0) || (y >= iHeight))
        {   /* Off the frame vertically. */
            continue;
        }

        /* The row's visible span, in one copy (both frames share a layout). */
        uOffset = ((size_t)y * (size_t)iWidth) + (size_t)iLeft;
        memcpy(pDst + uOffset, pSrc + uOffset, (size_t)(iRight - iLeft) * sizeof(uint32_t));
    }
}

/*--------------------------------------------------------------------------*/
/* Text layout.                                                             */
/*--------------------------------------------------------------------------*/

/*--------------------------------------------------------------------------*/
/* FORM_WrapText:                                                           */
/*                                                                          */
/* Splits a message into lines no wider than iMaxWidth pixels in one font   */
/* face, breaking at spaces where it can: a line that would overflow breaks */
/* at its last space, and a single word wider than a line is broken where   */
/* the line is full (the only way it can be shown at all).  A '\n' in the   */
/* message always ends a line, so a caller can lay out its own lines.       */
/* Spaces at the end of a line, and at the start of a line a wrap began,    */
/* are dropped - they would only push the centred text off centre.          */
/*                                                                          */
/* Every line is counted, but only the first iMaxLines are stored, so the   */
/* count still tells the caller how tall the whole message would be.        */
/*                                                                          */
/* Arguments:                                                               */
/*     sText     : the message, NUL-terminated.                             */
/*     iFace     : the font face the lines will be drawn in (font.h).       */
/*     iMaxWidth : the widest a line may be, in pixels.                     */
/*     pArrStart : receives each stored line's offset in sText.             */
/*     pArrLen   : receives each stored line's length.                      */
/*     iMaxLines : capacity of the two arrays.                              */
/*                                                                          */
/* Returns:                                                                 */
/*     int : the number of lines the message needs (0 for an empty one).    */
/*--------------------------------------------------------------------------*/

static int FORM_WrapText(const char *sText, int iFace, int iMaxWidth, int *pArrStart,
                         int *pArrLen, int iMaxLines)
{
    int iLen;                                // message length
    int iPos;                                // where the next line starts
    int iLines;                              // lines produced so far
    int iLineStart;                          // this line's first character
    int iLineEnd;                            // one past this line's last character
    int iLastSpace;                          // the last space seen in this line, or -1
    int bWrapped;                            // TRUE when this line ended by wrapping, not by '\n' or the end
    int i;

    iLen   = (int)strlen(sText);
    iPos   = 0;
    iLines = 0;

    while (iPos < iLen)
    {   /* One output line per iteration. */

        /* A fresh line starts where the last one stopped, with no break  */
        /* point seen yet.                                                */
        iLineStart = iPos;
        iLastSpace = -1;
        bWrapped   = FALSE;
        i          = iPos;

        /* Take characters until the message ends, a '\n' comes, or the next */
        /* character would make the line wider than iMaxWidth, remembering   */
        /* the last space as a place to break.  The line is re-measured from */
        /* its start for each character rather than kept as a running sum:   */
        /* FONT_TextWidth rounds a run once, as the pen draws it, so the     */
        /* width tested is exactly the width drawn; a prompt's lines are a   */
        /* few dozen characters, so the repeated measure costs nothing that  */
        /* shows.  The FIRST character of a line is always taken, whatever   */
        /* its width: a line that took none would never advance, and a       */
        /* panel too narrow for one character would loop for ever.           */
        while ((i < iLen) && (sText[i] != '\n') &&
               ((i == iLineStart) || (FONT_TextWidth(iFace, sText + iLineStart, (i - iLineStart) + 1) <= iMaxWidth)))
        {   /* One character of the line per iteration. */
            if (sText[i] == ' ')
            {   /* A candidate break. */
                iLastSpace = i;
            }

            i++;
        }

        if (i >= iLen)
        {   /* The message ended inside this line. */
            iLineEnd = i;
            iPos     = i;
        }
        else if (sText[i] == '\n')
        {   /* An explicit break: the line ends here and the '\n' is consumed. */
            iLineEnd = i;
            iPos     = i + 1;
        }
        else if (sText[i] == ' ')
        {   /* Full exactly at a space: break there. */
            iLineEnd = i;
            iPos     = i + 1;
            bWrapped = TRUE;
        }
        else if (iLastSpace > iLineStart)
        {   /* Full mid-word: break at the last space, carry the word over. */
            iLineEnd = iLastSpace;
            iPos     = iLastSpace + 1;
            bWrapped = TRUE;
        }
        else
        {   /* One word fills the line: break it where the line ends. */
            iLineEnd = i;
            iPos     = i;
            bWrapped = TRUE;
        }

        while ((iLineEnd > iLineStart) && (sText[iLineEnd - 1] == ' '))
        {   /* Drop one trailing space per iteration. */
            iLineEnd--;
        }

        if (iLines < iMaxLines)
        {   /* Room to store it. */
            pArrStart[iLines] = iLineStart;
            pArrLen[iLines]   = iLineEnd - iLineStart;
        }

        iLines++;

        if (bWrapped != FALSE)
        {   /* A wrapped line's successor does not start with the spaces   */
            /* that separated the two.                                      */
            while ((iPos < iLen) && (sText[iPos] == ' '))
            {   /* Skip one leading space per iteration. */
                iPos++;
            }
        }
    }

    /* How many lines the whole message takes. */
    return(iLines);
}

/*--------------------------------------------------------------------------*/
/* FORM_DrawMessage:                                                        */
/*                                                                          */
/* Draws the message into the area above the buttons: it tries each font    */
/* face from the largest down, wraps the text to the area's width in that   */
/* face, and takes the first face whose lines fit the area's height.  The   */
/* lines are then centred, each horizontally and the block vertically.  If  */
/* even the smallest face is too tall, the lines that fit are drawn and the */
/* rest are dropped with a warning - a clipped prompt still shows its       */
/* buttons, where refusing to show it would not.                            */
/*                                                                          */
/* Arguments:                                                               */
/*     pForm   : the form (its size, config and button row).                */
/*     pCanvas : the frame to draw into (the plate).                        */
/*                                                                          */
/* Returns:                                                                 */
/*     void : draws the message; logs a warning when it had to be cut.      */
/*--------------------------------------------------------------------------*/

static void FORM_DrawMessage(const FORM_Form *pForm, uint32_t *pCanvas)
{
    int         arrStart[FORM_MAX_LINES];    // each line's offset in the message
    int         arrLen[FORM_MAX_LINES];      // each line's length
    const char *sMessage;                    // the message text
    int         iAreaX;                      // message area: left edge
    int         iAreaY;                      // top edge
    int         iAreaW;                      // width
    int         iAreaH;                      // height
    int         iFace;                       // the font face tried / chosen
    int         iLineH;                      // that face's line height
    int         iLines;                      // lines the message needs in that face
    int         iShown;                      // lines that will be drawn
    int         iBlockH;                     // height of the drawn block
    int         iTop;                        // the block's top edge
    int         bFits;                       // TRUE once a face fits
    int         i;

    sMessage = pForm->FRM_pConfig->FBMC_sMessage;

    if ((sMessage == NULL) || (sMessage[0] == '\0'))
    {   /* No message: a pre-drawn form, or buttons only. */
        return;
    }

    /* The area above the button row, inside the margins.  With --countdown */
    /* its top moves down to the bottom of the countdown's line, so the     */
    /* message never runs under the digits FORM_Render draws there each     */
    /* second; without it the top is the plain margin.                      */
    iAreaX = FORM_SIDE_MARGIN;
    iAreaY = FORM_SIDE_MARGIN;

    if (pForm->FRM_pConfig->FBMC_bCountdown != FALSE)
    {   /* A countdown above: start below its line. */
        iAreaY = FORM_COUNTDOWN_TOP + FONT_LineHeight(FORM_COUNTDOWN_FACE);
    }

    iAreaW = pForm->FRM_iWidth - (2 * FORM_SIDE_MARGIN);
    iAreaH = pForm->FRM_arrButtons[0].FRCT_iY - FORM_SIDE_MARGIN - iAreaY;

    if ((iAreaW < 1) || (iAreaH < FONT_LineHeight(0)))
    {   /* Not room for one line even in the smallest face: nothing is drawn, */
        /* and the buttons below still are.                                  */
        LOG_Warn("the panel has no room above the buttons for the message");
        return;
    }

    /* The largest face in which the whole message fits.  The faces are     */
    /* tried largest first, so the first that fits is the one used: a short */
    /* message is drawn as large as the area allows, a long one smaller.    */
    bFits  = FALSE;
    iFace  = FONT_FACES - 1;
    iLines = 0;

    while ((iFace >= 0) && (bFits == FALSE))
    {   /* One face per iteration, largest first. */

        /* The message wrapped to the area's width in this face, and the    */
        /* height of the block its lines make: each line takes the face's   */
        /* full line height, which already holds the room for accents above */
        /* and descenders below, so stacked lines never touch.              */
        iLines  = FORM_WrapText(sMessage, iFace, iAreaW, arrStart, arrLen, FORM_MAX_LINES);
        iBlockH = iLines * FONT_LineHeight(iFace);

        if (iBlockH <= iAreaH)
        {   /* It fits: keep this face and its wrapping. */
            bFits = TRUE;
        }
        else
        {   /* Too tall: try the next face down. */
            iFace--;
        }
    }

    if (bFits == FALSE)
    {   /* Too tall even in the smallest face: draw the lines that fit, and */
        /* say how many of the message's lines were dropped.                */
        iFace  = 0;
        iLines = FORM_WrapText(sMessage, iFace, iAreaW, arrStart, arrLen, FORM_MAX_LINES);
        iShown = iAreaH / FONT_LineHeight(iFace);
        LOG_Warn("the message is too long for the panel: %d of its %d lines are shown", iShown, iLines);
    }
    else
    {   /* Every line fits. */
        iShown = iLines;
    }

    if (iShown > FORM_MAX_LINES)
    {   /* Never draw more lines than were stored. */
        iShown = FORM_MAX_LINES;
    }

    /* Centre the drawn block vertically in the area. */
    iLineH  = FONT_LineHeight(iFace);
    iBlockH = iShown * iLineH;
    iTop    = iAreaY + ((iAreaH - iBlockH) / 2);

    for (i = 0; i < iShown; i++)
    {   /* One line per iteration, each centred horizontally on its own width. */
        FONT_DrawText(pCanvas, pForm->FRM_iWidth, pForm->FRM_iHeight,
                      iAreaX + ((iAreaW - FONT_TextWidth(iFace, sMessage + arrStart[i], arrLen[i])) / 2),
                      iTop + (i * iLineH),
                      sMessage + arrStart[i], arrLen[i], iFace, pForm->FRM_pConfig->FBMC_uColorText);
    }
}

/*--------------------------------------------------------------------------*/
/* Buttons.                                                                 */
/*--------------------------------------------------------------------------*/

/*--------------------------------------------------------------------------*/
/* FORM_ButtonText:                                                         */
/*                                                                          */
/* The text a button shows: its label, or - for a button past the labels    */
/* given, in a prompt that draws its buttons - its number, the same number  */
/* the prompt prints when that button is chosen.                            */
/*                                                                          */
/* Arguments:                                                               */
/*     pForm      : the form.                                               */
/*     iButton    : 0-based button.                                         */
/*     sNumberBuf : a caller buffer of at least 2 bytes for the number.     */
/*                                                                          */
/* Returns:                                                                 */
/*     const char * : the text, NUL-terminated (the label, or sNumberBuf).  */
/*--------------------------------------------------------------------------*/

static const char *FORM_ButtonText(const FORM_Form *pForm, int iButton, char *sNumberBuf)
{
    if (iButton < pForm->FRM_pConfig->FBMC_iLabelCount)
    {   /* A labelled button. */
        return(pForm->FRM_pConfig->FBMC_arrLabels[iButton]);
    }

    /* Unlabelled: its 1-based number.  There are at most FBM_MAX_BUTTONS (3) */
    /* buttons, so the number is always one digit and is built directly.     */
    sNumberBuf[0] = (char)('1' + iButton);
    sNumberBuf[1] = '\0';
    return(sNumberBuf);
}

/*--------------------------------------------------------------------------*/
/* FORM_ChooseLabelFace:                                                    */
/*                                                                          */
/* Picks the ONE font face every button's text is drawn in: the largest     */
/* where each text fits its button with FORM_LABEL_PADDING on every side.   */
/* One face for all, rather than the largest per button, so a row of        */
/* buttons reads as a set ("Yes" is not drawn twice the size of             */
/* "Uninstall").  If a text does not fit even in the smallest face it will  */
/* be cut to what fits, and that is warned here, once.                      */
/*                                                                          */
/* Arguments:                                                               */
/*     pForm : the form, its buttons laid out.                              */
/*                                                                          */
/* Returns:                                                                 */
/*     int : the face, 0..FONT_FACES - 1.                                   */
/*--------------------------------------------------------------------------*/

static int FORM_ChooseLabelFace(const FORM_Form *pForm)
{
    char        arrNumber[4];                // a button number's text
    const char *sText;                       // one button's text
    int         iAvailW;                     // room for text across the button
    int         iAvailH;                     // room for text down the button
    int         iFace;                       // the face being tried
    int         bAllFit;                     // TRUE while every text fits in iFace
    int         i;

    for (iFace = FONT_FACES - 1; iFace >= 0; iFace--)
    {   /* One face per iteration, largest first. */
        bAllFit = TRUE;

        for (i = 0; i < pForm->FRM_iButtons; i++)
        {   /* One button per iteration: does its text fit in this face. */
            sText   = FORM_ButtonText(pForm, i, arrNumber);
            iAvailW = pForm->FRM_arrButtons[i].FRCT_iW - (2 * FORM_LABEL_PADDING);
            iAvailH = pForm->FRM_arrButtons[i].FRCT_iH - (2 * FORM_LABEL_PADDING);

            /* Across, the text's whole width; down, only its capital height: */
            /* that is what FORM_DrawButton centres, and a descender or an    */
            /* accent may reach into the padding, as on any printed button.   */
            if ((FONT_TextWidth(iFace, sText, (int)strlen(sText)) > iAvailW) ||
                (FONT_CapHeight(iFace) > iAvailH))
            {   /* This one does not: the face is too large for the row. */
                bAllFit = FALSE;
            }
        }

        if (bAllFit != FALSE)
        {   /* Every text fits: this is the face. */
            return(iFace);
        }
    }

    /* Nothing fits in the smallest face: say which texts will be cut. */
    for (i = 0; i < pForm->FRM_iButtons; i++)
    {   /* One button per iteration. */
        sText   = FORM_ButtonText(pForm, i, arrNumber);
        iAvailW = pForm->FRM_arrButtons[i].FRCT_iW - (2 * FORM_LABEL_PADDING);

        if (FONT_TextWidth(0, sText, (int)strlen(sText)) > iAvailW)
        {   /* This label is wider than its button in the smallest face. */
            LOG_Warn("button %d's label \"%s\" is too long for the button and is cut", i + 1, sText);
        }
    }

    /* The smallest face; FORM_DrawButton cuts what still does not fit. */
    return(0);
}

/*--------------------------------------------------------------------------*/
/* Form_DrawOwnButton:                                                      */
/*                                                                          */
/* Draws the shape of a button fbMorden draws itself - no --button-frame    */
/* art, no background - in the config's button style, normal or held down. */
/* Its color is the button's own (--button-color) where it has one, its     */
/* pressed look then that color darkened; otherwise the theme's button and  */
/* pressed colors.  The label is FORM_DrawButton's, drawn over this after.  */
/*                                                                          */
/* Arguments:                                                               */
/*     pForm    : the form.                                                 */
/*     pCanvas  : the frame to draw into (the plate already under the       */
/*                button, so rounded corners blend into it).                */
/*     iButton  : 0-based button.                                           */
/*     bPressed : TRUE to draw it held down.                                */
/*                                                                          */
/* Returns:                                                                 */
/*     void : draws into the button's rectangle.                            */
/*--------------------------------------------------------------------------*/

static void Form_DrawOwnButton(const FORM_Form *pForm, uint32_t *pCanvas, int iButton, int bPressed)
{
    const FBM_Config *pConfig;               // the colors and the style
    const FORM_Rect  *pRect;                 // the button's rectangle
    FORM_Rect         rectInner;             // the rectangle inside a rim
    uint32_t          uColor;                // the button's color as it is drawn now (pressed or not)
    uint32_t          uRim;                  // a rim's color
    uint32_t          uTop;                  // a shade's top color
    uint32_t          uBottom;               // a shade's bottom color
    int               iRadius;               // the corner radius

    pConfig = pForm->FRM_pConfig;
    pRect   = &pForm->FRM_arrButtons[iButton];
    iRadius = pConfig->FBMC_iButtonRadius;

    /* The color, normal or pressed.  A button given its own color is held */
    /* down in that color darkened, the same way a theme's pressed color   */
    /* is derived when --color-button comes without one.                   */
    if (pConfig->FBMC_arrHasButtonColor[iButton] != FALSE)
    {   /* Its own color. */
        uColor = pConfig->FBMC_arrButtonColor[iButton];

        if (bPressed != FALSE)
        {   /* Held down: its color darkened. */
            uColor = FORM_DarkenColor(uColor);
        }
    }
    else if (bPressed != FALSE)
    {   /* The theme's, held down. */
        uColor = pConfig->FBMC_uColorPressed;
    }
    else
    {   /* The theme's. */
        uColor = pConfig->FBMC_uColorButton;
    }

    /* The rectangle inside a rim, for the styles that have one: one pixel */
    /* in for the shaded style, FORM_OUTLINE_WIDTH for the outline style.  */
    rectInner = *pRect;

    switch (pConfig->FBMC_enmButtonStyle)
    {   /* One case per style. */
        case FBM_STYLE_FLAT:
        {   /* A plain rectangle, square corners. */
            FORM_FillRect(pCanvas, pForm->FRM_iWidth, pForm->FRM_iHeight, pRect, uColor);
            break;
        }

        case FBM_STYLE_SHADED:
        {   /* A rim a little darker than the button, then the face inside  */
            /* it shaded from lighter at the top to darker at the bottom -  */
            /* light from above, so it reads as standing proud.  Held down  */
            /* the shade turns over (darker at the top), so it reads as     */
            /* pushed in.  The inner corner's radius is one less, so the    */
            /* rim keeps an even width round the curve.                     */
            uRim    = Form_Mix(uColor, 0x000000u, 2, 5);
            uTop    = Form_Mix(uColor, 0xFFFFFFu, 1, 4);
            uBottom = Form_Mix(uColor, 0x000000u, 1, 5);

            Form_FillRoundRect(pCanvas, pForm->FRM_iWidth, pForm->FRM_iHeight, pRect, iRadius, uRim, uRim);

            rectInner.FRCT_iX += 1;
            rectInner.FRCT_iY += 1;
            rectInner.FRCT_iW -= 2;
            rectInner.FRCT_iH -= 2;

            if (bPressed != FALSE)
            {   /* Pushed in: dark above, light below. */
                Form_FillRoundRect(pCanvas, pForm->FRM_iWidth, pForm->FRM_iHeight, &rectInner, iRadius - 1,
                                   uBottom, uTop);
            }
            else
            {   /* Standing proud: light above, dark below. */
                Form_FillRoundRect(pCanvas, pForm->FRM_iWidth, pForm->FRM_iHeight, &rectInner, iRadius - 1,
                                   uTop, uBottom);
            }

            break;
        }

        case FBM_STYLE_OUTLINE:
        {   /* A rim in the button's color, and inside it a fill of the page */
            /* tinted a little toward that color, so the button is a dark    */
            /* shape ringed in color.  Held down, the whole button fills     */
            /* with its color, which is the plainest pressed look this style */
            /* can give.                                                     */
            Form_FillRoundRect(pCanvas, pForm->FRM_iWidth, pForm->FRM_iHeight, pRect, iRadius, uColor, uColor);

            if (bPressed == FALSE)
            {   /* Normal: the tinted fill inside the rim. */
                rectInner.FRCT_iX += FORM_OUTLINE_WIDTH;
                rectInner.FRCT_iY += FORM_OUTLINE_WIDTH;
                rectInner.FRCT_iW -= 2 * FORM_OUTLINE_WIDTH;
                rectInner.FRCT_iH -= 2 * FORM_OUTLINE_WIDTH;
                uTop = Form_Mix(pConfig->FBMC_uColorBackground, uColor, 2, 13);
                Form_FillRoundRect(pCanvas, pForm->FRM_iWidth, pForm->FRM_iHeight, &rectInner,
                                   iRadius - FORM_OUTLINE_WIDTH, uTop, uTop);
            }

            break;
        }

        case FBM_STYLE_ROUNDED:
        default:
        {   /* Rounded (and anything else, which the parser never lets in):  */
            /* the plain shape with smooth corners.                          */
            Form_FillRoundRect(pCanvas, pForm->FRM_iWidth, pForm->FRM_iHeight, pRect, iRadius, uColor, uColor);
            break;
        }
    }
}

/*--------------------------------------------------------------------------*/
/* FORM_DrawButton:                                                         */
/*                                                                          */
/* Draws one button, normal or pressed, into a frame whose button area      */
/* already holds what lies beneath it (the plate).  See form.h for which    */
/* art and which pressed look apply when; Form_DrawOwnButton shapes the     */
/* buttons fbMorden draws itself.  A pre-drawn form's button is never drawn */
/* over; pressing it only darkens it.                                       */
/*                                                                          */
/* Arguments:                                                               */
/*     pForm    : the form.                                                 */
/*     pCanvas  : the frame to draw into.                                   */
/*     iButton  : 0-based button.                                           */
/*     bPressed : TRUE to draw it held down.                                */
/*                                                                          */
/* Returns:                                                                 */
/*     void : draws into the button's rectangle.                            */
/*--------------------------------------------------------------------------*/

static void FORM_DrawButton(const FORM_Form *pForm, uint32_t *pCanvas, int iButton, int bPressed)
{
    const FORM_Rect *pRect;                  // the button's rectangle
    char             arrNumber[4];           // a button number's text
    const char      *sText;                  // the text to draw
    int              iChars;                 // how many of its characters are drawn
    int              iFace;                  // the label face
    int              iAvailW;                // room for text across the button
    int              iCapH;                  // the label face's capital height
    int              bLookDone;              // TRUE when the art itself shows the press (no darkening needed)
    int              bHaveFrame;             // TRUE when --button-frame art is loaded
    int              bHavePressed;           // TRUE when --button-frame-pressed art is loaded

    /* The button, and which art was loaded for buttons. */
    pRect        = &pForm->FRM_arrButtons[iButton];
    bHaveFrame   = (pForm->FRM_imgFrame.PNGI_pRgba != NULL);
    bHavePressed = (pForm->FRM_imgFramePressed.PNGI_pRgba != NULL);
    bLookDone    = FALSE;

    if (pForm->FRM_bDrawButtons == FALSE)
    {   /* A pre-drawn form: the image has the button; a press darkens it. */
        if (bPressed != FALSE)
        {   /* Held down: the only feedback this form can give. */
            FORM_Darken(pCanvas, pForm->FRM_iWidth, pForm->FRM_iHeight, pRect);
        }

        return;
    }

    /* The art. */
    if ((bPressed != FALSE) && (bHavePressed != FALSE))
    {   /* Pressed, with pressed art: that art IS the pressed look. */
        FORM_DrawNineSlice(pCanvas, pForm->FRM_iWidth, pForm->FRM_iHeight,
                           &pForm->FRM_imgFramePressed, pRect);
        bLookDone = TRUE;
    }
    else if (bHaveFrame != FALSE)
    {   /* The normal button art (darkened below if pressed). */
        FORM_DrawNineSlice(pCanvas, pForm->FRM_iWidth, pForm->FRM_iHeight,
                           &pForm->FRM_imgFrame, pRect);
    }
    else if ((pForm->FRM_imgBackground.PNGI_pRgba == NULL) || (pForm->FRM_pConfig->FBMC_bDrawButtons != FALSE))
    {   /* No frame art, and either no background or --draw-buttons over a */
        /* background that has no buttons of its own: a button fbMorden    */
        /* draws itself, in the theme's style and color, which carries its */
        /* own pressed look; its rounded corners blend into the image.     */
        Form_DrawOwnButton(pForm, pCanvas, iButton, bPressed);
        bLookDone = TRUE;
    }
    else
    {   /* Labels over a background and no frame art: the background has the */
        /* button, so only the text is drawn.                                 */
    }

    /* The text, in the one face chosen for the row, and the room for it. */
    sText   = FORM_ButtonText(pForm, iButton, arrNumber);
    iFace   = pForm->FRM_iLabelFace;
    iChars  = (int)strlen(sText);
    iAvailW = pRect->FRCT_iW - (2 * FORM_LABEL_PADDING);

    while ((iChars > 0) && (FONT_TextWidth(iFace, sText, iChars) > iAvailW))
    {   /* Wider than the button even in the smallest face (the only case    */
        /* FORM_ChooseLabelFace leaves): one character fewer per iteration,  */
        /* until what is left fits.  Measured, not counted, because each     */
        /* character has its own width.                                      */
        iChars--;
    }

    if (iChars > 0)
    {   /* Something fits: centred across the button on its own width, and  */
        /* down it on the capital-letter body, so the capitals' top and the */
        /* baseline sit an equal distance from the button's edges whatever  */
        /* letters the label holds.  FONT_DrawText takes the line's TOP, so  */
        /* the baseline wanted (the body's top plus the capital height) is   */
        /* turned back into a line top by taking off the face's baseline     */
        /* depth.                                                            */
        iCapH = FONT_CapHeight(iFace);
        FONT_DrawText(pCanvas, pForm->FRM_iWidth, pForm->FRM_iHeight,
                      pRect->FRCT_iX + ((pRect->FRCT_iW - FONT_TextWidth(iFace, sText, iChars)) / 2),
                      pRect->FRCT_iY + ((pRect->FRCT_iH - iCapH) / 2) + iCapH - FONT_Baseline(iFace),
                      sText, iChars, iFace, pForm->FRM_pConfig->FBMC_uColorLabel);
    }

    if ((bPressed != FALSE) && (bLookDone == FALSE))
    {   /* Pressed, and the art had no pressed form of its own: darken it. */
        FORM_Darken(pCanvas, pForm->FRM_iWidth, pForm->FRM_iHeight, pRect);
    }
}

/*--------------------------------------------------------------------------*/
/* Public entry points.                                                     */
/*--------------------------------------------------------------------------*/

/*--------------------------------------------------------------------------*/
/* FORM_LayoutButtons:                                                      */
/*                                                                          */
/* The fixed button rectangles, by form.h's formula: every button but the   */
/* last gets usable / N pixels, the last gets what the division left over,  */
/* so the row always ends exactly at the right margin.  A count outside     */
/* 1..FBM_MAX_BUTTONS, or a panel with no room for a one-pixel button or   */
/* for the row's height, is refused.                                        */
/*                                                                          */
/* Arguments:                                                               */
/*     iWidth   : panel width.                                              */
/*     iHeight  : panel height.                                             */
/*     iButtons : button count.                                             */
/*     pArrOut  : receives the rectangles.                                  */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE when the panel is too small.               */
/*--------------------------------------------------------------------------*/

int FORM_LayoutButtons(int iWidth, int iHeight, int iButtons, FORM_Rect *pArrOut)
{
    int iRowY;                               // top edge of the button row
    int iUsable;                             // row width left for buttons after margins and gaps
    int iButtonW;                            // width of each button but the last
    int i;

    if ((iButtons < 1) || (iButtons > FBM_MAX_BUTTONS))
    {   /* Outside what the row is designed for. */
        return(FAILURE);
    }

    /* The row's top edge, the width left for buttons after the margins and */
    /* the gaps, and each button's equal share of it.                       */
    iRowY    = iHeight - FORM_BOTTOM_MARGIN - FORM_ROW_HEIGHT;
    iUsable  = iWidth - (2 * FORM_SIDE_MARGIN) - ((iButtons - 1) * FORM_BUTTON_GAP);
    iButtonW = iUsable / iButtons;

    if ((iButtonW < 1) || (iRowY < 0))
    {   /* The panel cannot hold the row. */
        return(FAILURE);
    }

    for (i = 0; i < iButtons; i++)
    {   /* One button per iteration, left to right. */
        pArrOut[i].FRCT_iX = FORM_SIDE_MARGIN + (i * (iButtonW + FORM_BUTTON_GAP));
        pArrOut[i].FRCT_iY = iRowY;
        pArrOut[i].FRCT_iW = iButtonW;
        pArrOut[i].FRCT_iH = FORM_ROW_HEIGHT;
    }

    /* The last button also takes the division's remainder, so the row ends */
    /* exactly at the right margin.                                          */
    pArrOut[iButtons - 1].FRCT_iW = iUsable - ((iButtons - 1) * iButtonW);

    /* The row is laid out. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* FORM_GetPixelFormat:                                                     */
/*                                                                          */
/* The form buffers' pixel format, for the framebuffer blit: 32-bit         */
/* 0x00RRGGBB values in the machine's own byte order, which is found by     */
/* looking at how a stored 1 lands in memory rather than assumed.           */
/*                                                                          */
/* Arguments:                                                               */
/*     pOut : receives the format.                                          */
/*                                                                          */
/* Returns:                                                                 */
/*     void : fills *pOut.                                                  */
/*--------------------------------------------------------------------------*/

void FORM_GetPixelFormat(PIX_Format *pOut)
{
    uint32_t       uProbe;                   // a known value, to see which byte the machine stores first
    unsigned char *pFirstByte;               // the first byte of uProbe in memory

    /* Four bytes a pixel, 8 bits a channel, red highest and blue lowest. */
    pOut->pix_iBytesPerPixel = 4;
    pOut->pix_iDepth         = 24;
    pOut->pix_uRedMax        = 255;
    pOut->pix_uGreenMax      = 255;
    pOut->pix_uBlueMax       = 255;
    pOut->pix_iRedShift      = 16;
    pOut->pix_iGreenShift    = 8;
    pOut->pix_iBlueShift     = 0;

    /* The buffers hold native uint32 values, so their byte order is the     */
    /* machine's: store 1 and see whether it lands in the first byte.        */
    uProbe     = 1;
    pFirstByte = (unsigned char *)&uProbe;

    if (pFirstByte[0] == 1)
    {   /* Least significant byte first. */
        pOut->pix_bBigEndian = FALSE;
    }
    else
    {   /* Most significant byte first. */
        pOut->pix_bBigEndian = TRUE;
    }
}

/*--------------------------------------------------------------------------*/
/* FORM_Free:                                                               */
/*                                                                          */
/* Releases a form's three frames and its three images and leaves every     */
/* pointer NULL.  Needs no tests on how far FORM_Build got: FORM_Build     */
/* zeroes the form first, and free(NULL) and PNG_Free on an empty image     */
/* both do nothing, so it is safe on any form FORM_Build has touched.       */
/*                                                                          */
/* Arguments:                                                               */
/*     pForm : the form.                                                    */
/*                                                                          */
/* Returns:                                                                 */
/*     void : everything freed.                                             */
/*--------------------------------------------------------------------------*/

void FORM_Free(FORM_Form *pForm)
{
    /* free(NULL) is harmless, so a partly built form needs no tests. */
    free(pForm->FRM_pPlate);
    free(pForm->FRM_pBase);
    free(pForm->FRM_pFrame);

    /* Back to NULL, so a second call frees nothing twice. */
    pForm->FRM_pPlate = NULL;
    pForm->FRM_pBase  = NULL;
    pForm->FRM_pFrame = NULL;

    /* The art; each image is left empty. */
    PNG_Free(&pForm->FRM_imgBackground);
    PNG_Free(&pForm->FRM_imgFrame);
    PNG_Free(&pForm->FRM_imgFramePressed);
}

/*--------------------------------------------------------------------------*/
/* FORM_ApplyTheme:                                                         */
/*                                                                          */
/* Sets a config's whole look from one row of FORM_arrThemes, found by its  */
/* exact name, and clears every per-button color: a theme is a starting     */
/* point, and main() lays the --color- and --button- options over it        */
/* afterwards.  A name not in the table changes nothing, so the caller can  */
/* refuse the command line with the config as it was.                       */
/*                                                                          */
/* Arguments:                                                               */
/*     pConfig : the config whose look is set.                              */
/*     sName   : the theme's name, case and all.                            */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE for a name not in the table.               */
/*--------------------------------------------------------------------------*/

int FORM_ApplyTheme(FBM_Config *pConfig, const char *sName)
{
    Form_strctTheme *pTheme;                 // the theme found
    int              i;

    /* The theme by name: a short table, walked in order. */
    pTheme = NULL;

    for (i = 0; i < FORM_THEME_COUNT; i++)
    {   /* One theme per iteration. */
        if (strcmp(FORM_arrThemes[i].fth_sName, sName) == 0)
        {   /* This is the one. */
            pTheme = &FORM_arrThemes[i];
            break;
        }
    }

    if (pTheme == NULL)
    {   /* No such theme: the config is left as it was. */
        return(FAILURE);
    }

    /* Every part of the look the theme sets. */
    pConfig->FBMC_uColorBackground = pTheme->fth_uBackground;
    pConfig->FBMC_uColorText       = pTheme->fth_uText;
    pConfig->FBMC_uColorButton     = pTheme->fth_uButton;
    pConfig->FBMC_uColorPressed    = pTheme->fth_uPressed;
    pConfig->FBMC_uColorLabel      = pTheme->fth_uLabel;
    pConfig->FBMC_uColorCountdown  = pTheme->fth_uCountdown;
    pConfig->FBMC_enmButtonStyle   = pTheme->fth_enmStyle;
    pConfig->FBMC_iButtonRadius    = pTheme->fth_iRadius;

    for (i = 0; i < FBM_MAX_BUTTONS; i++)
    {   /* One button per iteration: no color of its own. */
        pConfig->FBMC_arrHasButtonColor[i] = FALSE;
        pConfig->FBMC_arrButtonColor[i]    = 0;
    }

    /* The look is set. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* FORM_DarkenColor:                                                        */
/*                                                                          */
/* A color darkened the way a press darkens art (FORM_Darken), each channel */
/* kept at FORM_DARKEN_NUM / FORM_DARKEN_DEN: the pressed look of a button  */
/* whose color was given with no pressed color of its own.                  */
/*                                                                          */
/* Arguments:                                                               */
/*     uColor : the color, 0x00RRGGBB.                                      */
/*                                                                          */
/* Returns:                                                                 */
/*     uint32_t : the darkened color.                                       */
/*--------------------------------------------------------------------------*/

uint32_t FORM_DarkenColor(uint32_t uColor)
{
    /* Mixed toward black by what the darkening takes away. */
    return(Form_Mix(uColor, 0x000000u, FORM_DARKEN_DEN - FORM_DARKEN_NUM, FORM_DARKEN_DEN));
}

/*--------------------------------------------------------------------------*/
/* FORM_Build:                                                              */
/*                                                                          */
/* Lays out, loads and draws the prompt in six steps: the button            */
/* rectangles; the art (a background, then button frames unless the        */
/* background is a pre-drawn form); the three frame buffers; the plate      */
/* (fill, background, message); the base (plate plus every button          */
/* normal); and the first frame, a copy of the base.  The form is zeroed    */
/* before anything can fail, so FORM_Free is safe after any return.         */
/*                                                                          */
/* Arguments:                                                               */
/*     pForm   : the form to build.                                         */
/*     pConfig : the command line's choices.                                */
/*     iWidth  : panel width.                                               */
/*     iHeight : panel height.                                              */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged).                                  */
/*--------------------------------------------------------------------------*/

int FORM_Build(FORM_Form *pForm, const FBM_Config *pConfig, int iWidth, int iHeight)
{
    FORM_Rect rectPanel;                     // the whole panel, for the background fill
    size_t    uPixels;                       // pixels in one frame
    int       i;

    /* Start from a zeroed form, so FORM_Free is safe whatever fails below. */
    memset(pForm, 0, sizeof(*pForm));

    /* The size, the borrowed config and the button count every step reads. */
    pForm->FRM_iWidth   = iWidth;
    pForm->FRM_iHeight  = iHeight;
    pForm->FRM_pConfig  = pConfig;
    pForm->FRM_iButtons = pConfig->FBMC_iButtons;

    /* STEP 1: the fixed button rectangles. */
    if (FORM_LayoutButtons(iWidth, iHeight, pForm->FRM_iButtons, pForm->FRM_arrButtons) != SUCCESS)
    {   /* The panel cannot hold the row. */
        LOG_Error("the panel (%dx%d) is too small for %d buttons", iWidth, iHeight, pForm->FRM_iButtons);
        return(FAILURE);
    }

    /* STEP 2: the art.  A background with no labels is a pre-drawn form,   */
    /* whose image has the buttons, so no button art is drawn or loaded.    */
    if (pConfig->FBMC_sBackgroundPath != NULL)
    {   /* A background image was asked for. */
        if (PNG_LoadFile(&pForm->FRM_imgBackground, pConfig->FBMC_sBackgroundPath) != SUCCESS)
        {   /* Unusable (already logged with the reason and the path). */
            return(FAILURE);
        }

        if ((pForm->FRM_imgBackground.PNGI_iWidth != iWidth) ||
            (pForm->FRM_imgBackground.PNGI_iHeight != iHeight))
        {   /* Drawn anyway, anchored top-left, so a pre-drawn form's buttons */
            /* stay where they were drawn relative to the panel's corner.      */
            LOG_Warn("the background is %dx%d but the panel is %dx%d; it is drawn from the top-left corner",
                     pForm->FRM_imgBackground.PNGI_iWidth, pForm->FRM_imgBackground.PNGI_iHeight,
                     iWidth, iHeight);
        }
    }

    if ((pConfig->FBMC_sBackgroundPath != NULL) && (pConfig->FBMC_iLabelCount == 0) &&
        (pConfig->FBMC_bDrawButtons == FALSE))
    {   /* A pre-drawn form (with --draw-buttons there is none: the buttons */
        /* are drawn over the background, numbered when unlabelled).        */
        pForm->FRM_bDrawButtons = FALSE;

        if ((pConfig->FBMC_sFramePath != NULL) || (pConfig->FBMC_sFramePressedPath != NULL))
        {   /* Button art has nothing to draw on a form that draws its own. */
            LOG_Warn("--button-frame is ignored for a pre-drawn form (a background with no labels)");
        }
    }
    else
    {   /* The prompt draws its buttons; load their art if any was given. */
        pForm->FRM_bDrawButtons = TRUE;

        if ((pConfig->FBMC_sFramePath != NULL) &&
            (PNG_LoadFile(&pForm->FRM_imgFrame, pConfig->FBMC_sFramePath) != SUCCESS))
        {   /* Unusable (already logged). */
            return(FAILURE);
        }

        if ((pConfig->FBMC_sFramePressedPath != NULL) &&
            (PNG_LoadFile(&pForm->FRM_imgFramePressed, pConfig->FBMC_sFramePressedPath) != SUCCESS))
        {   /* Unusable (already logged). */
            return(FAILURE);
        }
    }

    /* STEP 3: the three frame buffers. */
    uPixels = (size_t)iWidth * (size_t)iHeight;

    pForm->FRM_pPlate = (uint32_t *)malloc(uPixels * sizeof(uint32_t));
    pForm->FRM_pBase  = (uint32_t *)malloc(uPixels * sizeof(uint32_t));
    pForm->FRM_pFrame = (uint32_t *)malloc(uPixels * sizeof(uint32_t));

    if ((pForm->FRM_pPlate == NULL) || (pForm->FRM_pBase == NULL) || (pForm->FRM_pFrame == NULL))
    {   /* Out of memory (FORM_Free releases whichever did succeed). */
        LOG_Error("out of memory for a %dx%d prompt", iWidth, iHeight);
        return(FAILURE);
    }

    /* STEP 4: the plate - the fill, the background over it, the message.  */
    /* The fill stays visible wherever the background is transparent or    */
    /* does not reach.                                                      */
    rectPanel.FRCT_iX = 0;
    rectPanel.FRCT_iY = 0;
    rectPanel.FRCT_iW = iWidth;
    rectPanel.FRCT_iH = iHeight;
    FORM_FillRect(pForm->FRM_pPlate, iWidth, iHeight, &rectPanel, pConfig->FBMC_uColorBackground);

    if (pForm->FRM_imgBackground.PNGI_pRgba != NULL)
    {   /* The background, at its own size, from the top-left corner. */
        FORM_BlendScaled(pForm->FRM_pPlate, iWidth, iHeight, &pForm->FRM_imgBackground,
                         0, 0, pForm->FRM_imgBackground.PNGI_iWidth, pForm->FRM_imgBackground.PNGI_iHeight,
                         0, 0, pForm->FRM_imgBackground.PNGI_iWidth, pForm->FRM_imgBackground.PNGI_iHeight);
    }

    FORM_DrawMessage(pForm, pForm->FRM_pPlate);

    /* STEP 5: the base - the plate with every button in its normal state. */
    pForm->FRM_iLabelFace = FORM_ChooseLabelFace(pForm);
    memcpy(pForm->FRM_pBase, pForm->FRM_pPlate, uPixels * sizeof(uint32_t));

    for (i = 0; i < pForm->FRM_iButtons; i++)
    {   /* One button per iteration. */
        FORM_DrawButton(pForm, pForm->FRM_pBase, i, FALSE);
    }

    /* STEP 6: the first frame to show is the base itself. */
    memcpy(pForm->FRM_pFrame, pForm->FRM_pBase, uPixels * sizeof(uint32_t));

    /* The form is ready to present. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* FORM_Render:                                                             */
/*                                                                          */
/* Composes the frame to present from the base, redrawing one button       */
/* pressed when iPressed names one.  The pressed button is redrawn over     */
/* the PLATE's pixels (what lies beneath it), not over its own normal art,  */
/* so a transparent corner of pressed art shows the background, never the  */
/* normal button.  An out-of-range iPressed is treated as none.  Then, when */
/* iSecondsLeft is 0 or more, the countdown is drawn over the top right     */
/* corner of whatever is there.                                             */
/*                                                                          */
/* Arguments:                                                               */
/*     pForm        : a built form.                                         */
/*     iPressed     : button to show pressed, or -1.                        */
/*     iSecondsLeft : seconds to show as M:SS, or -1 for no countdown.      */
/*                                                                          */
/* Returns:                                                                 */
/*     void : FRM_pFrame is composed.                                       */
/*--------------------------------------------------------------------------*/

void FORM_Render(FORM_Form *pForm, int iPressed, int iSecondsLeft)
{
    size_t uPixels;                          // pixels in one frame
    char   sCount[16];                       // the countdown's text, M:SS
    int    iCountLen;                        // its length
    int    iCountW;                          // its width in pixels

    uPixels = (size_t)pForm->FRM_iWidth * (size_t)pForm->FRM_iHeight;

    /* Every button normal. */
    memcpy(pForm->FRM_pFrame, pForm->FRM_pBase, uPixels * sizeof(uint32_t));

    if ((iPressed >= 0) && (iPressed < pForm->FRM_iButtons))
    {   /* One held down: put back what lies under it, then draw it pressed. */
        FORM_CopyRegion(pForm->FRM_pFrame, pForm->FRM_pPlate, pForm->FRM_iWidth, pForm->FRM_iHeight,
                        &pForm->FRM_arrButtons[iPressed]);
        FORM_DrawButton(pForm, pForm->FRM_pFrame, iPressed, TRUE);
    }

    if (iSecondsLeft >= 0)
    {   /* A countdown asked for: the time left as minutes and two-digit    */
        /* seconds (0:45, 12:00), the same shape at every length so it      */
        /* reads at once as a clock.  The largest timeout, 3600 s, is 60:00, */
        /* so the buffer is never close to full.  It is right-aligned on    */
        /* the side margin, its line's top FORM_COUNTDOWN_TOP below the     */
        /* panel's edge; the message area starts below that line            */
        /* (FORM_DrawMessage), so nothing of ours lies under it - on a      */
        /* pre-drawn form it lies over the image's own corner.  The frame   */
        /* was rebuilt from the base above, so the previous second's digits */
        /* are already gone.                                                */
        iCountLen = snprintf(sCount, sizeof(sCount), "%d:%02d", iSecondsLeft / 60, iSecondsLeft % 60);
        iCountW   = FONT_TextWidth(FORM_COUNTDOWN_FACE, sCount, iCountLen);
        FONT_DrawText(pForm->FRM_pFrame, pForm->FRM_iWidth, pForm->FRM_iHeight,
                      pForm->FRM_iWidth - FORM_SIDE_MARGIN - iCountW, FORM_COUNTDOWN_TOP,
                      sCount, iCountLen, FORM_COUNTDOWN_FACE, pForm->FRM_pConfig->FBMC_uColorCountdown);
    }
}

/*--------------------------------------------------------------------------*/
/* FORM_ButtonAt:                                                           */
/*                                                                          */
/* Hit-tests a point against the fixed button rectangles.  A rectangle      */
/* holds x from its left edge up to but not including left + width (and y  */
/* likewise), so the pixel just past a button's right edge is the first    */
/* pixel of the gap, and no point can lie in two buttons.                   */
/*                                                                          */
/* Arguments:                                                               */
/*     pForm : a built form.                                                */
/*     iX    : panel x.                                                     */
/*     iY    : panel y.                                                     */
/*                                                                          */
/* Returns:                                                                 */
/*     int : the button, or -1.                                             */
/*--------------------------------------------------------------------------*/

int FORM_ButtonAt(const FORM_Form *pForm, int iX, int iY)
{
    const FORM_Rect *pRect;                  // the button being tested
    int              i;

    for (i = 0; i < pForm->FRM_iButtons; i++)
    {   /* One button per iteration; they never overlap, so the first hit is the only one. */
        pRect = &pForm->FRM_arrButtons[i];

        if ((iX >= pRect->FRCT_iX) && (iX < (pRect->FRCT_iX + pRect->FRCT_iW)) &&
            (iY >= pRect->FRCT_iY) && (iY < (pRect->FRCT_iY + pRect->FRCT_iH)))
        {   /* Inside this one. */
            return(i);
        }
    }

    /* Between buttons, or above the row. */
    return(-1);
}
