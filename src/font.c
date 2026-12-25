/*--------------------------------------------------------------------------*/
/* SPDX-License-Identifier: GPL-2.0-or-later                                */
/* Copyright (c) 2026 B. C. Services                                        */
/*                                                                          */
/* Licensed under the GNU General Public License version 2 or later --      */
/* see LICENSE beside this source.  GPL-2.0 full text in GPL-2.0.txt.       */
/*--------------------------------------------------------------------------*/
/* font.c:                                                                  */
/*                                                                          */
/* Implementation of the font declared in font.h: measuring and drawing    */
/* text in one of the faces fontdata.c holds.  This file holds code only;  */
/* the typeface itself - every glyph's coverage and metrics - is the        */
/* generated data in fontdata.c, under the typeface's own licence.          */
/*                                                                          */
/* How a run of text is laid down, the same way the font converter that     */
/* made the tables lays it down (LVGL's lv_font_conv, whose drawing code    */
/* this follows): a PEN starts at the run's left edge and moves right by    */
/* each glyph's advance, kept in sixteenths of a pixel so the fractions of  */
/* a run of advances add up instead of being lost one character at a time. */
/* Each glyph's box is placed relative to the pen and to the line's         */
/* BASELINE: its left edge fdg_iOfsX pixels right of the pen (rounded to    */
/* the nearest pixel), its bottom edge fdg_iOfsY pixels above the baseline  */
/* (negative for a descender).  Every box pixel holds a coverage from 0     */
/* (untouched) to 15 (fully inked), which becomes an alpha of coverage * 17 */
/* (15 * 17 = 255) and blends the ink color over what the canvas holds.     */
/*                                                                          */
/* Kerning is not applied: the converter's kerning classes were not taken  */
/* into the tables, so pairs such as "AV" sit at their plain advances.  At */
/* the sizes a prompt uses the difference is a pixel or two, and a prompt's */
/* text is short; the tables stay half the size without them.               */
/*--------------------------------------------------------------------------*/

/* The font's own declarations (and through them fontdata.h's tables and    */
/* stdint.h's pixel type), and size_t for the canvas offsets.               */
#include "font.h"

#include <stddef.h>

/*--------------------------------------------------------------------------*/
/* The file-private function, declared ahead - documentation table.         */
/*--------------------------------------------------------------------------*/

static FDATA_strctGlyph *Font_Glyph(FDATA_strctFace *pFace, char cChar);   // the glyph a character is measured and drawn as

/*--------------------------------------------------------------------------*/
/* Glyph lookup.                                                            */
/*--------------------------------------------------------------------------*/

/*--------------------------------------------------------------------------*/
/* Font_Glyph:                                                              */
/*                                                                          */
/* The glyph one character is measured and drawn as, in one face.  The      */
/* tables hold only printable ASCII, so this is also where every other     */
/* byte becomes '?': measuring and drawing both come through here, which    */
/* is what keeps a measured width and the drawn text in agreement for any   */
/* string at all, UTF-8 included.                                           */
/*                                                                          */
/* Arguments:                                                               */
/*     pFace : the face to look in.                                         */
/*     cChar : the character, any byte value.                               */
/*                                                                          */
/* Returns:                                                                 */
/*     FDATA_strctGlyph * : the glyph's entry in pFace's table; never NULL. */
/*--------------------------------------------------------------------------*/

static FDATA_strctGlyph *Font_Glyph(FDATA_strctFace *pFace, char cChar)
{
    int iCode;                               // the character as an unsigned byte value

    /* The byte read as unsigned: a plain char is signed on some targets,    */
    /* where a UTF-8 byte (0x80..0xFF) would come out negative and index     */
    /* before the table.  Unsigned, it is simply large and fails the range   */
    /* test below like any other character the font does not hold.          */
    iCode = (int)(unsigned char)cChar;

    if ((iCode < FDATA_FIRST_CODE) || (iCode >= (FDATA_FIRST_CODE + FDATA_GLYPHS)))
    {   /* Not printable ASCII - a control code or part of a multi-byte     */
        /* character: shown as a question mark, so the gap is visible.      */
        iCode = '?';
    }

    /* Glyph i is character FDATA_FIRST_CODE + i, in code order. */
    return(&pFace->fdf_pGlyphs[iCode - FDATA_FIRST_CODE]);
}

