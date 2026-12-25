/*--------------------------------------------------------------------------*/
/* SPDX-License-Identifier: GPL-2.0-or-later                                */
/* Copyright (c) 2026 B. C. Services                                        */
/*                                                                          */
/* Licensed under the GNU General Public License version 2 or later --      */
/* see LICENSE beside this source.  GPL-2.0 full text in GPL-2.0.txt.       */
/*--------------------------------------------------------------------------*/
/* png.c:                                                                   */
/*                                                                          */
/* Implementation of the PNG decoder declared in png.h: the WHOLE PNG       */
/* specification on the decode side - bit depths 1, 2, 4, 8 and 16; colour  */
/* types 0, 2, 3, 4 and 6; all five scanline filters; palettes and sub-byte */
/* greyscale; tRNS in both of its forms (per-entry palette alpha, and the   */
/* single transparent colour types 0 and 2 name); and Adam7 interlacing.    */
/* Every legal PNG decodes; every refusal is a statement about the FILE.    */
/*                                                                          */
/* WHERE IT COMES FROM.  Everything above the zlib layer is a C port of our */
/* own GraphicsEncDec library's PNG decoder (its PngCodec.cs, the decode    */
/* half), which is itself validated against reference files.  That          */
/* decoder's pixel paths were transcoded from stb_image.h v2.30 by Sean     */
/* Barrett and its contributors (https://github.com/nothings/stb; MIT or    */
/* public domain), so the pixel paths here derive from it too: LICENSE      */
/* carries its notice.  The function names are kept - PNG_TryParseIhdr,     */
/* PNG_TryUnfilterImage and the rest - so a function here can be read       */
/* beside the one it was ported from.  Those functions return SUCCESS /     */
/* FAILURE and log their reason where the original returned bool and a      */
/* reason string.                                                           */
/*                                                                          */
/* THE ONE PART THAT IS NOT PORTED is the DEFLATE inflater: it is this      */
/* file's own, written from RFC 1950 and RFC 1951, in the stages below the  */
/* chunk layer, so the program needs no compression library.                */
/*                                                                          */
/* The decoder produces the file's own channels at 8 or 16 bits, as the     */
/* original does, and a final step (PNG_ToRgba8) turns that into the 8-bit  */
/* RGBA this program draws with: grey is spread to R, G and B, a missing    */
/* alpha is 255, and a 16-bit sample keeps its high byte.                   */
/*--------------------------------------------------------------------------*/

#include "png.h"
#include "log.h"
#include "fbmorden.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*--------------------------------------------------------------------------*/
/* Colour types (the specification's own values; 1 and 5 do not exist,     */
/* because the number is a bit field: 1 palette, 2 colour, 4 alpha).        */
/*--------------------------------------------------------------------------*/

#define PNG_COLOR_GRAY        0              // one greyscale sample
#define PNG_COLOR_RGB         2              // three samples
#define PNG_COLOR_PALETTE     3              // one sample, an index into PLTE
#define PNG_COLOR_GRAY_ALPHA  4              // two samples
#define PNG_COLOR_RGBA        6              // four samples

#define PNG_INTERLACE_NONE    0              // rows in order, top to bottom
#define PNG_INTERLACE_ADAM7   1              // seven interleaved passes

#define PNG_FILTER_NONE       0              // prediction 0
#define PNG_FILTER_SUB        1              // prediction a: the byte one pixel to the left
#define PNG_FILTER_UP         2              // prediction b: the byte above
#define PNG_FILTER_AVERAGE    3              // prediction (a + b) >> 1
#define PNG_FILTER_PAETH      4              // whichever of a, b, c is nearest a + b - c

/*--------------------------------------------------------------------------*/
/* Chunk types packed big-endian into a uint32, so a comparison is one      */
/* integer test.                                                            */
/*--------------------------------------------------------------------------*/

#define PNG_TYPE_IHDR         0x49484452UL   // "IHDR" image header, always first
#define PNG_TYPE_PLTE         0x504C5445UL   // "PLTE" palette
#define PNG_TYPE_IDAT         0x49444154UL   // "IDAT" compressed pixel data
#define PNG_TYPE_IEND         0x49454E44UL   // "IEND" end marker, always last
#define PNG_TYPE_TRNS         0x74524E53UL   // "tRNS" transparency
#define PNG_ANCILLARY_BIT     0x20000000UL   // bit 5 of the first byte: lower case = ancillary

#define PNG_SIGNATURE_SIZE    8              // the eight designed bytes
#define PNG_CHUNK_OVERHEAD    12             // 4 length + 4 type + 4 CRC
#define PNG_IHDR_DATA_SIZE    13             // IHDR's data is exactly this long
#define PNG_MAX_CHUNK_LEN     0x7FFFFFFFUL   // the specification's cap on a chunk length

#define PNG_PALETTE_ENTRY_BYTES  3           // red, green, blue; alpha comes from tRNS
#define PNG_PALETTE_MAX_ENTRIES  256         // an 8-bit index cannot reach further
#define PNG_RGBA_ENTRY_BYTES     4           // the working palette's stride, alpha included

#define PNG_ADAM7_PASSES      7              // fixed by the format

/*--------------------------------------------------------------------------*/
/* zlib and DEFLATE constants (RFC 1950 section 2.2, RFC 1951 section 3.2). */
/*--------------------------------------------------------------------------*/

#define PNG_ZLIB_METHOD      8               // CM in the zlib header: 8 is DEFLATE, the only method PNG allows
#define PNG_ZLIB_MAX_CINFO   7               // CINFO above 7 (a window over 32 KiB) is invalid
#define PNG_ZLIB_FDICT      0x20u            // FLG bit: a preset dictionary follows; PNG forbids it
#define PNG_ADLER_MOD       65521u           // Adler-32 modulus: the largest prime below 65536
#define PNG_ADLER_NMAX      5552             // most bytes summed before the Adler sums must be reduced

#define PNG_MAXBITS         15               // longest Huffman code DEFLATE allows
#define PNG_MAXLCODES       286              // literal/length codes a dynamic block may define
#define PNG_MAXDCODES       30               // distance codes a dynamic block may define
#define PNG_MAXCODES        (PNG_MAXLCODES + PNG_MAXDCODES)   // lengths read for one dynamic block
#define PNG_FIXLCODES       288              // literal/length codes in the fixed table
#define PNG_CLCODES         19               // code-length codes in a dynamic block's header
#define PNG_END_OF_BLOCK    256              // the literal/length symbol that ends a block

/*--------------------------------------------------------------------------*/
/* The signature (every byte of it tests a different transfer fault).      */
/*--------------------------------------------------------------------------*/

static const unsigned char PNG_arrSignature[PNG_SIGNATURE_SIZE] =       // 89 50 4E 47 0D 0A 1A 0A
{
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A
};

/*--------------------------------------------------------------------------*/
/* SUB-BYTE SAMPLE SCALING, indexed by bit depth.  A greyscale sample       */
/* narrower than a byte is widened by REPLICATION, not division: 0x11 is    */
/* 0001 0001, 0x55 is 01010101, 0xFF is 11111111, so value times multiplier */
/* copies the value into every field of the byte (a 4-bit 15 becomes 255,   */
/* not 240).  The zero entries are unreachable: depths 3, 5, 6, 7 do not    */
/* exist and IHDR validation refuses them.  Palette indices are NEVER       */
/* scaled - an index names an entry, it is not a light level.              */
/*--------------------------------------------------------------------------*/

static const unsigned char PNG_arrDepthScale[9] =                        // by depth 0..8
{
    0, 0xFF, 0x55, 0, 0x11, 0, 0, 0, 0x01
};

/*--------------------------------------------------------------------------*/
/* ADAM7: pass p takes the pixels at x = Xorig[p] + i * Xspacing[p] and     */
/* y = Yorig[p] + j * Yspacing[p] - seven complete sub-images, each         */
/* filtered and packed on its own.  A pass whose width or height is zero is */
/* ABSENT from the stream entirely, not even a filter byte.                */
/*--------------------------------------------------------------------------*/

static const int PNG_arrAdam7Xorig[PNG_ADAM7_PASSES]    = { 0, 4, 0, 2, 0, 1, 0 };   // first column of each pass
static const int PNG_arrAdam7Yorig[PNG_ADAM7_PASSES]    = { 0, 0, 4, 0, 2, 0, 1 };   // first row of each pass
static const int PNG_arrAdam7Xspacing[PNG_ADAM7_PASSES] = { 8, 8, 4, 4, 2, 2, 1 };   // column step of each pass
static const int PNG_arrAdam7Yspacing[PNG_ADAM7_PASSES] = { 8, 8, 8, 4, 4, 2, 2 };   // row step of each pass

/*--------------------------------------------------------------------------*/
/* DEFLATE's length and distance tables (RFC 1951 section 3.2.5): the base  */
/* each symbol stands for and how many extra bits pick the exact value.     */
/*--------------------------------------------------------------------------*/

static const short PNG_arrLenBase[29] =                    // base length for symbols 257..285
{
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};

static const short PNG_arrLenExtra[29] =                   // extra bits after symbols 257..285
{
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};

static const short PNG_arrDistBase[30] =                   // base distance for symbols 0..29
{
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
    8193, 12289, 16385, 24577
};

static const short PNG_arrDistExtra[30] =                  // extra bits after distance symbols 0..29
{
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

static const short PNG_arrCodeLenOrder[PNG_CLCODES] =      // order the code-length code lengths are sent in
{
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
};

/*--------------------------------------------------------------------------*/
/* The CRC-32 table, built on first use (reflected, polynomial 0xEDB88320). */
/*--------------------------------------------------------------------------*/

static uint32_t PNG_arrCrcTable[256];        // CRC of every byte value, filled by PNG_CrcInit
static int      PNG_bCrcReady = FALSE;       // TRUE once PNG_arrCrcTable is filled

/*--------------------------------------------------------------------------*/
/* PNG_Header:                                                              */
/*                                                                          */
/* Everything IHDR says, plus the three values derived from it that every   */
/* later stage needs (the C# PngHeader, field for field).                   */
/*--------------------------------------------------------------------------*/

typedef struct
{
    int PNGH_iWidth;                         // pixels across, at least 1
    int PNGH_iHeight;                        // pixel rows, at least 1
    int PNGH_iBitDepth;                      // 1, 2, 4, 8 or 16 - bits per SAMPLE
    int PNGH_iColorType;                     // 0, 2, 3, 4 or 6
    int PNGH_iInterlace;                     // 0 none, 1 Adam7
    int PNGH_iSamplesPerPixel;               // 1, 2, 3 or 4 in the FILE (a palette index is 1)
    int PNGH_bIsPalettised;                  // colour type 3: samples are palette indices
    int PNGH_bHasAlpha;                      // colour type 4 or 6: an alpha SAMPLE per pixel
} PNG_Header;

/*--------------------------------------------------------------------------*/
/* PNG_InflateState / PNG_Huffman: the inflater's cursor and a canonical    */
/* Huffman code (see the inflate stage below).                              */
/*--------------------------------------------------------------------------*/

typedef struct
{
    const unsigned char *PINF_pIn;           // the DEFLATE data (after the two zlib header bytes)
    size_t               PINF_uInLen;        // bytes available at PINF_pIn
    size_t               PINF_uInPos;        // next byte not yet loaded into the bit buffer
    uint32_t             PINF_uBitBuf;       // loaded bits not yet consumed, the next one at bit 0
    int                  PINF_iBitCount;     // how many bits PINF_uBitBuf holds (0..23)
    unsigned char       *PINF_pOut;          // where decompressed bytes go
    size_t               PINF_uOutLen;       // exact bytes expected; writing past it is refused
    size_t               PINF_uOutPos;       // bytes written so far
} PNG_InflateState;

typedef struct
{
    short PHUF_arrCount[PNG_MAXBITS + 1];    // codes of each length; [0] counts symbols with no code
    short PHUF_arrSymbol[PNG_FIXLCODES];     // symbols ordered by code (length first, then value)
} PNG_Huffman;

/*--------------------------------------------------------------------------*/
/* Checksums and byte order.                                                */
/*--------------------------------------------------------------------------*/

/*--------------------------------------------------------------------------*/
/* PNG_CrcInit:                                                             */
/*                                                                          */
/* Fills PNG_arrCrcTable with the CRC-32 of every byte value.  Called once, */
/* on first use.                                                            */
/*                                                                          */
/* Arguments:                                                               */
/*     None.                                                                */
/*                                                                          */
/* Returns:                                                                 */
/*     void : fills the table and sets PNG_bCrcReady.                       */
/*--------------------------------------------------------------------------*/

static void PNG_CrcInit(void)
{
    uint32_t uCrc;                           // the running remainder for one byte value
    int      n;
    int      k;

    for (n = 0; n < 256; n++)
    {   /* One byte value per iteration: divide it through the polynomial. */
        uCrc = (uint32_t)n;

        for (k = 0; k < 8; k++)
        {   /* One bit per iteration, lowest first (the reflected form). */
            if ((uCrc & 1u) != 0)
            {   /* Low bit set: shift and fold in the polynomial. */
                uCrc = 0xEDB88320u ^ (uCrc >> 1);
            }
            else
            {   /* Low bit clear: shift only. */
                uCrc = uCrc >> 1;
            }
        }

        PNG_arrCrcTable[n] = uCrc;
    }

    PNG_bCrcReady = TRUE;
}

/*--------------------------------------------------------------------------*/
/* PNG_Crc32:                                                               */
/*                                                                          */
/* The CRC-32 of a byte run.  A chunk's CRC covers its TYPE and DATA, never */
/* its length, so the caller passes the span starting at the type.          */
/*                                                                          */
/* Arguments:                                                               */
/*     pData : the bytes.                                                   */
/*     uLen  : how many.                                                    */
/*                                                                          */
/* Returns:                                                                 */
/*     uint32_t : the CRC, ready to compare with a stored one.              */
/*--------------------------------------------------------------------------*/

static uint32_t PNG_Crc32(const unsigned char *pData, size_t uLen)
{
    uint32_t uCrc;                           // the running CRC, inverted while it runs
    size_t   i;

    if (PNG_bCrcReady == FALSE)
    {   /* First CRC of the process: build the table. */
        PNG_CrcInit();
    }

    /* Start at all ones, feed every byte through the table. */
    uCrc = 0xFFFFFFFFu;

    for (i = 0; i < uLen; i++)
    {   /* One byte per iteration. */
        uCrc = PNG_arrCrcTable[(uCrc ^ pData[i]) & 0xFFu] ^ (uCrc >> 8);
    }

    /* The final inversion gives the value the file stores. */
    return(uCrc ^ 0xFFFFFFFFu);
}

/*--------------------------------------------------------------------------*/
/* PNG_Adler32:                                                             */
/*                                                                          */
/* The Adler-32 of a byte run (RFC 1950 section 8), reducing the two sums   */
/* once per PNG_ADLER_NMAX bytes - the most that can be summed before the   */
/* second sum could overflow 32 bits.                                       */
/*                                                                          */
/* Arguments:                                                               */
/*     pData : the bytes (the whole decompressed stream).                   */
/*     uLen  : how many.                                                    */
/*                                                                          */
/* Returns:                                                                 */
/*     uint32_t : second sum in the high 16 bits, first in the low 16.      */
/*--------------------------------------------------------------------------*/

static uint32_t PNG_Adler32(const unsigned char *pData, size_t uLen)
{
    uint32_t uA;                             // sum of the bytes, plus one
    uint32_t uB;                             // sum of the successive uA values
    size_t   uRun;                           // bytes summed before the next reduction
    size_t   i;

    uA = 1;
    uB = 0;

    while (uLen > 0)
    {   /* One run of at most PNG_ADLER_NMAX bytes per iteration. */
        if (uLen < (size_t)PNG_ADLER_NMAX)
        {   /* The tail. */
            uRun = uLen;
        }
        else
        {   /* A full run. */
            uRun = (size_t)PNG_ADLER_NMAX;
        }

        uLen -= uRun;

        for (i = 0; i < uRun; i++)
        {   /* One byte per iteration, both sums advanced. */
            uA += pData[i];
            uB += uA;
        }

        /* Reduce both sums before the next run can overflow them. */
        pData += uRun;
        uA %= PNG_ADLER_MOD;
        uB %= PNG_ADLER_MOD;
    }

    /* The checksum as RFC 1950 stores it. */
    return((uB << 16) | uA);
}

/*--------------------------------------------------------------------------*/
/* PNG_ReadU32:                                                             */
/*                                                                          */
/* Reads a four-byte big-endian value, the order of every PNG integer.      */
/*                                                                          */
/* Arguments:                                                               */
/*     p : the first (most significant) byte.                               */
/*                                                                          */
/* Returns:                                                                 */
/*     uint32_t : the value.                                                */
/*--------------------------------------------------------------------------*/

static uint32_t PNG_ReadU32(const unsigned char *p)
{
    /* Most significant byte first. */
    return(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3]);
}

