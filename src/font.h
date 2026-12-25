/*--------------------------------------------------------------------------*/
/* SPDX-License-Identifier: GPL-2.0-or-later                                */
/* Copyright (c) 2026 B. C. Services                                        */
/*                                                                          */
/* Licensed under the GNU General Public License version 2 or later --      */
/* see LICENSE beside this source.  GPL-2.0 full text in GPL-2.0.txt.       */
/*--------------------------------------------------------------------------*/
/* font.h:                                                                  */
/*                                                                          */
/* The prompt's one font: the Montserrat Medium typeface at a few fixed     */
/* sizes ("faces"), each glyph a box of 4-bit coverage that is alpha-       */
/* blended onto the frame, so the edges of every stroke are smooth over a   */
/* flat fill and over a background image alike.  The glyph tables are      */
/* fontdata.c's, generated once and compiled in: no font file, no renderer  */
/* and no library at run time.  Only printable ASCII is present; any other */
/* byte (a control code, any byte of a UTF-8 sequence) is measured and      */
/* drawn as '?', so a character the font cannot show leaves a visible mark  */
/* rather than a silent gap.                                                */
/*                                                                          */
/* A face is chosen by its index, 0 the smallest, FONT_FACES - 1 the        */
/* largest; the caller fits text by trying faces from the largest down.     */
/* Text is placed by the TOP of its line: a line is FONT_LineHeight pixels  */
/* tall, its baseline FONT_Baseline pixels below that top, and a capital    */
/* letter stands FONT_CapHeight pixels above the baseline -- the three      */
/* measures a caller needs to stack lines and to centre a label.            */
/*                                                                          */
/* Drawing goes straight into a 32-bit canvas of 0x00RRGGBB pixels - the    */
/* form's composition buffer - with every pixel clipped to the canvas, so a */
/* string that runs past an edge is cut rather than written out of bounds.  */
/*--------------------------------------------------------------------------*/

#ifndef FBMORDEN_FONT_H
#define FBMORDEN_FONT_H

/* The fixed-width pixel type, and the glyph tables whose face count this   */
/* header passes on to its callers.                                         */
#include <stdint.h>

#include "fontdata.h"

/*--------------------------------------------------------------------------*/
/* The faces - documentation table.                                         */
/*--------------------------------------------------------------------------*/

#define FONT_FACES  FDATA_FACES              // faces available, index 0 the smallest; set by the generated tables

/*--------------------------------------------------------------------------*/
/* The font's functions - documentation table.  Each takes a face index,    */
/* 0 to FONT_FACES - 1; the boxed headers are on the definitions in font.c. */
/*--------------------------------------------------------------------------*/

int FONT_TextWidth(int iFace, const char *sText, int iChars);    // width of a run of characters, in pixels
int FONT_LineHeight(int iFace);                                  // step from one line's top to the next line's top
int FONT_Baseline(int iFace);                                    // the baseline's depth below the top of its line
int FONT_CapHeight(int iFace);                                   // height of a capital letter above the baseline
void FONT_DrawText(uint32_t *pCanvas, int iCanvasW, int iCanvasH,
                   int iX, int iTop, const char *sText, int iChars,
                   int iFace, uint32_t uColor);                  // blends a run into the canvas, the line's top at iTop

#endif // FBMORDEN_FONT_H