/*--------------------------------------------------------------------------*/
/* Measuring.                                                               */
/*--------------------------------------------------------------------------*/

/*--------------------------------------------------------------------------*/
/* FONT_TextWidth:                                                          */
/*                                                                          */
/* How wide a run of characters is in one face: the distance the pen       */
/* travels across it, which is what the form centres text by, wraps lines  */
/* at and fits labels into buttons with.  It is the same arithmetic         */
/* FONT_DrawText's pen does, so a run measured to fit is drawn to fit.      */
/*                                                                          */
/* Arguments:                                                               */
/*     iFace  : the face, 0 to FONT_FACES - 1.                              */
/*     sText  : the characters; need not be NUL-terminated.                 */
/*     iChars : how many of them to measure (0 or more).                    */
/*                                                                          */
/* Returns:                                                                 */
/*     int : the width in pixels, rounded to the nearest; 0 for no          */
/*           characters.                                                    */
/*--------------------------------------------------------------------------*/

int FONT_TextWidth(int iFace, const char *sText, int iChars)
{
    int iWidth16;                            // the advances summed so far, in 1/16 pixel
    int i;

    /* The advances are summed in sixteenths and rounded once at the end:   */
    /* rounding each character's advance instead would lose or gain up to   */
    /* half a pixel per character, and a long line would measure several    */
    /* pixels away from where the pen actually ends.                        */
    iWidth16 = 0;

    for (i = 0; i < iChars; i++)
    {   /* One character per iteration: its advance added to the run. */
        iWidth16 += Font_Glyph(&FDATA_arrFaces[iFace], sText[i])->fdg_iAdvance16;
    }

    /* The run's width, to the nearest whole pixel (+8 sixteenths rounds). */
    return((iWidth16 + 8) / 16);
}

/*--------------------------------------------------------------------------*/
/* FONT_LineHeight:                                                         */
/*                                                                          */
/* The height one line of a face needs: the step from one line's top to the */
/* next line's top, tall enough for the highest accent and the lowest       */
/* descender the face holds, so stacked lines never touch.                  */
/*                                                                          */
/* Arguments:                                                               */
/*     iFace : the face, 0 to FONT_FACES - 1.                               */
/*                                                                          */
/* Returns:                                                                 */
/*     int : the line height in pixels.                                     */
/*--------------------------------------------------------------------------*/

int FONT_LineHeight(int iFace)
{
    /* As the font converter measured it when the face was rasterized. */
    return(FDATA_arrFaces[iFace].fdf_iLineHeight);
}

/*--------------------------------------------------------------------------*/
/* FONT_Baseline:                                                           */
/*                                                                          */
/* How far below the top of its line a face's baseline lies - the line      */
/* letters stand on.  A caller that wants a glyph's ink at a particular     */
/* height (a label centred in a button) converts between that height and   */
/* the line top FONT_DrawText takes with this.                              */
/*                                                                          */
/* Arguments:                                                               */
/*     iFace : the face, 0 to FONT_FACES - 1.                               */
/*                                                                          */
/* Returns:                                                                 */
/*     int : the baseline's depth below the line's top, in pixels.          */
/*--------------------------------------------------------------------------*/

int FONT_Baseline(int iFace)
{
    /* The tables give the baseline's height above the BOTTOM of the line  */
    /* (the room kept for descenders), so its depth below the top is the    */
    /* line height less that.                                               */
    return(FDATA_arrFaces[iFace].fdf_iLineHeight - FDATA_arrFaces[iFace].fdf_iBaseLine);
}