/*--------------------------------------------------------------------------*/
/* PNG_TypeToText:                                                          */
/*                                                                          */
/* Renders a packed chunk type as four characters for a log line; a byte   */
/* that is not printable ASCII becomes '.', so a corrupt type cannot put    */
/* control characters into the log.                                         */
/*                                                                          */
/* Arguments:                                                               */
/*     uType : the packed type.                                             */
/*     sOut  : a caller buffer of at least 5 bytes; receives the text.      */
/*                                                                          */
/* Returns:                                                                 */
/*     const char * : sOut, for use straight in a format argument.          */
/*--------------------------------------------------------------------------*/

static const char *PNG_TypeToText(uint32_t uType, char *sOut)
{
    int iByte;                               // one byte of the type
    int i;

    for (i = 0; i < 4; i++)
    {   /* One character per iteration, most significant byte first. */
        iByte = (int)((uType >> (24 - (i * 8))) & 0xFFu);

        if ((iByte < 0x20) || (iByte > 0x7E))
        {   /* Not printable: a placeholder. */
            sOut[i] = '.';
        }
        else
        {   /* An ordinary character. */
            sOut[i] = (char)iByte;
        }
    }

    sOut[4] = '\0';

    /* The same buffer, filled. */
    return(sOut);
}

/*--------------------------------------------------------------------------*/
/* The DEFLATE inflater (RFC 1951) - fbMorden's own, the one stage not      */
/* ported (see the file header).                                            */
/*--------------------------------------------------------------------------*/

/*--------------------------------------------------------------------------*/
/* PNG_GetBits:                                                             */
/*                                                                          */
/* Takes the next iNeed bits of the stream, least significant first (the   */
/* order of every DEFLATE field except Huffman codes).  Bytes are loaded    */
/* only as needed, so fewer than eight bits stay buffered after any call.   */
/*                                                                          */
/* Arguments:                                                               */
/*     pState : the inflater.                                               */
/*     iNeed  : bits wanted, 0 to 16.                                       */
/*     puOut  : receives them (the first bit at bit 0).                     */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE when the stream ends first (logged).       */
/*--------------------------------------------------------------------------*/

static int PNG_GetBits(PNG_InflateState *pState, int iNeed, uint32_t *puOut)
{
    while (pState->PINF_iBitCount < iNeed)
    {   /* Not enough bits buffered: load the next byte above the ones held. */
        if (pState->PINF_uInPos >= pState->PINF_uInLen)
        {   /* The compressed data stops mid-field: the file is truncated. */
            LOG_Error("PNG: IDAT: the compressed data ends early");
            return(FAILURE);
        }

        pState->PINF_uBitBuf   |= (uint32_t)pState->PINF_pIn[pState->PINF_uInPos] << pState->PINF_iBitCount;
        pState->PINF_uInPos    += 1;
        pState->PINF_iBitCount += 8;
    }

    /* Hand back the low iNeed bits and drop them from the buffer. */
    *puOut = pState->PINF_uBitBuf & ((1u << iNeed) - 1u);

    pState->PINF_uBitBuf   >>= iNeed;
    pState->PINF_iBitCount -= iNeed;

    /* The field was read. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* PNG_PutByte:                                                             */
/*                                                                          */
/* Appends one decompressed byte, refusing to write past the size the       */
/* header promised - which is what makes "more data than the image" a       */
/* refusal instead of an overflow (the inflate cap of the original).        */
/*                                                                          */
/* Arguments:                                                               */
/*     pState : the inflater.                                               */
/*     ucByte : the byte.                                                   */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged) when the output is already full.  */
/*--------------------------------------------------------------------------*/

static int PNG_PutByte(PNG_InflateState *pState, unsigned char ucByte)
{
    if (pState->PINF_uOutPos >= pState->PINF_uOutLen)
    {   /* The image is complete: the stream carries too much. */
        LOG_Error("PNG: IDAT: the data is longer than the image header allows");
        return(FAILURE);
    }

    pState->PINF_pOut[pState->PINF_uOutPos] = ucByte;
    pState->PINF_uOutPos += 1;

    /* The byte was stored. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* PNG_InflateStored:                                                       */
/*                                                                          */
/* Copies one stored block: the rest of the current byte is skipped, then a */
/* little-endian length and its ones' complement, then that many bytes      */
/* (RFC 1951 section 3.2.4).                                                */
/*                                                                          */
/* Arguments:                                                               */
/*     pState : the inflater, just past the block's three header bits.      */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged).                                  */
/*--------------------------------------------------------------------------*/

static int PNG_InflateStored(PNG_InflateState *pState)
{
    const unsigned char *pIn;                // the input
    size_t               uLen;               // the block's byte count
    size_t               uNotLen;            // its stored ones' complement

    /* A stored block starts on a byte boundary: the buffered bits are the */
    /* unused rest of the header's byte, and are dropped.                  */
    pState->PINF_uBitBuf   = 0;
    pState->PINF_iBitCount = 0;
    pIn                    = pState->PINF_pIn;

    if ((pState->PINF_uInLen - pState->PINF_uInPos) < 4)
    {   /* No room for LEN and NLEN. */
        LOG_Error("PNG: IDAT: a stored block's header is truncated");
        return(FAILURE);
    }

    uLen    = (size_t)pIn[pState->PINF_uInPos]     | ((size_t)pIn[pState->PINF_uInPos + 1] << 8);
    uNotLen = (size_t)pIn[pState->PINF_uInPos + 2] | ((size_t)pIn[pState->PINF_uInPos + 3] << 8);
    pState->PINF_uInPos += 4;

    if (uLen != ((~uNotLen) & 0xFFFFu))
    {   /* LEN and NLEN disagree. */
        LOG_Error("PNG: IDAT: a stored block's length check failed");
        return(FAILURE);
    }

    if ((pState->PINF_uInLen - pState->PINF_uInPos) < uLen)
    {   /* More bytes claimed than the stream holds. */
        LOG_Error("PNG: IDAT: a stored block is truncated");
        return(FAILURE);
    }

    if ((pState->PINF_uOutLen - pState->PINF_uOutPos) < uLen)
    {   /* The block would overfill the image. */
        LOG_Error("PNG: IDAT: the data is longer than the image header allows");
        return(FAILURE);
    }

    /* The bytes are the data itself. */
    memcpy(pState->PINF_pOut + pState->PINF_uOutPos, pIn + pState->PINF_uInPos, uLen);
    pState->PINF_uOutPos += uLen;
    pState->PINF_uInPos  += uLen;

    /* The block was copied whole. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* PNG_BuildHuffman:                                                        */
/*                                                                          */
/* Builds a canonical Huffman code from one code length per symbol (0 = no  */
/* code): the count at each length and the symbols in code order, which is  */
/* all a canonical code needs (RFC 1951 section 3.2.2).  Reports whether    */
/* the lengths are over-subscribed (always invalid) or incomplete (invalid  */
/* except in the one case the caller tolerates).                            */
/*                                                                          */
/* Arguments:                                                               */
/*     pHuff    : the code to fill.                                         */
/*     pLengths : one code length (0..15) per symbol.                       */
/*     iSymbols : how many symbols (at most PNG_FIXLCODES).                 */
/*                                                                          */
/* Returns:                                                                 */
/*     int : 0 complete (or no codes), > 0 unused codes left, < 0 over-     */
/*           subscribed.                                                    */
/*--------------------------------------------------------------------------*/

static int PNG_BuildHuffman(PNG_Huffman *pHuff, const short *pLengths, int iSymbols)
{
    short arrOffsets[PNG_MAXBITS + 1];       // where each length's symbols start
    int   iLeft;                             // codes still unassigned at the current length
    int   iSymbol;
    int   iLen;

    for (iLen = 0; iLen <= PNG_MAXBITS; iLen++)
    {   /* One length per iteration: start every count at zero. */
        pHuff->PHUF_arrCount[iLen] = 0;
    }

    for (iSymbol = 0; iSymbol < iSymbols; iSymbol++)
    {   /* One symbol per iteration: tally its length. */
        pHuff->PHUF_arrCount[pLengths[iSymbol]] += 1;
    }

    if (pHuff->PHUF_arrCount[0] == iSymbols)
    {   /* No symbol has a code; usable or not is the caller's question. */
        return(0);
    }

    /* Each length doubles the codes available; each code used takes one. */
    iLeft = 1;

    for (iLen = 1; iLen <= PNG_MAXBITS; iLen++)
    {   /* One length per iteration. */
        iLeft <<= 1;
        iLeft -= pHuff->PHUF_arrCount[iLen];

        if (iLeft < 0)
        {   /* More codes than can exist. */
            return(iLeft);
        }
    }

    /* Where each length's run starts in the ordered list. */
    arrOffsets[1] = 0;

    for (iLen = 1; iLen < PNG_MAXBITS; iLen++)
    {   /* One length per iteration. */
        arrOffsets[iLen + 1] = (short)(arrOffsets[iLen] + pHuff->PHUF_arrCount[iLen]);
    }

    for (iSymbol = 0; iSymbol < iSymbols; iSymbol++)
    {   /* One symbol per iteration; a symbol with no code is not listed. */
        if (pLengths[iSymbol] != 0)
        {   /* Place it at the next slot for its length. */
            pHuff->PHUF_arrSymbol[arrOffsets[pLengths[iSymbol]]] = (short)iSymbol;
            arrOffsets[pLengths[iSymbol]] += 1;
        }
    }

    /* 0 if every code is used, otherwise how many are left over. */
    return(iLeft);
}

/*--------------------------------------------------------------------------*/
/* PNG_DecodeSymbol:                                                        */
/*                                                                          */
/* Reads one Huffman-coded symbol, a bit at a time from the top (Huffman    */
/* codes are packed most significant bit first).  At each length the codes  */
/* of that length are the numbers first .. first + count - 1, so a code in  */
/* that range is a symbol, found by its place in the ordered list.          */
/*                                                                          */
/* Arguments:                                                               */
/*     pState   : the inflater.                                             */
/*     pHuff    : the code.                                                 */
/*     piSymbol : receives the symbol.                                      */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged).                                  */
/*--------------------------------------------------------------------------*/

static int PNG_DecodeSymbol(PNG_InflateState *pState, const PNG_Huffman *pHuff, int *piSymbol)
{
    int      iCode;                          // the code bits read so far
    int      iFirst;                         // the first code of the current length
    int      iIndex;                         // where the current length's symbols start
    int      iCount;                         // codes of the current length
    uint32_t uBit;                           // the next bit of the code
    int      iLen;

    iCode  = 0;
    iFirst = 0;
    iIndex = 0;

    for (iLen = 1; iLen <= PNG_MAXBITS; iLen++)
    {   /* One code bit per iteration: extend the code and test this length. */
        if (PNG_GetBits(pState, 1, &uBit) != SUCCESS)
        {   /* Truncated (logged). */
            return(FAILURE);
        }

        iCode |= (int)uBit;
        iCount = pHuff->PHUF_arrCount[iLen];

        if ((iCode - iCount) < iFirst)
        {   /* In this length's range: complete. */
            *piSymbol = pHuff->PHUF_arrSymbol[iIndex + (iCode - iFirst)];
            return(SUCCESS);
        }

        /* Step past this length's codes, make room for the next bit. */
        iIndex += iCount;
        iFirst += iCount;
        iFirst <<= 1;
        iCode  <<= 1;
    }

    /* Fifteen bits matched nothing. */
    LOG_Error("PNG: IDAT: the compressed data holds an invalid code");
    return(FAILURE);
}

/*--------------------------------------------------------------------------*/
/* PNG_InflateCodes:                                                        */
/*                                                                          */
/* Decodes a Huffman block's body to its end-of-block symbol: a literal is  */
/* one byte; a length and a distance copy that many bytes from that far     */
/* back, a byte at a time so an overlapping copy repeats what it has just   */
/* written (RFC 1951 section 3.2.5).                                        */
/*                                                                          */
/* Arguments:                                                               */
/*     pState : the inflater.                                               */
/*     pLen   : the literal/length code.                                    */
/*     pDist  : the distance code.                                          */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS at the end of the block, or FAILURE (logged).          */
/*--------------------------------------------------------------------------*/

