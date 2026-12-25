/*--------------------------------------------------------------------------*/
/* SPDX-License-Identifier: GPL-2.0-or-later                                */
/* Copyright (c) 2026 B. C. Services                                        */
/*                                                                          */
/* Licensed under the GNU General Public License version 2 or later --      */
/* see LICENSE beside this source.  GPL-2.0 full text in GPL-2.0.txt.       */
/*--------------------------------------------------------------------------*/
/* png.h:                                                                   */
/*                                                                          */
/* The PNG decoder for the prompt's artwork (the background form and the    */
/* button frames), read at run time so the art can change without a        */
/* rebuild.  It reads the WHOLE PNG specification: bit depths 1, 2, 4, 8    */
/* and 16; greyscale, RGB, palette, grey + alpha and RGBA; tRNS in both of  */
/* its forms; Adam7 interlacing.  It is a C port of our GraphicsEncDec      */
/* library's decoder, whose pixel paths derive from stb_image, with its own */
/* DEFLATE inflater (see png.c, and LICENSE for stb_image's notice).        */
/*                                                                          */
/* A damaged or illegal file is REFUSED with a stderr line that names what  */
/* is wrong, never approximated: the CRC-32 of every chunk it uses and the  */
/* zlib Adler-32 are checked, the data must fill the image exactly, and the */
/* chunk / colour-type rules are enforced.  A refused file costs the caller */
/* one clear error; a guessed one would draw garbage on a prompt somebody   */
/* has to answer.  An ancillary chunk it does not use is skipped without a  */
/* CRC check (a damaged comment says nothing about the pixels); an unknown  */
/* CRITICAL chunk is refused.                                               */
/*                                                                          */
/* The output is always 8-bit RGBA, four bytes per pixel in R, G, B, A      */
/* order, rows top to bottom with no padding: grey is spread to R, G and B, */
/* an image without alpha gets 255, and a 16-bit sample keeps its high      */
/* byte.                                                                    */
/*--------------------------------------------------------------------------*/

#ifndef FBMORDEN_PNG_H
#define FBMORDEN_PNG_H

#include <stddef.h>

/*--------------------------------------------------------------------------*/
/* Size limits.  They bound the memory a hostile or mistaken file can make  */
/* the decoder ask for; a panel image is a few hundred pixels on a side.    */
/*--------------------------------------------------------------------------*/

#define PNG_MAX_DIMENSION    4096                   // largest width or height accepted, in pixels
#define PNG_MAX_FILE_BYTES   (32L * 1024L * 1024L)  // largest PNG file PNG_LoadFile will read, in bytes

/*--------------------------------------------------------------------------*/
/* PNG_Image:                                                               */
/*                                                                          */
/* A decoded image.  PNGI_pRgba is owned by the struct and released by      */
/* PNG_Free; an empty image (never loaded, failed, or freed) has width and  */
/* height 0 and a NULL pointer, so it is safe to free twice.                */
/*--------------------------------------------------------------------------*/

typedef struct
{
    int            PNGI_iWidth;                     // width in pixels (0 when empty)
    int            PNGI_iHeight;                    // height in pixels (0 when empty)
    unsigned char *PNGI_pRgba;                      // PNGI_iWidth * PNGI_iHeight * 4 bytes, R G B A; NULL when empty
} PNG_Image;

/*--------------------------------------------------------------------------*/
/* PNG_LoadFile:                                                            */
/*                                                                          */
/* Reads a PNG file whole (up to PNG_MAX_FILE_BYTES) and decodes it with    */
/* PNG_DecodeMemory.  On any failure - the file cannot be read, is too big, */
/* is damaged, or breaks one of the format's rules - the reason is logged   */
/* with the file's path and the image is left empty.                        */
/*                                                                          */
/* Arguments:                                                               */
/*     pImg  : receives the decoded image; emptied first.                   */
/*     sPath : the file to read.                                            */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS with *pImg filled, or FAILURE (logged) with it empty.  */
/*--------------------------------------------------------------------------*/

int PNG_LoadFile(PNG_Image *pImg, const char *sPath);

/*--------------------------------------------------------------------------*/
/* PNG_DecodeMemory:                                                        */
/*                                                                          */
/* Decodes a complete PNG file held in memory: checks the signature, walks  */
/* the chunks (checking the CRC of every chunk it uses), reads IHDR, checks */
/* the chunk / colour-type rules, joins the IDAT data, inflates it to       */
/* exactly the size the header implies (checking the zlib header and the    */
/* Adler-32), reverses the row filters (per pass for an Adam7 image),       */
/* unpacks samples narrower than a byte, resolves a palette or a tRNS       */
/* transparent colour, and converts the result to 8-bit RGBA.  The input is */
/* only read.                                                               */
/*                                                                          */
/* Arguments:                                                               */
/*     pImg  : receives the decoded image; emptied first.                   */
/*     pData : the file's bytes.                                            */
/*     uLen  : how many bytes pData holds.                                  */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS with *pImg filled, or FAILURE (the reason logged) with */
/*           it empty.                                                      */
/*--------------------------------------------------------------------------*/

int PNG_DecodeMemory(PNG_Image *pImg, const unsigned char *pData, size_t uLen);

/*--------------------------------------------------------------------------*/
/* PNG_Free:                                                                */
/*                                                                          */
/* Releases a decoded image's pixels and leaves it empty.  Safe on an image */
/* that is already empty.                                                   */
/*                                                                          */
/* Arguments:                                                               */
/*     pImg : the image to release.                                         */
/*                                                                          */
/* Returns:                                                                 */
/*     void : *pImg is empty afterwards.                                    */
/*--------------------------------------------------------------------------*/

void PNG_Free(PNG_Image *pImg);

#endif // FBMORDEN_PNG_H