/*--------------------------------------------------------------------------*/
/* FONT_CapHeight:                                                          */
/*                                                                          */
/* How tall a capital letter stands above the baseline in a face - the     */
/* body of the text, without accents or descenders.  It is what a label is */
/* centred on in its button, so a row of labels sits optically centred     */
/* whatever letters each happens to hold, and what a label is checked to    */
/* fit against vertically.                                                  */
/*                                                                          */
/* Arguments:                                                               */
/*     iFace : the face, 0 to FONT_FACES - 1.                               */
/*                                                                          */
/* Returns:                                                                 */
/*     int : the capital height in pixels.                                  */
/*--------------------------------------------------------------------------*/

int FONT_CapHeight(int iFace)
{
    FDATA_strctGlyph *pGlyph;                // the face's capital H

    /* Taken from the capital H, the letter type designers measure the cap  */
    /* height by: flat top, flat bottom, standing exactly on the baseline.  */
    /* Its box's top is its height plus its bottom's offset above the       */
    /* baseline (0 for a letter standing on it).                            */
    pGlyph = Font_Glyph(&FDATA_arrFaces[iFace], 'H');

    /* The top of the H's box, measured up from the baseline. */
    return(pGlyph->fdg_iOfsY + pGlyph->fdg_iHeight);
}

/*--------------------------------------------------------------------------*/
/* Drawing.                                                                 */
/*--------------------------------------------------------------------------*/

/*--------------------------------------------------------------------------*/
/* FONT_DrawText:                                                           */
/*                                                                          */
/* Draws a run of characters in one face, the top of its line at iTop and   */
/* the pen starting at iX.  Each glyph pixel's coverage blends the ink      */
/* color over what the canvas already holds - nothing is written where a   */
/* glyph has no ink - so text lies smoothly over a flat fill or an image.  */
/* Every pixel is clipped to the canvas: a run may start left of it, run    */
/* past its right edge, or sit partly above or below it.                    */
/*                                                                          */
/* Arguments:                                                               */
/*     pCanvas  : the canvas, iCanvasW * iCanvasH pixels of 0x00RRGGBB,     */
/*                row by row with no padding.                               */
/*     iCanvasW : canvas width in pixels.                                   */
/*     iCanvasH : canvas height in pixels.                                  */
/*     iX       : the pen's starting x (may be negative; clipped).          */
/*     iTop     : the top of the line, in canvas pixels (may be negative).  */
/*     sText    : the characters; need not be NUL-terminated.               */
/*     iChars   : how many to draw (0 or more).                             */
/*     iFace    : the face, 0 to FONT_FACES - 1.                            */
/*     uColor   : the ink color, 0x00RRGGBB.                                */
/*                                                                          */
/* Returns:                                                                 */
/*     void : blends ink into the canvas only.                              */
/*--------------------------------------------------------------------------*/