static int PNG_InflateCodes(PNG_InflateState *pState, const PNG_Huffman *pLen,
                            const PNG_Huffman *pDist)
{
    int      iSymbol;                        // the symbol just decoded
    size_t   uLength;                        // bytes a copy writes
    size_t   uDistance;                      // how far back it reads
    uint32_t uExtra;                         // extra bits after a symbol
    size_t   i;

    for (;;)
    {   /* One symbol per iteration: a literal, a copy, or the end. */
        if (PNG_DecodeSymbol(pState, pLen, &iSymbol) != SUCCESS)
        {   /* Truncated or invalid (logged). */
            return(FAILURE);
        }

        if (iSymbol < PNG_END_OF_BLOCK)
        {   /* A literal byte. */
            if (PNG_PutByte(pState, (unsigned char)iSymbol) != SUCCESS)
            {   /* Too much data (logged). */
                return(FAILURE);
            }
        }
        else if (iSymbol == PNG_END_OF_BLOCK)
        {   /* The block is finished. */
            return(SUCCESS);
        }
        else
        {   /* A length, then a distance, then the copy. */
            iSymbol -= (PNG_END_OF_BLOCK + 1);

            if (iSymbol >= 29)
            {   /* 286 and 287 are reserved. */
                LOG_Error("PNG: IDAT: the compressed data holds an invalid length code");
                return(FAILURE);
            }

            if (PNG_GetBits(pState, PNG_arrLenExtra[iSymbol], &uExtra) != SUCCESS)
            {   /* Truncated (logged). */
                return(FAILURE);
            }

            uLength = (size_t)PNG_arrLenBase[iSymbol] + (size_t)uExtra;

            if (PNG_DecodeSymbol(pState, pDist, &iSymbol) != SUCCESS)
            {   /* Truncated or invalid (logged). */
                return(FAILURE);
            }

            if (iSymbol >= PNG_MAXDCODES)
            {   /* 30 and 31 are reserved. */
                LOG_Error("PNG: IDAT: the compressed data holds an invalid distance code");
                return(FAILURE);
            }

            if (PNG_GetBits(pState, PNG_arrDistExtra[iSymbol], &uExtra) != SUCCESS)
            {   /* Truncated (logged). */
                return(FAILURE);
            }

            uDistance = (size_t)PNG_arrDistBase[iSymbol] + (size_t)uExtra;

            if (uDistance > pState->PINF_uOutPos)
            {   /* Would read from before the first byte. */
                LOG_Error("PNG: IDAT: the compressed data refers to data before its start");
                return(FAILURE);
            }

            for (i = 0; i < uLength; i++)
            {   /* One byte of the copy per iteration, forwards. */
                if (PNG_PutByte(pState, pState->PINF_pOut[pState->PINF_uOutPos - uDistance]) != SUCCESS)
                {   /* Too much data (logged). */
                    return(FAILURE);
                }
            }
        }
    }
}

/*--------------------------------------------------------------------------*/
/* PNG_InflateFixed:                                                        */
/*                                                                          */
/* Decodes a block with DEFLATE's built-in codes (RFC 1951 section 3.2.6):  */
/* literal/length 0-143 8 bits, 144-255 9, 256-279 7, 280-287 8; every      */
/* distance 5 bits.  The tables are rebuilt per block - a few hundred steps */
/* - rather than kept as state.                                             */
/*                                                                          */
/* Arguments:                                                               */
/*     pState : the inflater, past the block header.                        */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged).                                  */
/*--------------------------------------------------------------------------*/

static int PNG_InflateFixed(PNG_InflateState *pState)
{
    PNG_Huffman huffLen;                     // the fixed literal/length code
    PNG_Huffman huffDist;                    // the fixed distance code
    short       arrLengths[PNG_FIXLCODES];   // code lengths from the fixed rule
    int         iSymbol;

    for (iSymbol = 0; iSymbol < PNG_FIXLCODES; iSymbol++)
    {   /* One literal/length symbol per iteration. */
        if (iSymbol < 144)
        {   /* 0..143. */
            arrLengths[iSymbol] = 8;
        }
        else if (iSymbol < 256)
        {   /* 144..255. */
            arrLengths[iSymbol] = 9;
        }
        else if (iSymbol < 280)
        {   /* 256..279. */
            arrLengths[iSymbol] = 7;
        }
        else
        {   /* 280..287. */
            arrLengths[iSymbol] = 8;
        }
    }

    /* Complete by construction. */
    PNG_BuildHuffman(&huffLen, arrLengths, PNG_FIXLCODES);

    for (iSymbol = 0; iSymbol < PNG_MAXDCODES; iSymbol++)
    {   /* One distance symbol per iteration. */
        arrLengths[iSymbol] = 5;
    }

    /* Thirty 5-bit codes leave two unused: the specification's own shape. */
    PNG_BuildHuffman(&huffDist, arrLengths, PNG_MAXDCODES);

    /* The body. */
    return(PNG_InflateCodes(pState, &huffLen, &huffDist));
}

/*--------------------------------------------------------------------------*/
/* PNG_InflateDynamic:                                                      */
/*                                                                          */
/* Decodes a block carrying its own codes (RFC 1951 section 3.2.7): the     */
/* code-length code's lengths (3 bits each, in a fixed order), then the     */
/* literal/length and distance lengths through it, with 16/17/18 as run     */
/* repeats.  Every count and repeat is checked before use.  An incomplete   */
/* code is refused except one symbol of length 1, which the specification   */
/* allows so a block with a single distance can say so.                     */
/*                                                                          */
/* Arguments:                                                               */
/*     pState : the inflater, past the block header.                        */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged).                                  */
/*--------------------------------------------------------------------------*/

static int PNG_InflateDynamic(PNG_InflateState *pState)
{
    PNG_Huffman huffLen;                     // the block's literal/length code
    PNG_Huffman huffDist;                    // the block's distance code
    short       arrLengths[PNG_MAXCODES];    // literal/length lengths, then distance lengths
    int         iLitCodes;                   // HLIT + 257
    int         iDistCodes;                  // HDIST + 1
    int         iLenCodes;                   // HCLEN + 4
    int         iIndex;                      // next length to fill
    int         iSymbol;                     // a decoded code-length symbol
    int         iRepeat;                     // how many times a repeat writes its length
    short       sRepeatLen;                  // the length a repeat writes
    int         iErr;                        // PNG_BuildHuffman's result
    uint32_t    uBits;                       // a fixed-width header field

    /* The three counts. */
    if (PNG_GetBits(pState, 5, &uBits) != SUCCESS)
    {   /* Truncated (logged). */
        return(FAILURE);
    }

    iLitCodes = (int)uBits + 257;

    if (PNG_GetBits(pState, 5, &uBits) != SUCCESS)
    {   /* Truncated (logged). */
        return(FAILURE);
    }

    iDistCodes = (int)uBits + 1;

    if (PNG_GetBits(pState, 4, &uBits) != SUCCESS)
    {   /* Truncated (logged). */
        return(FAILURE);
    }

    iLenCodes = (int)uBits + 4;

    if ((iLitCodes > PNG_MAXLCODES) || (iDistCodes > PNG_MAXDCODES))
    {   /* More codes than DEFLATE has symbols. */
        LOG_Error("PNG: IDAT: a compressed block's header has invalid code counts");
        return(FAILURE);
    }

    for (iIndex = 0; iIndex < PNG_CLCODES; iIndex++)
    {   /* One code-length symbol per iteration: those not sent are zero. */
        arrLengths[iIndex] = 0;
    }

    for (iIndex = 0; iIndex < iLenCodes; iIndex++)
    {   /* One sent length per iteration, stored at its symbol's place. */
        if (PNG_GetBits(pState, 3, &uBits) != SUCCESS)
        {   /* Truncated (logged). */
            return(FAILURE);
        }

        arrLengths[PNG_arrCodeLenOrder[iIndex]] = (short)uBits;
    }

    /* This small code must be complete: every length after depends on it. */
    iErr = PNG_BuildHuffman(&huffLen, arrLengths, PNG_CLCODES);

    if (iErr != 0)
    {   /* Over- or under-subscribed. */
        LOG_Error("PNG: IDAT: a compressed block's code-length code is invalid");
        return(FAILURE);
    }

    iIndex = 0;

    while (iIndex < (iLitCodes + iDistCodes))
    {   /* One code-length symbol per iteration: a length, or a repeat. */
        if (PNG_DecodeSymbol(pState, &huffLen, &iSymbol) != SUCCESS)
        {   /* Truncated or invalid (logged). */
            return(FAILURE);
        }

        if (iSymbol < 16)
        {   /* 0..15: the length itself. */
            arrLengths[iIndex] = (short)iSymbol;
            iIndex += 1;
            continue;
        }

        /* 16, 17, 18: a run of one length. */
        sRepeatLen = 0;

        if (iSymbol == 16)
        {   /* Repeat the previous length 3..6 times. */
            if (iIndex == 0)
            {   /* Nothing before it. */
                LOG_Error("PNG: IDAT: a compressed block repeats a length never sent");
                return(FAILURE);
            }

            sRepeatLen = arrLengths[iIndex - 1];

            if (PNG_GetBits(pState, 2, &uBits) != SUCCESS)
            {   /* Truncated (logged). */
                return(FAILURE);
            }

            iRepeat = 3 + (int)uBits;
        }
        else if (iSymbol == 17)
        {   /* 3..10 zeros. */
            if (PNG_GetBits(pState, 3, &uBits) != SUCCESS)
            {   /* Truncated (logged). */
                return(FAILURE);
            }

            iRepeat = 3 + (int)uBits;
        }
        else
        {   /* 11..138 zeros. */
            if (PNG_GetBits(pState, 7, &uBits) != SUCCESS)
            {   /* Truncated (logged). */
                return(FAILURE);
            }

            iRepeat = 11 + (int)uBits;
        }

        if ((iIndex + iRepeat) > (iLitCodes + iDistCodes))
        {   /* The run overruns the announced count. */
            LOG_Error("PNG: IDAT: a compressed block's code lengths overrun their count");
            return(FAILURE);
        }

        while (iRepeat > 0)
        {   /* One repeated length per iteration. */
            arrLengths[iIndex] = sRepeatLen;
            iIndex  += 1;
            iRepeat -= 1;
        }
    }

    if (arrLengths[PNG_END_OF_BLOCK] == 0)
    {   /* A block that could never end. */
        LOG_Error("PNG: IDAT: a compressed block has no end-of-block code");
        return(FAILURE);
    }

    /* The literal/length code: complete, or the one allowed incomplete shape. */
    iErr = PNG_BuildHuffman(&huffLen, arrLengths, iLitCodes);

    if ((iErr < 0) ||
        ((iErr > 0) && (iLitCodes != (huffLen.PHUF_arrCount[0] + huffLen.PHUF_arrCount[1]))))
    {   /* Invalid. */
        LOG_Error("PNG: IDAT: a compressed block's literal/length code is invalid");
        return(FAILURE);
    }

    /* The distance code, same rule. */
    iErr = PNG_BuildHuffman(&huffDist, arrLengths + iLitCodes, iDistCodes);

    if ((iErr < 0) ||
        ((iErr > 0) && (iDistCodes != (huffDist.PHUF_arrCount[0] + huffDist.PHUF_arrCount[1]))))
    {   /* Invalid. */
        LOG_Error("PNG: IDAT: a compressed block's distance code is invalid");
        return(FAILURE);
    }

    /* The body. */
    return(PNG_InflateCodes(pState, &huffLen, &huffDist));
}

/*--------------------------------------------------------------------------*/
/* PNG_ZlibDecompress:                                                      */
/*                                                                          */
/* The zlib wrapper (RFC 1950): checks the two header bytes (DEFLATE, a     */
/* window of at most 32 KiB, the mod-31 check, no preset dictionary), runs  */
/* the block loop into EXACTLY uOutLen bytes - more is refused as it        */
/* happens, fewer after - and checks the Adler-32.  Bytes after the         */
/* Adler-32 are ignored.  This is the strict form of the original's         */
/* inflate cap: a PNG decoder knows exactly how many bytes the stream must  */
/* make, so any other count is a malformed file.                            */
/*                                                                          */
/* Arguments:                                                               */
/*     pIn     : the zlib stream (every IDAT body, joined).                 */
/*     uInLen  : its length.                                                */
/*     pOut    : where the scanlines go.                                    */
/*     uOutLen : exactly how many bytes they take.                          */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS with pOut full, or FAILURE (logged).                   */
/*--------------------------------------------------------------------------*/

