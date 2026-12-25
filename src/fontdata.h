/*--------------------------------------------------------------------------*/
/* SPDX-License-Identifier: GPL-2.0-or-later                                */
/* Copyright (c) 2026 B. C. Services                                        */
/*                                                                          */
/* Licensed under the GNU General Public License version 2 or later --      */
/* see LICENSE beside this source.  GPL-2.0 full text in GPL-2.0.txt.       */
/*--------------------------------------------------------------------------*/
/* fontdata.h:                                                              */
/*                                                                          */
/* The smooth font's tables, as fontdata.c holds them: a few sizes of one   */
/* typeface (Montserrat Medium), each glyph a box of 4-bit coverage values  */
/* (0 = none of the pixel covered, 15 = all of it) to be alpha-blended onto */
/* the frame.  The data is generated once, from LVGL's copy of the          */
/* typeface; nothing about it is computed at run time.  Only the printable  */
/* ASCII characters are present, U+0020 to U+007E, glyph i being character  */
/* FDATA_FIRST_CODE + i.                                                    */
/*                                                                          */
/* A glyph's box is placed relative to the pen: its left edge fdg_iOfsX     */
/* pixels right of the pen, its bottom edge fdg_iOfsY pixels above the      */
/* baseline; the pen then moves right by the advance, in sixteenths of a    */
/* pixel.  The box's pixels are packed row after row, two to a byte, the    */
/* first pixel in the high nibble, with no padding at a row's end.          */
/*                                                                          */
/* This header - the tables' shape - is fbMorden's own.  The data in        */
/* fontdata.c is the typeface's, under its own license, the SIL Open Font   */
/* License 1.1 (OFL.txt at the top of the tree), not under fbMorden's GPL.  */
/*--------------------------------------------------------------------------*/

#ifndef FBMORDEN_FONTDATA_H
#define FBMORDEN_FONTDATA_H

#include <stdint.h>

/*--------------------------------------------------------------------------*/
/* The tables' shape - documentation table.                                 */
/*--------------------------------------------------------------------------*/

#define FDATA_FIRST_CODE  0x20               // the character of glyph 0 (space)
#define FDATA_GLYPHS      95                 // glyphs per face: U+0020 to U+007E
#define FDATA_FACES       4                  // sizes held, smallest first

/*--------------------------------------------------------------------------*/
/* FDATA_strctGlyph: one glyph's place in its face's bitmap and its metrics */
/* - documentation table.                                                   */
/*--------------------------------------------------------------------------*/

typedef struct
{
    int fdg_iOffset;                         // byte offset of the glyph's packed box in the face's bitmap
    int fdg_iAdvance16;                      // how far the pen moves after it, in 1/16 pixel
    int fdg_iWidth;                          // the box's width in pixels (0 for a space)
    int fdg_iHeight;                         // the box's height in pixels
    int fdg_iOfsX;                           // the box's left edge, pixels right of the pen
    int fdg_iOfsY;                           // the box's bottom edge, pixels above the baseline (negative: a descender)
} FDATA_strctGlyph;

/*--------------------------------------------------------------------------*/
/* FDATA_strctFace: one size - documentation table.                         */
/*--------------------------------------------------------------------------*/

typedef struct
{
    int               fdf_iSize;             // the size the face was rasterized at, in pixels
    int               fdf_iLineHeight;       // the height a line of it needs, in pixels
    int               fdf_iBaseLine;         // the baseline, pixels above the bottom of a line
    FDATA_strctGlyph *fdf_pGlyphs;           // its FDATA_GLYPHS glyphs
    uint8_t          *fdf_pBitmap;           // its glyphs' packed boxes
} FDATA_strctFace;

/*--------------------------------------------------------------------------*/
/* The faces, smallest first - one true shared global, constant data that   */
/* nothing writes (defined in fontdata.c).                                  */
/*--------------------------------------------------------------------------*/

extern FDATA_strctFace FDATA_arrFaces[FDATA_FACES];

#endif // FBMORDEN_FONTDATA_H