void FONT_DrawText(uint32_t *pCanvas, int iCanvasW, int iCanvasH,
                   int iX, int iTop, const char *sText, int iChars,
                   int iFace, uint32_t uColor)
{
    FDATA_strctFace  *pFace;                 // the face drawn in
    FDATA_strctGlyph *pGlyph;                // the glyph being drawn
    uint8_t          *pBits;                 // its packed coverage, two pixels to a byte
    uint32_t         *pPixel;                // the canvas pixel being blended
    uint32_t          uOld;                  // that pixel before the blend
    uint32_t          uAlpha;                // the ink's weight in the blend, 0..255
    uint32_t          uRed;                  // the blended red channel
    uint32_t          uGreen;                // the blended green channel
    uint32_t          uBlue;                 // the blended blue channel
    int               iPen16;                // the pen's x, in 1/16 pixel
    int               iBaseY;                // the baseline's y on the canvas
    int               iLeft;                 // the glyph box's left edge on the canvas
    int               iBoxTop;               // the glyph box's top edge on the canvas
    int               iCanvasX;              // a box pixel's canvas x
    int               iCanvasY;              // a box row's canvas y
    int               iPixel;                // a pixel's index within the box, row by row
    int               iCover;                // that pixel's coverage, 0..15
    int               i;
    int               x;
    int               y;

    /* The face, the pen at the run's start (in sixteenths, so the advances */
    /* below add up exactly), and the baseline every glyph is placed from.  */
    pFace  = &FDATA_arrFaces[iFace];
    iPen16 = iX * 16;
    iBaseY = iTop + FONT_Baseline(iFace);

    for (i = 0; i < iChars; i++)
    {   /* One character per iteration: its box blended, then the pen moved on. */

        /* The glyph and its coverage bytes.  The box's left edge is the pen  */
        /* rounded to a whole pixel plus the glyph's own offset; its top is   */
        /* found up from the baseline: the box's bottom sits fdg_iOfsY above  */
        /* the baseline, and its top a box height above that.                 */
        pGlyph  = Font_Glyph(pFace, sText[i]);
        pBits   = pFace->fdf_pBitmap + pGlyph->fdg_iOffset;
        iLeft   = ((iPen16 + 8) / 16) + pGlyph->fdg_iOfsX;
        iBoxTop = iBaseY - pGlyph->fdg_iOfsY - pGlyph->fdg_iHeight;

        for (y = 0; y < pGlyph->fdg_iHeight; y++)
        {   /* One row of the box per iteration. */
            iCanvasY = iBoxTop + y;

            if ((iCanvasY < 0) || (iCanvasY >= iCanvasH))
            {   /* The whole row is above or below the canvas: nothing of it is */
                /* drawn, and it is skipped whole rather than tested per pixel. */
                continue;
            }

            for (x = 0; x < pGlyph->fdg_iWidth; x++)
            {   /* One pixel of the row per iteration. */

                /* The pixel's coverage.  The box is packed row after row with  */
                /* no padding at a row's end, two pixels to a byte, the FIRST   */
                /* pixel in the HIGH nibble - the order the converter's own     */
                /* drawing code reads (its mask starts at 0xF0).  Reading the   */
                /* low nibble first would draw every glyph as a scramble of     */
                /* its neighboring pixels, still roughly the right shape.       */
                iPixel = (y * pGlyph->fdg_iWidth) + x;

                if ((iPixel & 1) == 0)
                {   /* An even pixel: the high nibble of its byte. */
                    iCover = (pBits[iPixel / 2] >> 4) & 0x0F;
                }
                else
                {   /* An odd pixel: the low nibble. */
                    iCover = pBits[iPixel / 2] & 0x0F;
                }

                iCanvasX = iLeft + x;

                if ((iCover == 0) || (iCanvasX < 0) || (iCanvasX >= iCanvasW))
                {   /* No ink in this pixel, or it lies left or right of the    */
                    /* canvas: the canvas is left exactly as it was.            */
                    continue;
                }

                /* The blend.  The coverage becomes the ink's weight, 15 being */
                /* full ink (15 * 17 = 255), and each channel moves that far    */
                /* from the canvas's value toward the ink's: weight * ink plus  */
                /* (255 - weight) * old, over 255.  Channels are blended apart  */
                /* because they are independent 8-bit fields of the word; the   */
                /* top byte of the result is left 0, as every canvas pixel is.  */
                pPixel = pCanvas + ((size_t)iCanvasY * (size_t)iCanvasW) + (size_t)iCanvasX;
                uOld   = *pPixel;
                uAlpha = (uint32_t)iCover * 17u;
                uRed   = ((((uColor >> 16) & 0xFFu) * uAlpha) + (((uOld >> 16) & 0xFFu) * (255u - uAlpha))) / 255u;
                uGreen = ((((uColor >> 8) & 0xFFu) * uAlpha) + (((uOld >> 8) & 0xFFu) * (255u - uAlpha))) / 255u;
                uBlue  = (((uColor & 0xFFu) * uAlpha) + ((uOld & 0xFFu) * (255u - uAlpha))) / 255u;

                /* The blended pixel written back. */
                *pPixel = (uRed << 16) | (uGreen << 8) | uBlue;
            }
        }

        /* The pen moves on by the glyph's advance, in sixteenths, ready for */
        /* the next character.                                               */
        iPen16 += pGlyph->fdg_iAdvance16;
    }
}