static int PNG_ZlibDecompress(const unsigned char *pIn, size_t uInLen,
                              unsigned char *pOut, size_t uOutLen)
{
    PNG_InflateState state;                  // the inflater's cursor
    uint32_t         uLast;                  // 1 on the final block
    uint32_t         uType;                  // the block's type
    int              iRc;                    // the block decoder's result

    if (uInLen < 6)
    {   /* Not even a header and a trailer. */
        LOG_Error("PNG: IDAT is too short to be a zlib stream");
        return(FAILURE);
    }

    if (((pIn[0] & 0x0Fu) != PNG_ZLIB_METHOD) || ((pIn[0] >> 4) > PNG_ZLIB_MAX_CINFO) ||
        (((((unsigned int)pIn[0] << 8) | (unsigned int)pIn[1]) % 31u) != 0) ||
        ((pIn[1] & PNG_ZLIB_FDICT) != 0))
    {   /* Not DEFLATE, an impossible window, a bad check, or a dictionary. */
        LOG_Error("PNG: IDAT does not start with a valid zlib header");
        return(FAILURE);
    }

    state.PINF_pIn       = pIn + 2;
    state.PINF_uInLen    = uInLen - 2;
    state.PINF_uInPos    = 0;
    state.PINF_uBitBuf   = 0;
    state.PINF_iBitCount = 0;
    state.PINF_pOut      = pOut;
    state.PINF_uOutLen   = uOutLen;
    state.PINF_uOutPos   = 0;

    do
    {   /* One block per iteration: the last-block bit and the type. */
        if ((PNG_GetBits(&state, 1, &uLast) != SUCCESS) ||
            (PNG_GetBits(&state, 2, &uType) != SUCCESS))
        {   /* Truncated (logged). */
            return(FAILURE);
        }

        if (uType == 0)
        {   /* Stored. */
            iRc = PNG_InflateStored(&state);
        }
        else if (uType == 1)
        {   /* Fixed codes. */
            iRc = PNG_InflateFixed(&state);
        }
        else if (uType == 2)
        {   /* Dynamic codes. */
            iRc = PNG_InflateDynamic(&state);
        }
        else
        {   /* 3 is reserved. */
            LOG_Error("PNG: IDAT holds a reserved block type");
            return(FAILURE);
        }

        if (iRc != SUCCESS)
        {   /* The block failed (logged). */
            return(FAILURE);
        }
    } while (uLast == 0);

    if (state.PINF_uOutPos != uOutLen)
    {   /* Ended cleanly but short: at least one scanline is absent. */
        LOG_Error("PNG: IDAT inflated to %lu bytes but %lu are needed",
                  (unsigned long)state.PINF_uOutPos, (unsigned long)uOutLen);
        return(FAILURE);
    }

    /* The Adler-32 starts at the next whole byte (the buffered bits are the */
    /* unused rest of the last byte read).                                    */
    if ((state.PINF_uInLen - state.PINF_uInPos) < 4)
    {   /* No trailer. */
        LOG_Error("PNG: IDAT's Adler-32 is missing");
        return(FAILURE);
    }

    if (PNG_ReadU32(state.PINF_pIn + state.PINF_uInPos) != PNG_Adler32(pOut, uOutLen))
    {   /* The data is not what was compressed. */
        LOG_Error("PNG: IDAT's Adler-32 check failed");
        return(FAILURE);
    }

    /* Decompressed, complete and verified. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* The chunk layer (ported: PngCodec.cs's PNG_TryReadSignature,             */
/* PNG_TryParseIhdr, PNG_IsDepthValidForColorType, PNG_SamplesForColorType, */
/* PNG_TryGatherChunks and PNG_TryCheckDecodeScope).                        */
/*--------------------------------------------------------------------------*/

/*--------------------------------------------------------------------------*/
/* PNG_SamplesForColorType:                                                 */
/*                                                                          */
/* Samples per pixel IN THE FILE - not the decoded channel count: a         */
/* palettised pixel stores one sample (an index) and means three or four.   */
/*                                                                          */
/* Arguments:                                                               */
/*     iColorType : 0, 2, 3, 4 or 6.                                        */
/*                                                                          */
/* Returns:                                                                 */
/*     int : 1, 2, 3 or 4.                                                  */
/*--------------------------------------------------------------------------*/

static int PNG_SamplesForColorType(int iColorType)
{
    if (iColorType == PNG_COLOR_RGB)
    {   /* Red, green, blue. */
        return(3);
    }

    if (iColorType == PNG_COLOR_GRAY_ALPHA)
    {   /* Grey and alpha. */
        return(2);
    }

    if (iColorType == PNG_COLOR_RGBA)
    {   /* Red, green, blue, alpha. */
        return(4);
    }

    /* Greyscale and palette: one sample - a level, or an index. */
    return(1);
}

/*--------------------------------------------------------------------------*/
/* PNG_IsDepthValidForColorType:                                            */
/*                                                                          */
/* The depth / colour-type pairing table: grey any of 1, 2, 4, 8, 16;       */
/* palette 1, 2, 4, 8 (PLTE entries are 8-bit, so a 16-bit index indexes    */
/* nothing); the multi-channel types 8 or 16 (channels cannot share bits).  */
/*                                                                          */
/* Arguments:                                                               */
/*     iBitDepth  : 1, 2, 4, 8 or 16.                                       */
/*     iColorType : 0, 2, 3, 4 or 6.                                        */
/*                                                                          */
/* Returns:                                                                 */
/*     int : TRUE when legal.                                               */
/*--------------------------------------------------------------------------*/

static int PNG_IsDepthValidForColorType(int iBitDepth, int iColorType)
{
    if (iColorType == PNG_COLOR_GRAY)
    {   /* One channel can be packed as finely as you like. */
        return(TRUE);
    }

    if (iColorType == PNG_COLOR_PALETTE)
    {   /* Sub-byte indices, never 16. */
        return((iBitDepth == 1) || (iBitDepth == 2) || (iBitDepth == 4) || (iBitDepth == 8));
    }

    /* Two or more channels: a byte apiece at least. */
    return((iBitDepth == 8) || (iBitDepth == 16));
}

/*--------------------------------------------------------------------------*/
/* PNG_TryParseIhdr:                                                        */
/*                                                                          */
/* Turns IHDR's thirteen bytes into a validated header: no zero side, no    */
/* side over PNG_MAX_DIMENSION (fbMorden's memory cap - a panel image is a  */
/* few hundred pixels), a real depth and colour type that may be paired,    */
/* compression and filter method 0, interlace 0 or 1.                       */
/*                                                                          */
/* Arguments:                                                               */
/*     pIhdr : the 13 data bytes.                                           */
/*     pHdr  : receives the header.                                         */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged, naming the field).                */
/*--------------------------------------------------------------------------*/

static int PNG_TryParseIhdr(const unsigned char *pIhdr, PNG_Header *pHdr)
{
    uint32_t uWidth;                         // IHDR width
    uint32_t uHeight;                        // IHDR height
    int      iBitDepth;                      // bits per sample
    int      iColorType;                     // colour type
    int      iInterlace;                     // interlace method

    uWidth     = PNG_ReadU32(pIhdr);
    uHeight    = PNG_ReadU32(pIhdr + 4);
    iBitDepth  = pIhdr[8];
    iColorType = pIhdr[9];
    iInterlace = pIhdr[12];

    if ((uWidth == 0) || (uHeight == 0))
    {   /* Forbidden outright. */
        LOG_Error("PNG: IHDR declares %lux%lu", (unsigned long)uWidth, (unsigned long)uHeight);
        return(FAILURE);
    }

    if ((uWidth > (uint32_t)PNG_MAX_DIMENSION) || (uHeight > (uint32_t)PNG_MAX_DIMENSION))
    {   /* Beyond what this program will allocate. */
        LOG_Error("PNG: %lux%lu exceeds the maximum dimension (%d)",
                  (unsigned long)uWidth, (unsigned long)uHeight, PNG_MAX_DIMENSION);
        return(FAILURE);
    }

    if ((iBitDepth != 1) && (iBitDepth != 2) && (iBitDepth != 4) && (iBitDepth != 8) && (iBitDepth != 16))
    {   /* Only five depths exist. */
        LOG_Error("PNG: bit depth %d is not 1, 2, 4, 8 or 16", iBitDepth);
        return(FAILURE);
    }

    if ((iColorType != PNG_COLOR_GRAY) && (iColorType != PNG_COLOR_RGB) &&
        (iColorType != PNG_COLOR_PALETTE) && (iColorType != PNG_COLOR_GRAY_ALPHA) &&
        (iColorType != PNG_COLOR_RGBA))
    {   /* 1 and 5 are the gaps in the bit field. */
        LOG_Error("PNG: colour type %d is not 0, 2, 3, 4 or 6", iColorType);
        return(FAILURE);
    }

    if (PNG_IsDepthValidForColorType(iBitDepth, iColorType) == FALSE)
    {   /* Legal apart, illegal together. */
        LOG_Error("PNG: bit depth %d is not allowed with colour type %d", iBitDepth, iColorType);
        return(FAILURE);
    }

    if (pIhdr[10] != 0)
    {   /* Deflate is the only compression method. */
        LOG_Error("PNG: compression method %d is not 0", (int)pIhdr[10]);
        return(FAILURE);
    }

    if (pIhdr[11] != 0)
    {   /* The only filter METHOD (the per-row filter TYPES are separate). */
        LOG_Error("PNG: filter method %d is not 0", (int)pIhdr[11]);
        return(FAILURE);
    }

    if ((iInterlace != PNG_INTERLACE_NONE) && (iInterlace != PNG_INTERLACE_ADAM7))
    {   /* Only none and Adam7 exist. */
        LOG_Error("PNG: interlace method %d is not 0 or 1", iInterlace);
        return(FAILURE);
    }

    pHdr->PNGH_iWidth           = (int)uWidth;
    pHdr->PNGH_iHeight          = (int)uHeight;
    pHdr->PNGH_iBitDepth        = iBitDepth;
    pHdr->PNGH_iColorType       = iColorType;
    pHdr->PNGH_iInterlace       = iInterlace;
    pHdr->PNGH_iSamplesPerPixel = PNG_SamplesForColorType(iColorType);
    pHdr->PNGH_bIsPalettised    = (iColorType == PNG_COLOR_PALETTE);
    pHdr->PNGH_bHasAlpha        = ((iColorType == PNG_COLOR_GRAY_ALPHA) || (iColorType == PNG_COLOR_RGBA));

    /* Every field valid, the derived values filled in. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* PNG_TryReadChunkBody:                                                    */
/*                                                                          */
/* Checks that a chunk's data and CRC are inside the file and that the CRC  */
/* (over type and data, never the length) matches.                          */
/*                                                                          */
/* Arguments:                                                               */
/*     pData     : the file.                                                */
/*     uLen      : its length.                                              */
/*     uPos      : the chunk's first byte (its length field).               */
/*     uChunkLen : its data length.                                         */
/*     uType     : its type.                                                */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged).                                  */
/*--------------------------------------------------------------------------*/

static int PNG_TryReadChunkBody(const unsigned char *pData, size_t uLen, size_t uPos,
                                uint32_t uChunkLen, uint32_t uType)
{
    char     sType[5];                       // the type as text
    uint32_t uStored;                        // the CRC the file carries
    uint32_t uActual;                        // the CRC the data gives

    if ((size_t)uChunkLen > (uLen - uPos - 8))
    {   /* The chunk claims more data than the file holds. */
        LOG_Error("PNG: %s chunk claims %lu bytes but the file is shorter",
                  PNG_TypeToText(uType, sType), (unsigned long)uChunkLen);
        return(FAILURE);
    }

    if (((uLen - uPos - 8) - (size_t)uChunkLen) < 4)
    {   /* Data present, CRC missing. */
        LOG_Error("PNG: truncated before the %s chunk CRC", PNG_TypeToText(uType, sType));
        return(FAILURE);
    }

    uStored = PNG_ReadU32(pData + uPos + 8 + uChunkLen);
    uActual = PNG_Crc32(pData + uPos + 4, (size_t)uChunkLen + 4);

    if (uStored != uActual)
    {   /* The chunk is damaged. */
        LOG_Error("PNG: %s chunk CRC is %08lX but the data gives %08lX",
                  PNG_TypeToText(uType, sType), (unsigned long)uStored, (unsigned long)uActual);
        return(FAILURE);
    }

    /* Present and verified. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* PNG_TryGatherChunks:                                                     */
/*                                                                          */
/* Walks the chunk sequence and keeps what the decode needs: the header,   */
/* the PLTE and tRNS bodies (as pointers into the file - nothing is         */
/* copied), and every IDAT body JOINED into one buffer, because the IDAT    */
/* chunks are one zlib stream split at arbitrary points.  The rules, as     */
/* the original enforces them:                                              */
/*                                                                          */
/*     - the signature, then IHDR first and exactly once, 13 bytes;         */
/*     - IEND with no data ends the walk; a file without one is truncated;  */
/*     - IHDR, IEND, IDAT, PLTE and tRNS are CRC-checked;                   */
/*     - at most one PLTE and one tRNS; tRNS before any IDAT, and on a      */
/*       palettised image after PLTE (its length is per palette entry);     */
/*     - an ancillary chunk it does not use is skipped WITHOUT a CRC check  */
/*       (a damaged comment says nothing about the pixels);                 */
/*     - an unknown CRITICAL chunk is refused;                              */
/*     - at least one IDAT.                                                 */
/*                                                                          */
/* The walk is made twice: the first pass checks everything and sums the    */
/* IDAT lengths; the second, over a list now known sound, copies the IDAT   */
/* bodies into one allocation of exactly the right size, so the stream is   */
/* never re-allocated as it grows.  (The original grows a buffer as it      */
/* goes; the result is the same stream.)                                    */
/*                                                                          */
/* Arguments:                                                               */
/*     pData     : the file.                                                */
/*     uLen      : its length.                                              */
/*     pHdr      : receives the header.                                     */
/*     ppIdat    : receives the joined IDAT (malloc'd; the caller frees).   */
/*     puIdatLen : its length.                                              */
/*     ppPlte    : receives the PLTE body in the file, or NULL.             */
/*     puPlteLen : its length.                                              */
/*     ppTrns    : receives the tRNS body in the file, or NULL.             */
/*     puTrnsLen : its length.                                              */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged) with nothing allocated.           */
/*--------------------------------------------------------------------------*/

static int PNG_TryGatherChunks(const unsigned char *pData, size_t uLen, PNG_Header *pHdr,
                               unsigned char **ppIdat, size_t *puIdatLen,
                               const unsigned char **ppPlte, size_t *puPlteLen,
                               const unsigned char **ppTrns, size_t *puTrnsLen)
{
    char           sType[5];                 // a chunk type as text
    size_t         uPos;                     // the chunk being read
    size_t         uIdatTotal;               // IDAT bytes in the file
    size_t         uIdatPos;                 // IDAT bytes copied (second pass)
    uint32_t       uChunkLen;                // a chunk's data length
    uint32_t       uType;                    // a chunk's type
    unsigned char *pIdat;                    // the joined stream
    int            bSeenIhdr;                // IHDR read
    int            bSeenIend;                // IEND read
    int            bSeenIdat;                // at least one IDAT read
    int            i;

    *ppIdat    = NULL;
    *puIdatLen = 0;
    *ppPlte    = NULL;
    *puPlteLen = 0;
    *ppTrns    = NULL;
    *puTrnsLen = 0;

    /* The signature, compared byte by byte so a failure names the place   */
    /* (bytes 4 and 7 wrong suggest a line-ending conversion in transit).   */
    for (i = 0; i < PNG_SIGNATURE_SIZE; i++)
    {   /* One signature byte per iteration. */
        if ((size_t)i >= uLen)
        {   /* Too short to hold it. */
            LOG_Error("PNG: file is too short to hold a signature");
            return(FAILURE);
        }

        if (pData[i] != PNG_arrSignature[i])
        {   /* Wrong byte. */
            LOG_Error("PNG: signature byte %d is 0x%02X, expected 0x%02X",
                      i, (unsigned int)pData[i], (unsigned int)PNG_arrSignature[i]);
            return(FAILURE);
        }
    }

    /* FIRST PASS: every rule, and the IDAT total. */
    uPos       = PNG_SIGNATURE_SIZE;
    uIdatTotal = 0;
    bSeenIhdr  = FALSE;
    bSeenIend  = FALSE;
    bSeenIdat  = FALSE;

    while (bSeenIend == FALSE)
    {   /* One chunk per iteration, until IEND or a failure. */
        if (uPos >= uLen)
        {   /* Ran out before IEND. */
            LOG_Error("PNG: file ended without an IEND chunk");
            return(FAILURE);
        }

        if ((uLen - uPos) < 8)
        {   /* No room for a length and a type. */
            LOG_Error("PNG: truncated before a chunk header");
            return(FAILURE);
        }

        uChunkLen = PNG_ReadU32(pData + uPos);
        uType     = PNG_ReadU32(pData + uPos + 4);

        if (uChunkLen > PNG_MAX_CHUNK_LEN)
        {   /* Beyond the specification's cap. */
            LOG_Error("PNG: chunk length %lu exceeds the 2^31-1 maximum", (unsigned long)uChunkLen);
            return(FAILURE);
        }

        if ((bSeenIhdr == FALSE) && (uType != PNG_TYPE_IHDR))
        {   /* IHDR must come first. */
            LOG_Error("PNG: first chunk is %s, not IHDR", PNG_TypeToText(uType, sType));
            return(FAILURE);
        }

        if (uType == PNG_TYPE_IHDR)
        {   /* The header: once, 13 bytes, verified, valid. */
            if (bSeenIhdr != FALSE)
            {   /* A second one. */
                LOG_Error("PNG: more than one IHDR chunk");
                return(FAILURE);
            }

            if (uChunkLen != PNG_IHDR_DATA_SIZE)
            {   /* Wrong fixed length. */
                LOG_Error("PNG: IHDR is %lu bytes, not 13", (unsigned long)uChunkLen);
                return(FAILURE);
            }

            if ((PNG_TryReadChunkBody(pData, uLen, uPos, uChunkLen, uType) != SUCCESS) ||
                (PNG_TryParseIhdr(pData + uPos + 8, pHdr) != SUCCESS))
            {   /* Truncated, damaged, or a bad field (logged). */
                return(FAILURE);
            }

            bSeenIhdr = TRUE;
        }
        else if (uType == PNG_TYPE_IEND)
        {   /* The end: no data, verified. */
            if (uChunkLen != 0)
            {   /* IEND carries nothing. */
                LOG_Error("PNG: IEND carries %lu bytes of data", (unsigned long)uChunkLen);
                return(FAILURE);
            }

            if (PNG_TryReadChunkBody(pData, uLen, uPos, uChunkLen, uType) != SUCCESS)
            {   /* Even an empty chunk has a CRC (logged). */
                return(FAILURE);
            }

            bSeenIend = TRUE;
        }
        else if (uType == PNG_TYPE_IDAT)
        {   /* Pixel data: verified and counted. */
            if (PNG_TryReadChunkBody(pData, uLen, uPos, uChunkLen, uType) != SUCCESS)
            {   /* Truncated or damaged (logged). */
                return(FAILURE);
            }

            uIdatTotal += (size_t)uChunkLen;
            bSeenIdat   = TRUE;
        }
        else if ((uType == PNG_TYPE_PLTE) || (uType == PNG_TYPE_TRNS))
        {   /* Chunks this decoder KNOWS: verified, recorded, placed.  THIS */
            /* TEST MUST COME BEFORE THE ANCILLARY ONE - tRNS is lower-case */
            /* (ancillary), and the other order skips it unchecked and      */
            /* decodes a transparent image as opaque.                       */
            if (PNG_TryReadChunkBody(pData, uLen, uPos, uChunkLen, uType) != SUCCESS)
            {   /* Truncated or damaged (logged). */
                return(FAILURE);
            }

            if (uType == PNG_TYPE_PLTE)
            {   /* A palette, used or not by this colour type. */
                if (*ppPlte != NULL)
                {   /* At most one. */
                    LOG_Error("PNG: more than one PLTE chunk");
                    return(FAILURE);
                }

                *ppPlte    = pData + uPos + 8;
                *puPlteLen = (size_t)uChunkLen;
            }
            else
            {   /* tRNS, with both placement rules. */
                if (*ppTrns != NULL)
                {   /* At most one. */
                    LOG_Error("PNG: more than one tRNS chunk");
                    return(FAILURE);
                }

                if (bSeenIdat != FALSE)
                {   /* It must precede the pixel data. */
                    LOG_Error("PNG: tRNS appears after IDAT");
                    return(FAILURE);
                }

                if ((pHdr->PNGH_bIsPalettised != FALSE) && (*ppPlte == NULL))
                {   /* Per-entry alphas before the entries they annotate. */
                    LOG_Error("PNG: tRNS appears before PLTE on a palettised image");
                    return(FAILURE);
                }

                *ppTrns    = pData + uPos + 8;
                *puTrnsLen = (size_t)uChunkLen;
            }
        }
        else if ((uType & PNG_ANCILLARY_BIT) != 0)
        {   /* Optional, unused: skipped without its CRC, but it must fit. */
            if (((size_t)uChunkLen > (uLen - uPos - 8)) ||
                (((uLen - uPos - 8) - (size_t)uChunkLen) < 4))
            {   /* It runs past the end of the file. */
                LOG_Error("PNG: %s chunk claims %lu bytes but the file is shorter",
                          PNG_TypeToText(uType, sType), (unsigned long)uChunkLen);
                return(FAILURE);
            }
        }
        else
        {   /* An unknown CRITICAL chunk may change the pixels: refuse. */
            LOG_Error("PNG: unrecognized critical chunk %s", PNG_TypeToText(uType, sType));
            return(FAILURE);
        }

        uPos += PNG_CHUNK_OVERHEAD + (size_t)uChunkLen;
    }

    if (bSeenIdat == FALSE)
    {   /* Nothing to decode. */
        LOG_Error("PNG: no IDAT chunk");
        return(FAILURE);
    }

    /* SECOND PASS: join the IDAT bodies, over a list now known sound. */
    pIdat = (unsigned char *)malloc(uIdatTotal);

    if (pIdat == NULL)
    {   /* Out of memory. */
        LOG_Error("PNG: out of memory for %lu bytes of IDAT", (unsigned long)uIdatTotal);
        return(FAILURE);
    }

    uPos     = PNG_SIGNATURE_SIZE;
    uIdatPos = 0;

    while (uIdatPos < uIdatTotal)
    {   /* One chunk per iteration, until every IDAT byte is copied. */
        uChunkLen = PNG_ReadU32(pData + uPos);
        uType     = PNG_ReadU32(pData + uPos + 4);

        if (uType == PNG_TYPE_IDAT)
        {   /* A slice of the stream: append it. */
            memcpy(pIdat + uIdatPos, pData + uPos + 8, (size_t)uChunkLen);
            uIdatPos += (size_t)uChunkLen;
        }

        uPos += PNG_CHUNK_OVERHEAD + (size_t)uChunkLen;
    }

    *ppIdat    = pIdat;
    *puIdatLen = uIdatTotal;

    /* A sound container, its whole compressed stream in hand. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* PNG_TryCheckDecodeScope:                                                 */
/*                                                                          */
/* The legality rules between chunks and colour type, checked before        */
/* anything is decoded - every one says the FILE is wrong:                  */
/*                                                                          */
/*     PLTE with grey (0, 4)         nothing to look up: refused            */
/*     PLTE with RGB / RGBA (2, 6)   a suggested palette: legal, ignored    */
/*     no PLTE with palette (3)      no image at all: refused               */
/*     PLTE not a positive multiple of 3, or over 256 entries: refused      */
/*     tRNS with alpha types (4, 6)  contradicts the alpha samples: refused */
/*     tRNS on a palette             at most one alpha per entry            */
/*     tRNS on grey / RGB            exactly one 16-bit value per channel   */
/*                                                                          */
/* Arguments:                                                               */
/*     pHdr     : the header.                                               */
/*     pPlte    : the PLTE body, or NULL.                                   */
/*     uPlteLen : its length.                                               */
/*     pTrns    : the tRNS body, or NULL.                                   */
/*     uTrnsLen : its length.                                               */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged).                                  */
/*--------------------------------------------------------------------------*/

static int PNG_TryCheckDecodeScope(const PNG_Header *pHdr, const unsigned char *pPlte,
                                   size_t uPlteLen, const unsigned char *pTrns, size_t uTrnsLen)
{
    size_t uPaletteCount;                    // PLTE entries (0 without one)

    if ((pPlte != NULL) && ((pHdr->PNGH_iColorType == PNG_COLOR_GRAY) ||
                            (pHdr->PNGH_iColorType == PNG_COLOR_GRAY_ALPHA)))
    {   /* Greyscale has no indices. */
        LOG_Error("PNG: a PLTE chunk is not allowed with greyscale colour type %d",
                  pHdr->PNGH_iColorType);
        return(FAILURE);
    }

    if ((pHdr->PNGH_bIsPalettised != FALSE) && (pPlte == NULL))
    {   /* Indices into a table that is not there. */
        LOG_Error("PNG: colour type 3 has no PLTE chunk to index");
        return(FAILURE);
    }

    uPaletteCount = 0;

    if (pPlte != NULL)
    {   /* The palette's own shape, whether this type uses it or not. */
        if (((uPlteLen % PNG_PALETTE_ENTRY_BYTES) != 0) || (uPlteLen == 0))
        {   /* Entries are three bytes, and there is at least one. */
            LOG_Error("PNG: PLTE is %lu bytes, which is not a positive multiple of 3",
                      (unsigned long)uPlteLen);
            return(FAILURE);
        }

        uPaletteCount = uPlteLen / PNG_PALETTE_ENTRY_BYTES;

        if (uPaletteCount > PNG_PALETTE_MAX_ENTRIES)
        {   /* No 8-bit index can reach past 256. */
            LOG_Error("PNG: PLTE declares %lu entries, more than the 256 an index can reach",
                      (unsigned long)uPaletteCount);
            return(FAILURE);
        }
    }

    if ((pTrns != NULL) && (pHdr->PNGH_bHasAlpha != FALSE))
    {   /* A second, contradictory transparency. */
        LOG_Error("PNG: a tRNS chunk is not allowed with colour type %d, which already carries alpha",
                  pHdr->PNGH_iColorType);
        return(FAILURE);
    }

    if ((pTrns != NULL) && (pHdr->PNGH_bIsPalettised != FALSE) && (uTrnsLen > uPaletteCount))
    {   /* One alpha per entry, no more (fewer is legal: the rest opaque). */
        LOG_Error("PNG: tRNS gives %lu alphas for a palette of %lu entries",
                  (unsigned long)uTrnsLen, (unsigned long)uPaletteCount);
        return(FAILURE);
    }

    if ((pTrns != NULL) && (pHdr->PNGH_bIsPalettised == FALSE) &&
        (uTrnsLen != (size_t)(pHdr->PNGH_iSamplesPerPixel * 2)))
    {   /* One 16-BIT value per channel, whatever the image's depth. */
        LOG_Error("PNG: tRNS is %lu bytes, but colour type %d requires %d",
                  (unsigned long)uTrnsLen, pHdr->PNGH_iColorType, pHdr->PNGH_iSamplesPerPixel * 2);
        return(FAILURE);
    }

    /* Every rule holds. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* The pixel paths (ported: PngCodec.cs's PNG_TryUnfilterImage, the Adam7   */
/* functions, PNG_CombineWideRow, PNG_ExpandPackedRow, PNG_PaethPredictor,  */
/* and the palette and transparent-colour stage).                           */
/*--------------------------------------------------------------------------*/

/*--------------------------------------------------------------------------*/
/* PNG_PaethPredictor:                                                      */
/*                                                                          */
/* The Paeth prediction in stb's threshold form (two comparisons against   */
/* c * 3 - (a + b)), which is the same function as the specification's      */
/* three distances with ties to a then b - kept in this form because it is  */
/* the source's, and the tests check it against the specification's form.   */
/*                                                                          */
/* Arguments:                                                               */
/*     iA : the byte one pixel to the left, reconstructed.                  */
/*     iB : the byte above, reconstructed.                                  */
/*     iC : the byte above-left.                                            */
/*                                                                          */
/* Returns:                                                                 */
/*     int : whichever of iA, iB, iC the rule selects.                      */
/*--------------------------------------------------------------------------*/

static int PNG_PaethPredictor(int iA, int iB, int iC)
{
    int iThresh;                             // c * 3 - (a + b)
    int iLo;                                 // the smaller of a and b
    int iHi;                                 // the larger
    int iT0;                                 // the first test's choice
    int iT1;                                 // the final choice

    iThresh = (iC * 3) - (iA + iB);

    if (iA < iB)
    {   /* a is the smaller outer neighbour. */
        iLo = iA;
        iHi = iB;
    }
    else
    {   /* b is the smaller, or they are equal. */
        iLo = iB;
        iHi = iA;
    }

    if (iHi <= iThresh)
    {   /* The threshold is above both: the far neighbour. */
        iT0 = iLo;
    }
    else
    {   /* Otherwise the diagonal, for now. */
        iT0 = iC;
    }

    if (iThresh <= iLo)
    {   /* The threshold is below both: the near neighbour. */
        iT1 = iHi;
    }
    else
    {   /* Neither extreme: keep the first test's choice. */
        iT1 = iT0;
    }

    /* The neighbour to add back to the residual. */
    return(iT1);
}

/*--------------------------------------------------------------------------*/
/* PNG_CombineWideRow:                                                      */
/*                                                                          */
/* Joins a reconstructed row of 16-bit samples from big-endian byte pairs   */
/* - the FILE's order, so written out, never a cast of the byte array.      */
/*                                                                          */
/* Arguments:                                                               */
/*     pWork        : the reconstructed row.                                */
/*     pDest        : receives iSampleCount values.                         */
/*     iSampleCount : samples in the row (the row is twice as many bytes).  */
/*                                                                          */
/* Returns:                                                                 */
/*     void : fills pDest.                                                  */
/*--------------------------------------------------------------------------*/

static void PNG_CombineWideRow(const unsigned char *pWork, uint16_t *pDest, int iSampleCount)
{
    int i;

    for (i = 0; i < iSampleCount; i++)
    {   /* High byte first, as PNG stores every multi-byte value. */
        pDest[i] = (uint16_t)(((unsigned int)pWork[i * 2] << 8) | (unsigned int)pWork[(i * 2) + 1]);
    }
}

/*--------------------------------------------------------------------------*/
/* PNG_ExpandPackedRow:                                                     */
/*                                                                          */
/* Unpacks a row of sub-byte samples, MOST SIGNIFICANT FIRST (the leftmost  */
/* pixel is in a byte's high bits), one byte each: greyscale levels scaled  */
/* by replication to fill 0..255, palette indices left alone.  The padding  */
/* bits after the last sample are never visited.                            */
/*                                                                          */
/* Arguments:                                                               */
/*     pWork        : the reconstructed row.                                */
/*     pDest        : receives iSampleCount bytes.                          */
/*     iSampleCount : samples in the row.                                   */
/*     iBitDepth    : 1, 2 or 4.                                            */
/*     iColorType   : decides scale (grey) or not (palette).                */
/*                                                                          */
/* Returns:                                                                 */
/*     void : fills pDest.                                                  */
/*--------------------------------------------------------------------------*/

static void PNG_ExpandPackedRow(const unsigned char *pWork, unsigned char *pDest,
                                int iSampleCount, int iBitDepth, int iColorType)
{
    int iScale;                              // replication multiplier, or 1 for an index
    int iPerByte;                            // samples in one byte
    int iShift;                              // bits to move the byte left after each sample
    int iByte;                               // the byte being consumed, next sample on top
    int iIn;                                 // next byte to take
    int i;

    if (iColorType == PNG_COLOR_PALETTE)
    {   /* An index names an entry: never scaled. */
        iScale = 1;
    }
    else
    {   /* A grey level: widened by replication. */
        iScale = PNG_arrDepthScale[iBitDepth];
    }

    /* 8 / depth samples per byte; the source's three branches (4, 2, 1)   */
    /* are this one loop with the counts as variables.                     */
    iPerByte = 8 / iBitDepth;
    iShift   = iBitDepth;
    iByte    = 0;
    iIn      = 0;

    for (i = 0; i < iSampleCount; i++)
    {   /* One sample per iteration, taken from the top of the byte. */
        if ((i % iPerByte) == 0)
        {   /* Start of a new packed byte. */
            iByte = pWork[iIn];
            iIn++;
        }

        pDest[i] = (unsigned char)((iScale * (iByte >> (8 - iBitDepth))) & 0xFF);
        iByte    = (iByte << iShift) & 0xFF;
    }
}

/*--------------------------------------------------------------------------*/
/* PNG_TryUnfilterImage:                                                    */
/*                                                                          */
/* Reverses the per-scanline filters of one image (or one Adam7 pass) and   */
/* unpacks its samples: one byte per FILE SAMPLE at depths 1 to 8, one      */
/* uint16 at depth 16.  THE STEP is one pixel in bytes - but one BYTE below */
/* depth 8, where the filters work over packed bytes and know nothing of    */
/* sample boundaries - and THE ROW ABOVE is the RECONSTRUCTED one, so a     */
/* zeroed two-row workspace is used alternately by row parity; the zeroed   */
/* start is what makes row 0's "above" correct with no special case.        */
/*                                                                          */
/* Arguments:                                                               */
/*     pRaw        : the inflated stream at this image's first filter byte. */
/*     pHdr        : depth, colour type, samples per pixel.                 */
/*     iWidth      : width IN THIS CALL (a pass's own width for Adam7).     */
/*     iHeight     : rows in this call.                                     */
/*     iPackedRow  : bytes per scanline in the file (bits rounded up).      */
/*     pDest8      : receives the samples at depths 1..8; NULL at 16.       */
/*     pDest16     : receives them at depth 16; NULL otherwise.             */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged: a filter type over 4, or no       */
/*           memory for the workspace).                                     */
/*--------------------------------------------------------------------------*/

static int PNG_TryUnfilterImage(const unsigned char *pRaw, const PNG_Header *pHdr,
                                int iWidth, int iHeight, int iPackedRow,
                                unsigned char *pDest8, uint16_t *pDest16)
{
    unsigned char *pWork;                    // two rows of workspace
    unsigned char *pCur;                     // this row's half
    unsigned char *pPrior;                   // the previous (finished) row's half
    int            iFilterBytes;             // the filter step
    int            iSamplesPerRow;           // samples in one row
    int            iFilter;                  // this row's filter type
    int            j;
    int            k;

    iSamplesPerRow = iWidth * pHdr->PNGH_iSamplesPerPixel;

    if (pHdr->PNGH_iBitDepth < 8)
    {   /* Several samples per byte: the step rounds up to one byte. */
        iFilterBytes = 1;
    }
    else if (pHdr->PNGH_iBitDepth == 16)
    {   /* Two bytes per sample. */
        iFilterBytes = pHdr->PNGH_iSamplesPerPixel * 2;
    }
    else
    {   /* One byte per sample. */
        iFilterBytes = pHdr->PNGH_iSamplesPerPixel;
    }

    /* Two zeroed rows: row 0's "above" is genuinely zero. */
    pWork = (unsigned char *)calloc((size_t)iPackedRow * 2, 1);

    if (pWork == NULL)
    {   /* Out of memory. */
        LOG_Error("PNG: out of memory for the scanline workspace");
        return(FAILURE);
    }

    for (j = 0; j < iHeight; j++)
    {   /* One scanline per iteration; the halves swap roles every row. */
        pCur    = pWork + ((size_t)(j & 1) * (size_t)iPackedRow);
        pPrior  = pWork + ((size_t)((~j) & 1) * (size_t)iPackedRow);
        iFilter = pRaw[0];
        pRaw   += 1;

        if (iFilter > PNG_FILTER_PAETH)
        {   /* Only five filter types exist. */
            LOG_Error("PNG: scanline %d declares filter type %d, which is not 0 to 4", j, iFilter);
            free(pWork);
            return(FAILURE);
        }

        if (iFilter == PNG_FILTER_NONE)
        {   /* No prediction: a straight copy. */
            memcpy(pCur, pRaw, (size_t)iPackedRow);
        }
        else if (iFilter == PNG_FILTER_SUB)
        {   /* The first pixel stands as it is; the rest add the left pixel. */
            memcpy(pCur, pRaw, (size_t)iFilterBytes);

            for (k = iFilterBytes; k < iPackedRow; k++)
            {   /* One byte per iteration. */
                pCur[k] = (unsigned char)((pRaw[k] + pCur[k - iFilterBytes]) & 0xFF);
            }
        }
        else if (iFilter == PNG_FILTER_UP)
        {   /* Every byte adds the one above. */
            for (k = 0; k < iPackedRow; k++)
            {   /* One byte per iteration. */
                pCur[k] = (unsigned char)((pRaw[k] + pPrior[k]) & 0xFF);
            }
        }
        else if (iFilter == PNG_FILTER_AVERAGE)
        {   /* The floor of the mean of left and above. */
            for (k = 0; k < iFilterBytes; k++)
            {   /* First pixel: the mean of above and zero. */
                pCur[k] = (unsigned char)((pRaw[k] + (pPrior[k] >> 1)) & 0xFF);
            }

            for (k = iFilterBytes; k < iPackedRow; k++)
            {   /* Both neighbours; summed in int so it cannot wrap before the halving. */
                pCur[k] = (unsigned char)((pRaw[k] + (((int)pPrior[k] + (int)pCur[k - iFilterBytes]) >> 1)) & 0xFF);
            }
        }
        else
        {   /* Paeth. */
            for (k = 0; k < iFilterBytes; k++)
            {   /* First pixel: Paeth(0, b, 0) is b, so this is Up. */
                pCur[k] = (unsigned char)((pRaw[k] + pPrior[k]) & 0xFF);
            }

            for (k = iFilterBytes; k < iPackedRow; k++)
            {   /* All three neighbours. */
                pCur[k] = (unsigned char)((pRaw[k] +
                          PNG_PaethPredictor(pCur[k - iFilterBytes], pPrior[k], pPrior[k - iFilterBytes])) & 0xFF);
            }
        }

        /* Past this scanline's bytes (its filter byte was taken above). */
        pRaw += iPackedRow;

        if (pHdr->PNGH_iBitDepth == 8)
        {   /* One byte per sample: the row IS the output row. */
            memcpy(pDest8 + ((size_t)j * (size_t)iSamplesPerRow), pCur, (size_t)iSamplesPerRow);
        }
        else if (pHdr->PNGH_iBitDepth == 16)
        {   /* Big-endian pairs to native values. */
            PNG_CombineWideRow(pCur, pDest16 + ((size_t)j * (size_t)iSamplesPerRow), iSamplesPerRow);
        }
        else
        {   /* Sub-byte samples, unpacked. */
            PNG_ExpandPackedRow(pCur, pDest8 + ((size_t)j * (size_t)iSamplesPerRow), iSamplesPerRow,
                                pHdr->PNGH_iBitDepth, pHdr->PNGH_iColorType);
        }
    }

    free(pWork);

    /* Every scanline reconstructed and unpacked. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* PNG_Adam7PassWidth:                                                      */
/*                                                                          */
/* A pass's column count: a ceiling divide over the columns its grid lands  */
/* on.  It can be ZERO - an image narrower than the pass's first column -   */
/* which means the pass is absent from the stream.  The numerator never     */
/* goes negative (the largest origin, 4, pairs with a spacing of 8, so      */
/* iSize - 4 + 7 is at least 4 for a 1-pixel image), so the truncating      */
/* divide is exact.                                                         */
/*                                                                          */
/* Arguments:                                                               */
/*     iSize : the image's width, at least 1.                               */
/*     iPass : 0 to 6.                                                      */
/*                                                                          */
/* Returns:                                                                 */
/*     int : the pass's width, 0 when absent.                               */
/*--------------------------------------------------------------------------*/

static int PNG_Adam7PassWidth(int iSize, int iPass)
{
    /* Ceiling divide over the pass's columns. */
    return((iSize - PNG_arrAdam7Xorig[iPass] + PNG_arrAdam7Xspacing[iPass] - 1) / PNG_arrAdam7Xspacing[iPass]);
}

/*--------------------------------------------------------------------------*/
/* PNG_Adam7PassHeight:                                                     */
/*                                                                          */
/* A pass's row count, the same ceiling divide over the rows its grid lands */
/* on; zero when the image is shorter than the pass's first row (pass 3's   */
/* row 4, for instance, on an image 4 rows tall), and the pass is then      */
/* absent.                                                                  */
/*                                                                          */
/* Arguments:                                                               */
/*     iSize : the image's height.                                          */
/*     iPass : 0 to 6.                                                      */
/*                                                                          */
/* Returns:                                                                 */
/*     int : the pass's height, 0 when absent.                              */
/*--------------------------------------------------------------------------*/

static int PNG_Adam7PassHeight(int iSize, int iPass)
{
    /* Ceiling divide over the pass's rows. */
    return((iSize - PNG_arrAdam7Yorig[iPass] + PNG_arrAdam7Yspacing[iPass] - 1) / PNG_arrAdam7Yspacing[iPass]);
}

/*--------------------------------------------------------------------------*/
/* PNG_PackedRowBytes:                                                      */
/*                                                                          */
/* Bytes in one file scanline of iWidth pixels: the row's BIT count rounded */
/* up to a byte (the padding is real, in the file and filtered).            */
/*                                                                          */
/* Arguments:                                                               */
/*     pHdr   : the header.                                                 */
/*     iWidth : pixels in the row.                                          */
/*                                                                          */
/* Returns:                                                                 */
/*     size_t : the byte count.                                             */
/*--------------------------------------------------------------------------*/

static size_t PNG_PackedRowBytes(const PNG_Header *pHdr, int iWidth)
{
    /* Bits, rounded up to whole bytes. */
    return((((size_t)iWidth * (size_t)pHdr->PNGH_iSamplesPerPixel * (size_t)pHdr->PNGH_iBitDepth) + 7) / 8);
}

/*--------------------------------------------------------------------------*/
/* PNG_Adam7RawLength:                                                      */
/*                                                                          */
/* The inflated size of an interlaced image: the sum over the passes of     */
/* (packed row + 1 filter byte) * rows; an EMPTY pass adds nothing - not    */
/* even a filter byte - or real files would be refused as too short.        */
/*                                                                          */
/* Arguments:                                                               */
/*     pHdr : the header.                                                   */
/*                                                                          */
/* Returns:                                                                 */
/*     size_t : the total.  (With both sides at most PNG_MAX_DIMENSION it   */
/*              is at most about 134 MB, inside a 32-bit size_t.)           */
/*--------------------------------------------------------------------------*/

static size_t PNG_Adam7RawLength(const PNG_Header *pHdr)
{
    size_t uTotal;                           // bytes over all passes
    int    iPassW;                           // a pass's width
    int    iPassH;                           // a pass's height
    int    p;

    uTotal = 0;

    for (p = 0; p < PNG_ADAM7_PASSES; p++)
    {   /* One pass per iteration. */
        iPassW = PNG_Adam7PassWidth(pHdr->PNGH_iWidth, p);
        iPassH = PNG_Adam7PassHeight(pHdr->PNGH_iHeight, p);

        if ((iPassW <= 0) || (iPassH <= 0))
        {   /* Absent: not one byte. */
            continue;
        }

        uTotal += (PNG_PackedRowBytes(pHdr, iPassW) + 1) * (size_t)iPassH;
    }

    /* Exactly what the seven-pass stream inflates to. */
    return(uTotal);
}

/*--------------------------------------------------------------------------*/
/* PNG_TryDeinterlace:                                                      */
/*                                                                          */
/* Decodes the seven Adam7 passes - each through PNG_TryUnfilterImage on    */
/* its own geometry, into a pass buffer, because each row predicts from the */
/* row above IN THE PASS - then scatters each pass's pixels to the places   */
/* its grid names.  An absent pass consumes no bytes at all.                */
/*                                                                          */
/* Arguments:                                                               */
/*     pRaw    : the whole inflated stream.                                 */
/*     pHdr    : the header.                                                */
/*     pDest8  : receives the samples at depths 1..8; NULL at 16.           */
/*     pDest16 : receives them at depth 16; NULL otherwise.                 */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged, naming the pass).                 */
/*--------------------------------------------------------------------------*/

static int PNG_TryDeinterlace(const unsigned char *pRaw, const PNG_Header *pHdr,
                              unsigned char *pDest8, uint16_t *pDest16)
{
    unsigned char *pPass8;                   // one pass's samples, depths 1..8
    uint16_t      *pPass16;                  // one pass's samples, depth 16
    size_t         uPassRow;                 // a pass's packed row bytes
    size_t         uSrc;                     // a pass pixel's first sample
    size_t         uDst;                     // its first sample in the image
    int            iSamples;                 // samples per pixel
    int            iPassW;                   // pass width
    int            iPassH;                   // pass height
    int            iOutX;                    // image column
    int            iOutY;                    // image row
    int            iRc;                      // the unfilter's result
    int            p;
    int            i;
    int            j;
    int            k;

    iSamples = pHdr->PNGH_iSamplesPerPixel;

    for (p = 0; p < PNG_ADAM7_PASSES; p++)
    {   /* One pass per iteration, in stream order. */
        iPassW = PNG_Adam7PassWidth(pHdr->PNGH_iWidth, p);
        iPassH = PNG_Adam7PassHeight(pHdr->PNGH_iHeight, p);

        if ((iPassW <= 0) || (iPassH <= 0))
        {   /* Absent: skip WITHOUT advancing pRaw. */
            continue;
        }

        uPassRow = PNG_PackedRowBytes(pHdr, iPassW);
        pPass8   = NULL;
        pPass16  = NULL;

        if (pHdr->PNGH_iBitDepth == 16)
        {   /* Wide samples. */
            pPass16 = (uint16_t *)malloc((size_t)iPassW * (size_t)iPassH * (size_t)iSamples * sizeof(uint16_t));
        }
        else
        {   /* Byte samples. */
            pPass8 = (unsigned char *)malloc((size_t)iPassW * (size_t)iPassH * (size_t)iSamples);
        }

        if ((pPass8 == NULL) && (pPass16 == NULL))
        {   /* Out of memory. */
            LOG_Error("PNG: out of memory for interlace pass %d", p);
            return(FAILURE);
        }

        iRc = PNG_TryUnfilterImage(pRaw, pHdr, iPassW, iPassH, (int)uPassRow, pPass8, pPass16);

        if (iRc != SUCCESS)
        {   /* A bad filter byte in this pass (logged just before). */
            LOG_Error("PNG: in interlace pass %d", p);
            free(pPass8);
            free(pPass16);
            return(FAILURE);
        }

        for (j = 0; j < iPassH; j++)
        {   /* One pass row per iteration. */
            iOutY = (j * PNG_arrAdam7Yspacing[p]) + PNG_arrAdam7Yorig[p];

            for (i = 0; i < iPassW; i++)
            {   /* One pass pixel per iteration: move its samples into place. */
                iOutX = (i * PNG_arrAdam7Xspacing[p]) + PNG_arrAdam7Xorig[p];
                uSrc  = (((size_t)j * (size_t)iPassW) + (size_t)i) * (size_t)iSamples;
                uDst  = (((size_t)iOutY * (size_t)pHdr->PNGH_iWidth) + (size_t)iOutX) * (size_t)iSamples;

                for (k = 0; k < iSamples; k++)
                {   /* One sample per iteration. */
                    if (pPass16 != NULL)
                    {   /* Sixteen-bit. */
                        pDest16[uDst + (size_t)k] = pPass16[uSrc + (size_t)k];
                    }
                    else
                    {   /* Eight bits or fewer, already widened. */
                        pDest8[uDst + (size_t)k] = pPass8[uSrc + (size_t)k];
                    }
                }
            }
        }

        free(pPass8);
        free(pPass16);

        /* Exactly what this pass occupied: its rows and their filter bytes. */
        pRaw += (uPassRow + 1) * (size_t)iPassH;
    }

    /* Seven passes read and every pixel placed. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* PNG_DecodedChannelCount:                                                 */
/*                                                                          */
/* Channels the decoded image has: a palette means 3, or 4 with tRNS; grey  */
/* or RGB with tRNS gains one alpha channel; otherwise what the file        */
/* stores.                                                                  */
/*                                                                          */
/* Arguments:                                                               */
/*     pHdr     : the header.                                               */
/*     bHasTrns : whether a tRNS chunk was present.                         */
/*                                                                          */
/* Returns:                                                                 */
/*     int : 1, 2, 3 or 4.                                                  */
/*--------------------------------------------------------------------------*/

static int PNG_DecodedChannelCount(const PNG_Header *pHdr, int bHasTrns)
{
    if (pHdr->PNGH_bIsPalettised != FALSE)
    {   /* Indices become colours; alpha only with tRNS. */
        if (bHasTrns != FALSE)
        {   /* Entries with alpha. */
            return(4);
        }

        /* Every entry opaque. */
        return(3);
    }

    if (bHasTrns != FALSE)
    {   /* Grey or RGB naming a transparent colour: one more channel. */
        return(pHdr->PNGH_iSamplesPerPixel + 1);
    }

    /* What the file stores is what it means. */
    return(pHdr->PNGH_iSamplesPerPixel);
}

/*--------------------------------------------------------------------------*/
/* PNG_TryExpandPalette:                                                    */
/*                                                                          */
/* Builds the four-byte-per-entry palette (PLTE, alpha 255 until tRNS says  */
/* otherwise - entries past tRNS's end stay opaque) and replaces every      */
/* index with its colour.  AN INDEX BEYOND THE PALETTE IS REFUSED: the      */
/* file is wrong, and inventing a colour would hide it.                     */
/*                                                                          */
/* Arguments:                                                               */
/*     pIndices  : one index per pixel.                                     */
/*     uPixels   : the pixel count.                                         */
/*     pPlte     : the PLTE body.                                           */
/*     uPlteLen  : its length.                                              */
/*     pTrns     : the tRNS body, or NULL.                                  */
/*     uTrnsLen  : its length.                                              */
/*     iChannels : 3 or 4.                                                  */
/*     pDest     : receives iChannels bytes per pixel.                      */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged).                                  */
/*--------------------------------------------------------------------------*/

static int PNG_TryExpandPalette(const unsigned char *pIndices, size_t uPixels,
                                const unsigned char *pPlte, size_t uPlteLen,
                                const unsigned char *pTrns, size_t uTrnsLen,
                                int iChannels, unsigned char *pDest)
{
    unsigned char arrPalette[PNG_PALETTE_MAX_ENTRIES * PNG_RGBA_ENTRY_BYTES];   // R G B A per entry
    size_t        uEntries;                  // palette entries
    size_t        i;
    int           iIndex;                    // a pixel's index
    int           c;

    uEntries = uPlteLen / PNG_PALETTE_ENTRY_BYTES;

    for (i = 0; i < uEntries; i++)
    {   /* One entry per iteration: three bytes in, four out, opaque. */
        arrPalette[(i * 4)]     = pPlte[(i * 3)];
        arrPalette[(i * 4) + 1] = pPlte[(i * 3) + 1];
        arrPalette[(i * 4) + 2] = pPlte[(i * 3) + 2];
        arrPalette[(i * 4) + 3] = 255;
    }

    for (i = 0; (pTrns != NULL) && (i < uTrnsLen); i++)
    {   /* One tRNS alpha per iteration, for the entries it covers. */
        arrPalette[(i * 4) + 3] = pTrns[i];
    }

    for (i = 0; i < uPixels; i++)
    {   /* One pixel per iteration. */
        iIndex = pIndices[i];

        if ((size_t)iIndex >= uEntries)
        {   /* An entry the palette does not have. */
            LOG_Error("PNG: pixel %lu uses palette index %d but PLTE holds only %lu entries",
                      (unsigned long)i, iIndex, (unsigned long)uEntries);
            return(FAILURE);
        }

        for (c = 0; c < iChannels; c++)
        {   /* One channel per iteration (alpha only when iChannels is 4). */
            pDest[(i * (size_t)iChannels) + (size_t)c] = arrPalette[((size_t)iIndex * 4) + (size_t)c];
        }
    }

    /* Every index resolved. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* PNG_ReadTransparentColour:                                               */
/*                                                                          */
/* The one fully-transparent colour tRNS names for grey or RGB, in the      */
/* range the samples were widened to.  Every value is stored as 16 bits     */
/* whatever the depth: at depth 16 it is used whole; below, its low byte is */
/* widened by the SAME replication the samples got (a 4-bit 5 becomes       */
/* 5 * 0x11) - get either wrong and the colour matches nothing, silently.   */
/*                                                                          */
/* Arguments:                                                               */
/*     pHdr      : the header.                                              */
/*     pTrns     : the tRNS body, two bytes per channel.                    */
/*     arrColour : receives one value per channel (at most 3).              */
/*                                                                          */
/* Returns:                                                                 */
/*     void : fills arrColour.                                              */
/*--------------------------------------------------------------------------*/

static void PNG_ReadTransparentColour(const PNG_Header *pHdr, const unsigned char *pTrns, int *arrColour)
{
    int iValue;                              // one channel's stored value
    int k;

    for (k = 0; k < pHdr->PNGH_iSamplesPerPixel; k++)
    {   /* One channel per iteration: big-endian 16 bits. */
        iValue = ((int)pTrns[k * 2] << 8) | (int)pTrns[(k * 2) + 1];

        if (pHdr->PNGH_iBitDepth == 16)
        {   /* Whole and unscaled. */
            arrColour[k] = iValue;
        }
        else
        {   /* The low byte, widened like the samples. */
            arrColour[k] = ((iValue & 0xFF) * PNG_arrDepthScale[pHdr->PNGH_iBitDepth]) & 0xFF;
        }
    }
}

/*--------------------------------------------------------------------------*/
/* PNG_ApplyTransparentColour:                                              */
/*                                                                          */
/* Copies grey / RGB samples out with an alpha appended: 0 where EVERY      */
/* channel equals the transparent colour, opaque otherwise.  Binary alpha - */
/* tRNS on these types cannot say "partly".  One function for both widths   */
/* here (the original has two): exactly one source is non-NULL, and the     */
/* opaque value follows the width, 255 or 0xFFFF.                           */
/*                                                                          */
/* Arguments:                                                               */
/*     pSrc8     : the samples at depths 1..8, or NULL.                     */
/*     pSrc16    : the samples at depth 16, or NULL.                        */
/*     uPixels   : the pixel count.                                         */
/*     iSamples  : 1 (grey) or 3 (RGB).                                     */
/*     arrColour : the transparent colour.                                  */
/*     pDest8    : receives iSamples + 1 bytes per pixel (with pSrc8).      */
/*     pDest16   : receives iSamples + 1 values per pixel (with pSrc16).    */
/*                                                                          */
/* Returns:                                                                 */
/*     void : fills the destination.                                        */
/*--------------------------------------------------------------------------*/

static void PNG_ApplyTransparentColour(const unsigned char *pSrc8, const uint16_t *pSrc16,
                                       size_t uPixels, int iSamples, const int *arrColour,
                                       unsigned char *pDest8, uint16_t *pDest16)
{
    size_t i;
    int    k;
    int    iValue;                           // one sample
    int    bMatches;                         // TRUE while every channel matches

    for (i = 0; i < uPixels; i++)
    {   /* One pixel per iteration. */
        bMatches = TRUE;

        for (k = 0; k < iSamples; k++)
        {   /* Copy each channel and test it in the same pass. */
            if (pSrc16 != NULL)
            {   /* Wide. */
                iValue = pSrc16[(i * (size_t)iSamples) + (size_t)k];
                pDest16[(i * (size_t)(iSamples + 1)) + (size_t)k] = (uint16_t)iValue;
            }
            else
            {   /* Byte. */
                iValue = pSrc8[(i * (size_t)iSamples) + (size_t)k];
                pDest8[(i * (size_t)(iSamples + 1)) + (size_t)k] = (unsigned char)iValue;
            }

            if (iValue != arrColour[k])
            {   /* One differing channel makes the pixel opaque. */
                bMatches = FALSE;
            }
        }

        if (pSrc16 != NULL)
        {   /* Wide alpha: 0 or 0xFFFF. */
            if (bMatches != FALSE)
            {   /* The named colour. */
                pDest16[(i * (size_t)(iSamples + 1)) + (size_t)iSamples] = 0;
            }
            else
            {   /* Any other. */
                pDest16[(i * (size_t)(iSamples + 1)) + (size_t)iSamples] = 0xFFFF;
            }
        }
        else
        {   /* Byte alpha: 0 or 255. */
            if (bMatches != FALSE)
            {   /* The named colour. */
                pDest8[(i * (size_t)(iSamples + 1)) + (size_t)iSamples] = 0;
            }
            else
            {   /* Any other. */
                pDest8[(i * (size_t)(iSamples + 1)) + (size_t)iSamples] = 255;
            }
        }
    }
}

/*--------------------------------------------------------------------------*/
/* PNG_ToRgba8:                                                             */
/*                                                                          */
/* fbMorden's own last step (not in the original, which hands back the      */
/* file's channels): the decoded channels, at 8 or 16 bits, to 8-bit RGBA.  */
/* One channel is grey (to R, G and B, alpha 255); two are grey and alpha;  */
/* three are RGB (alpha 255); four are RGBA.  A 16-bit sample keeps its     */
/* HIGH byte - the conversion stb_image, the decoder's lineage, uses.       */
/*                                                                          */
/* Arguments:                                                               */
/*     pSrc8     : decoded samples at 8 bits, or NULL.                      */
/*     pSrc16    : decoded samples at 16 bits, or NULL.                     */
/*     uPixels   : the pixel count.                                         */
/*     iChannels : 1, 2, 3 or 4.                                            */
/*     pRgba     : receives uPixels * 4 bytes.                              */
/*                                                                          */
/* Returns:                                                                 */
/*     void : fills pRgba.                                                  */
/*--------------------------------------------------------------------------*/

static void PNG_ToRgba8(const unsigned char *pSrc8, const uint16_t *pSrc16, size_t uPixels,
                        int iChannels, unsigned char *pRgba)
{
    int    arrValue[4];                      // one pixel's channels at 8 bits
    size_t i;
    int    c;

    /* Every slot given a value once, before any pixel.  The caller always  */
    /* passes 1 to 4 channels, so the loop below always fills the slots it  */
    /* reads; but a compiler cannot see that from here - to it the channel  */
    /* loop may run no times - and MinGW's gcc warns that arrValue[0] may   */
    /* be read unset.  Clearing the four slots once costs nothing per pixel */
    /* and changes no output.                                               */
    for (c = 0; c < 4; c++)
    {   /* One slot per iteration. */
        arrValue[c] = 0;
    }

    for (i = 0; i < uPixels; i++)
    {   /* One pixel per iteration. */
        for (c = 0; c < iChannels; c++)
        {   /* One channel per iteration, narrowed to 8 bits if wide. */
            if (pSrc16 != NULL)
            {   /* The high byte. */
                arrValue[c] = pSrc16[(i * (size_t)iChannels) + (size_t)c] >> 8;
            }
            else
            {   /* Already a byte. */
                arrValue[c] = pSrc8[(i * (size_t)iChannels) + (size_t)c];
            }
        }

        if (iChannels <= 2)
        {   /* Grey (and alpha, if two channels). */
            pRgba[(i * 4)]     = (unsigned char)arrValue[0];
            pRgba[(i * 4) + 1] = (unsigned char)arrValue[0];
            pRgba[(i * 4) + 2] = (unsigned char)arrValue[0];

            if (iChannels == 2)
            {   /* Its own alpha. */
                pRgba[(i * 4) + 3] = (unsigned char)arrValue[1];
            }
            else
            {   /* Opaque. */
                pRgba[(i * 4) + 3] = 255;
            }
        }
        else
        {   /* RGB (and alpha, if four channels). */
            pRgba[(i * 4)]     = (unsigned char)arrValue[0];
            pRgba[(i * 4) + 1] = (unsigned char)arrValue[1];
            pRgba[(i * 4) + 2] = (unsigned char)arrValue[2];

            if (iChannels == 4)
            {   /* Its own alpha. */
                pRgba[(i * 4) + 3] = (unsigned char)arrValue[3];
            }
            else
            {   /* Opaque. */
                pRgba[(i * 4) + 3] = 255;
            }
        }
    }
}

/*--------------------------------------------------------------------------*/
/* Public entry points.                                                     */
/*--------------------------------------------------------------------------*/

/*--------------------------------------------------------------------------*/
/* PNG_Free:                                                                */
/*                                                                          */
/* Frees an image's RGBA buffer and returns it to the empty state (NULL     */
/* pixels, 0 by 0).  Safe on an image that is already empty, and so safe to */
/* call twice or on one whose decode failed: free(NULL) does nothing, and   */
/* the zeroed fields make the second call see an empty image.               */
/*                                                                          */
/* Arguments:                                                               */
/*     pImg : the image to release.                                         */
/*                                                                          */
/* Returns:                                                                 */
/*     void : *pImg is empty afterwards.                                    */
/*--------------------------------------------------------------------------*/

void PNG_Free(PNG_Image *pImg)
{
    /* free(NULL) is harmless, so an empty image needs no test. */
    free(pImg->PNGI_pRgba);

    /* Back to the empty state every other function starts from. */
    pImg->PNGI_pRgba   = NULL;
    pImg->PNGI_iWidth  = 0;
    pImg->PNGI_iHeight = 0;
}

/*--------------------------------------------------------------------------*/
/* PNG_DecodeMemory:                                                        */
/*                                                                          */
/* The decode, stage by stage as PngCodec.cs's PNG_TryDecode runs it:       */
/* gather the chunks; check the chunk / colour-type rules; size the stream  */
/* EXACTLY (per pass for Adam7) and inflate to that size; unfilter and      */
/* unpack into the file's samples (8 or 16 bits); resolve a palette or a    */
/* transparent colour when there is one; then convert to RGBA8 for this     */
/* program.  Every buffer is freed on every path.                           */
/*                                                                          */
/* Arguments:                                                               */
/*     pImg  : receives the image.                                          */
/*     pData : the file's bytes.                                            */
/*     uLen  : their count.                                                 */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged) with *pImg empty.                 */
/*--------------------------------------------------------------------------*/

int PNG_DecodeMemory(PNG_Image *pImg, const unsigned char *pData, size_t uLen)
{
    PNG_Header           hdr;                // the parsed IHDR
    const unsigned char *pPlte;              // PLTE body in the file, or NULL
    const unsigned char *pTrns;              // tRNS body in the file, or NULL
    size_t               uPlteLen;           // its length
    size_t               uTrnsLen;           // its length
    unsigned char       *pIdat;              // the joined zlib stream
    size_t               uIdatLen;           // its length
    unsigned char       *pRaw;               // the inflated scanlines
    size_t               uExpected;          // their exact length
    size_t               uPixels;            // width * height
    unsigned char       *pStage8;            // file samples, depths 1..8
    uint16_t            *pStage16;           // file samples, depth 16
    unsigned char       *pDecoded8;          // resolved channels, 8-bit (may be pStage8)
    uint16_t            *pDecoded16;         // resolved channels, 16-bit (may be pStage16)
    int                  arrColour[3];       // a tRNS transparent colour
    int                  iChannels;          // decoded channels
    int                  iRc;                // a stage's result

    /* Start empty, so every failure leaves the image empty. */
    pImg->PNGI_pRgba   = NULL;
    pImg->PNGI_iWidth  = 0;
    pImg->PNGI_iHeight = 0;

    /* STAGE 1: the container. */
    if (PNG_TryGatherChunks(pData, uLen, &hdr, &pIdat, &uIdatLen,
                            &pPlte, &uPlteLen, &pTrns, &uTrnsLen) != SUCCESS)
    {   /* Bad signature, structure or CRC (logged). */
        return(FAILURE);
    }

    if (PNG_TryCheckDecodeScope(&hdr, pPlte, uPlteLen, pTrns, uTrnsLen) != SUCCESS)
    {   /* An illegal chunk / colour-type combination (logged). */
        free(pIdat);
        return(FAILURE);
    }

    /* STAGE 2: exactly how many bytes the stream must inflate to - one     */
    /* filter byte per row plus the packed rows, summed per pass for Adam7. */
    if (hdr.PNGH_iInterlace == PNG_INTERLACE_ADAM7)
    {   /* Seven passes, some possibly absent. */
        uExpected = PNG_Adam7RawLength(&hdr);
    }
    else
    {   /* One image. */
        uExpected = (PNG_PackedRowBytes(&hdr, hdr.PNGH_iWidth) + 1) * (size_t)hdr.PNGH_iHeight;
    }

    pRaw = (unsigned char *)malloc(uExpected);

    if (pRaw == NULL)
    {   /* Out of memory. */
        LOG_Error("PNG: out of memory for %lu bytes of scanlines", (unsigned long)uExpected);
        free(pIdat);
        return(FAILURE);
    }

    iRc = PNG_ZlibDecompress(pIdat, uIdatLen, pRaw, uExpected);
    free(pIdat);

    if (iRc != SUCCESS)
    {   /* Not zlib, damaged, or the wrong amount of data (logged). */
        free(pRaw);
        return(FAILURE);
    }

    /* STAGE 3: unfilter and unpack into the file's samples. */
    uPixels   = (size_t)hdr.PNGH_iWidth * (size_t)hdr.PNGH_iHeight;
    iChannels = PNG_DecodedChannelCount(&hdr, (pTrns != NULL));
    pStage8   = NULL;
    pStage16  = NULL;

    if (hdr.PNGH_iBitDepth == 16)
    {   /* Wide samples. */
        pStage16 = (uint16_t *)malloc(uPixels * (size_t)hdr.PNGH_iSamplesPerPixel * sizeof(uint16_t));
    }
    else
    {   /* Byte samples. */
        pStage8 = (unsigned char *)malloc(uPixels * (size_t)hdr.PNGH_iSamplesPerPixel);
    }

    if ((pStage8 == NULL) && (pStage16 == NULL))
    {   /* Out of memory. */
        LOG_Error("PNG: out of memory for a %dx%d image", hdr.PNGH_iWidth, hdr.PNGH_iHeight);
        free(pRaw);
        return(FAILURE);
    }

    if (hdr.PNGH_iInterlace == PNG_INTERLACE_ADAM7)
    {   /* Seven sub-images, each unfiltered then scattered. */
        iRc = PNG_TryDeinterlace(pRaw, &hdr, pStage8, pStage16);
    }
    else
    {   /* One image. */
        iRc = PNG_TryUnfilterImage(pRaw, &hdr, hdr.PNGH_iWidth, hdr.PNGH_iHeight,
                                   (int)PNG_PackedRowBytes(&hdr, hdr.PNGH_iWidth), pStage8, pStage16);
    }

    free(pRaw);

    if (iRc != SUCCESS)
    {   /* A bad filter type (logged). */
        free(pStage8);
        free(pStage16);
        return(FAILURE);
    }

    /* STAGE 4: resolve a palette or a transparent colour; otherwise the   */
    /* file's samples ARE the channels and no second buffer is needed.     */
    pDecoded8  = pStage8;
    pDecoded16 = pStage16;

    if (hdr.PNGH_bIsPalettised != FALSE)
    {   /* Indices to colours (palettes are never 16-bit). */
        pDecoded8 = (unsigned char *)malloc(uPixels * (size_t)iChannels);

        if ((pDecoded8 == NULL) ||
            (PNG_TryExpandPalette(pStage8, uPixels, pPlte, uPlteLen, pTrns, uTrnsLen,
                                  iChannels, pDecoded8) != SUCCESS))
        {   /* No memory, or an index past the palette (logged if so). */
            if (pDecoded8 == NULL)
            {   /* The allocation failed: the one case not yet logged. */
                LOG_Error("PNG: out of memory expanding the palette");
            }

            free(pDecoded8);
            free(pStage8);
            return(FAILURE);
        }

        free(pStage8);
        pStage8 = NULL;
    }
    else if (pTrns != NULL)
    {   /* Grey or RGB naming a transparent colour: one more channel. */
        PNG_ReadTransparentColour(&hdr, pTrns, arrColour);

        if (pStage16 != NULL)
        {   /* 16-bit samples: the copy with its alpha channel is 16-bit too. */
            pDecoded16 = (uint16_t *)malloc(uPixels * (size_t)iChannels * sizeof(uint16_t));
        }
        else
        {   /* Samples of 8 bits or fewer, already widened to bytes. */
            pDecoded8 = (unsigned char *)malloc(uPixels * (size_t)iChannels);
        }

        if ((pDecoded8 == NULL) && (pDecoded16 == NULL))
        {   /* Out of memory. */
            LOG_Error("PNG: out of memory applying tRNS");
            free(pStage8);
            free(pStage16);
            return(FAILURE);
        }

        /* One of the pair now holds the new buffer; the other still holds    */
        /* the stage pointer of the OTHER width from the assignment above,   */
        /* which is already NULL, because only one stage width is ever       */
        /* allocated.  It is set to NULL again here so the pairing           */
        /* PNG_ApplyTransparentColour relies on - one source and one         */
        /* destination, of the same width - is stated where it is used.      */
        if (pStage16 != NULL)
        {   /* The wide source; pDecoded8 is unused. */
            pDecoded8 = NULL;
        }
        else
        {   /* The byte source; pDecoded16 is unused. */
            pDecoded16 = NULL;
        }

        PNG_ApplyTransparentColour(pStage8, pStage16, uPixels, hdr.PNGH_iSamplesPerPixel, arrColour,
                                   pDecoded8, pDecoded16);
        free(pStage8);
        free(pStage16);
        pStage8  = NULL;
        pStage16 = NULL;
    }
    else
    {   /* Nothing to resolve: the stage buffer is the decoded image. */
    }

    /* STAGE 5: to RGBA8. */
    pImg->PNGI_pRgba = (unsigned char *)malloc(uPixels * 4);

    if (pImg->PNGI_pRgba == NULL)
    {   /* Out of memory. */
        LOG_Error("PNG: out of memory for a %dx%d image", hdr.PNGH_iWidth, hdr.PNGH_iHeight);
        free(pDecoded8);
        free(pDecoded16);
        return(FAILURE);
    }

    PNG_ToRgba8(pDecoded8, pDecoded16, uPixels, iChannels, pImg->PNGI_pRgba);
    free(pDecoded8);
    free(pDecoded16);

    pImg->PNGI_iWidth  = hdr.PNGH_iWidth;
    pImg->PNGI_iHeight = hdr.PNGH_iHeight;

    /* Decoded, verified and converted. */
    return(SUCCESS);
}

/*--------------------------------------------------------------------------*/
/* PNG_LoadFile:                                                            */
/*                                                                          */
/* Reads a PNG file into memory whole and hands it to PNG_DecodeMemory.     */
/* The file is measured first so one allocation of the right size takes    */
/* it, and a file over PNG_MAX_FILE_BYTES is refused before anything is     */
/* allocated - a panel image is tens of kilobytes, so a huge file is a      */
/* wrong path, not art.  Whatever fails, the decoder's own reason (if it    */
/* got that far) is followed by a line naming the file, so the person       */
/* reading stderr knows which of several images was at fault.               */
/*                                                                          */
/* Arguments:                                                               */
/*     pImg  : receives the image; emptied first.                           */
/*     sPath : the file to read.                                            */
/*                                                                          */
/* Returns:                                                                 */
/*     int : SUCCESS, or FAILURE (logged with the path) with *pImg empty.   */
/*--------------------------------------------------------------------------*/

int PNG_LoadFile(PNG_Image *pImg, const char *sPath)
{
    FILE          *pFile;                    // the open file
    long           lSize;                    // its size
    unsigned char *pData;                    // its contents
    size_t         uRead;                    // bytes read
    int            iRc;                      // the decoder's result

    /* Start empty, so every failure below leaves the image empty. */
    pImg->PNGI_pRgba   = NULL;
    pImg->PNGI_iWidth  = 0;
    pImg->PNGI_iHeight = 0;

    /* Binary mode: the bytes must arrive exactly as stored. */
    pFile = fopen(sPath, "rb");

    if (pFile == NULL)
    {   /* Missing, or no permission. */
        LOG_Error("cannot open PNG '%s'", sPath);
        return(FAILURE);
    }

    /* Measure by seeking to the end, then back to the start. */
    lSize = -1;

    if (fseek(pFile, 0L, SEEK_END) == 0)
    {   /* At the end: the position is the size. */
        lSize = ftell(pFile);
    }

    if ((lSize < 0) || (fseek(pFile, 0L, SEEK_SET) != 0))
    {   /* Not a seekable regular file. */
        LOG_Error("cannot read PNG '%s'", sPath);
        fclose(pFile);
        return(FAILURE);
    }

    if ((lSize == 0) || (lSize > PNG_MAX_FILE_BYTES))
    {   /* Empty, or far larger than any panel image. */
        LOG_Error("PNG '%s' is %ld bytes; it must be 1 to %ld", sPath, lSize, (long)PNG_MAX_FILE_BYTES);
        fclose(pFile);
        return(FAILURE);
    }

    /* One buffer for the whole file, filled by one read. */
    pData = (unsigned char *)malloc((size_t)lSize);

    if (pData == NULL)
    {   /* Out of memory. */
        LOG_Error("out of memory reading PNG '%s'", sPath);
        fclose(pFile);
        return(FAILURE);
    }

    uRead = fread(pData, 1, (size_t)lSize, pFile);
    fclose(pFile);

    if (uRead != (size_t)lSize)
    {   /* A short read. */
        LOG_Error("cannot read PNG '%s' (short read)", sPath);
        free(pData);
        return(FAILURE);
    }

    /* Decode; the file's bytes are not needed afterwards either way. */
    iRc = PNG_DecodeMemory(pImg, pData, (size_t)lSize);
    free(pData);

    if (iRc != SUCCESS)
    {   /* The decoder named the problem; say which file. */
        LOG_Error("cannot use PNG '%s'", sPath);
        return(FAILURE);
    }

    /* Loaded and decoded. */
    return(SUCCESS);
}
