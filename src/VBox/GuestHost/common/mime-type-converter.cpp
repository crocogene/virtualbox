/* $Id: mime-type-converter.cpp 114779 2026-07-26 01:05:00Z knut.osmundsen@oracle.com $ */
/** @file
 * Common code for mime-type data conversion.
 *
 * This code supposed to be shared between Shared Clipboard and Drag-And-Drop
 * services. The main purpose is to convert data into and from VirtualBox
 * internal clipboard representation and host/guest specific format.
 */

/*
 * Copyright (C) 2006-2025 Oracle and/or its affiliates.
 *
 * This file is part of VirtualBox base platform packages, as
 * available from https://www.virtualbox.org.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation, in version 3 of the
 * License.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses>.
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */


/*********************************************************************************************************************************
*   Header Files                                                                                                                 *
*********************************************************************************************************************************/
#include <VBox/GuestHost/mime-type-converter.h>
#include <VBox/GuestHost/clipboard-helper.h>

#include <iprt/string.h>
#include <iprt/err.h>
#include <iprt/utf16.h>
#include <iprt/mem.h>
#include <iprt/log.h>
#include <iprt/asm.h>
#include <iprt/crc.h>
#include <iprt/formats/bmp.h>
#include <zlib.h>


/*********************************************************************************************************************************
*   Structures and Typedefs                                                                                                      *
*********************************************************************************************************************************/
/**
 * Generic data converter function.
 *
 * @returns IPRT status code.
 * @param   pvBufIn     Input data buffer.
 * @param   cbBufIn     The size of input data.
 * @param   ppvBufOut   Where to return pointer to the converted data on
 *                      success.  This must be freed by the caller.
 * @param   pcbBufOut   Where to return the size of the converted data on success.
 */
typedef DECLCALLBACKTYPE(int, FNVBFMTCONVERTOR, (void const *pvBufIn, size_t cbBufIn, void **ppvBufOut, size_t *pcbBufOut));
/** Pointer to a generic data converter function. */
typedef FNVBFMTCONVERTOR *PFNVBFMTCONVERTOR;



/**
 * @callback_method_impl{FNVBFMTCONVERTOR,
 *  A helper function that converts an UTF-8 (LF) string into VBox UTF-16 (CRLF).}
 *
 * @note    Blindly ASSUMES input is using LF as EOL, not CRLF (like the output).
 */
static DECLCALLBACK(int) vbghMimeCvtUtf8ToVBox(void const *pvBufIn, size_t cbBufIn, void **ppvBufOut, size_t *pcbBufOut)
{
    const char * const pszSrc  = (const char *)pvBufIn;
    size_t             cwcDst  = 0;
    PRTUTF16           pwszDst = NULL;
    int rc = ShClHlpConvUtf8LFToUtf16CRLF(pszSrc, cbBufIn, &pwszDst, &cwcDst);
    if (RT_SUCCESS(rc))
    {
        *ppvBufOut = pwszDst;
        *pcbBufOut = (cwcDst + 1) * sizeof(RTUTF16); /* (The terminator is included for VBox string data.) */
    }
    else
        LogRel(("%s: ShClHlpConvUtf8LFToUtf16CRLF failed: %Rrc\n", __func__, rc));
    return rc;
}

/**
 * @callback_method_impl{FNVBFMTCONVERTOR,
 *  A helper function that converts VBox UTF-16 (CRLF) string into UTF-8 (LF)}
 *
 * @note The returned data size excludes the string terminator.
 */
static DECLCALLBACK(int) vbghMimeCvtUtf8FromVBox(void const *pvBufIn, size_t cbBufIn, void **ppvBufOut, size_t *pcbBufOut)
{
    PCRTUTF16 const pwszBufIn = (PCRTUTF16)pvBufIn;
    size_t const    cwcBufIn  = cbBufIn / sizeof(RTUTF16);
    int rc = RTUtf16ValidateEncodingEx(pwszBufIn, cwcBufIn,
                                       RTSTR_VALIDATE_ENCODING_ZERO_TERMINATED | RTSTR_VALIDATE_ENCODING_EXACT_LENGTH);
    if (RT_SUCCESS(rc))
    {
#if 0
        size_t cbDst = 0;
        rc = ShClHlpUtf16LenUtf8(pwszBufIn, cwcBufIn, &cbDst);
        if (RT_SUCCESS(rc))
        {
            cbDst++; /* Add space for '\0'. */

            char *pszDst = (char *)RTMemAllocZ(cbDst);
            if (pszDst)
            {
                size_t cbActualSansTerm = 0;
                rc = ShClHlpConvUtf16CRLFToUtf8LF(pwszBufIn, cwcBufIn, pszDst, cbDst, &cbActualSansTerm);
                if (RT_SUCCESS(rc))
                {
                    *pcbBufOut = cbActualSansTerm;
                    *ppvBufOut = pszDst;
                }
            }
            else
            {
                LogRel(("%s: failed to allocate %#zx bytes!\n", __func__, cbDst));
                rc = VERR_NO_MEMORY;
            }
        }
#else
        char  *pszDst           = NULL;
        size_t cbActualSansTerm = 0;
        rc = ShClHlpConvUtf16CRLFToUtf8LFA(pwszBufIn, cwcBufIn, &pszDst, &cbActualSansTerm);
        if (RT_SUCCESS(rc))
        {
            *pcbBufOut = cbActualSansTerm;
            *ppvBufOut = pszDst;
        }
#endif
    }
    return rc;
}

/**
 * @callback_method_impl{FNVBFMTCONVERTOR,
 *  A helper function that converts an Latin-1 (LF) string into VBox UTF-16 (CRLF).}
 *
 * @note    Blindly ASSUMES input is using LF as EOL, not CRLF (like the output).
 */
static DECLCALLBACK(int) vbghMimeCvtLatin1ToVBox(void const *pvBufIn, size_t cbBufIn, void **ppvBufOut, size_t *pcbBufOut)
{
    size_t   cwcDst  = 0;
    PRTUTF16 pswzDst = NULL;
    int rc = ShClHlpConvLatin1LFToUtf16CRLF((const char *)pvBufIn, cbBufIn, &pswzDst, &cwcDst);
    if (RT_SUCCESS(rc))
    {
        *ppvBufOut = pswzDst;
        *pcbBufOut = (cwcDst + 1) * sizeof(RTUTF16);  /* (The terminator is included for VBox string data.) */
    }
    else
        LogRel(("%s: ShClHlpConvLatin1LFToUtf16CRLF failed: %Rrc\n", __func__, rc));

    return rc;
}

/**
 * @callback_method_impl{FNVBFMTCONVERTOR,
 *  A helper function that converts VBox UTF-16 (CRLF) string into Latin-1 (LF)}
 *
 * @note The returned data size excludes the string terminator.
 */
static DECLCALLBACK(int) vbghMimeCvtLatin1FromVBox(void const *pvBufIn, size_t cbBufIn, void **ppvBufOut, size_t *pcbBufOut)
{
    PCRTUTF16 const pwszBufIn = (PCRTUTF16)pvBufIn;
    size_t const    cwcBufIn  = cbBufIn / sizeof(RTUTF16);
    int rc = RTUtf16ValidateEncodingEx(pwszBufIn, cwcBufIn,
                                       RTSTR_VALIDATE_ENCODING_ZERO_TERMINATED | RTSTR_VALIDATE_ENCODING_EXACT_LENGTH);
    if (RT_SUCCESS(rc))
    {
        /*
         * Manual conversion to latin-1, with stuff that cannot be encoded escaped '\uxxxxx' style.
         */
        /* 1. calculate the output size. */
        size_t    cchLatin1 = 0;
        PCRTUTF16 pwsz      = pwszBufIn;
        RTUNICP   uc;
        while ((uc = RTUtf16GetCp(pwsz)) != 0)
            if (uc < 0x100)
            {
                cchLatin1++;
                pwsz++;
                if (uc == '\r' && *pwsz == '\n')
                    pwsz++;
            }
            else
            {
                AssertReturn(uc != RTUNICP_INVALID, VERR_INVALID_UTF16_ENCODING);
                cchLatin1 += sizeof("\\uxxxx") - 1;
                if (uc > 0xffff)
                {
                    cchLatin1 += 1;
                    if (uc > 0xfffff)
                    {
                        cchLatin1 += 1;
                        Assert(uc <= 0x10ffff);
                    }
                }
                pwsz = RTUtf16NextCp(pwsz);
            }

        /* 2. allocate the output buffer. */
        char * const pszDst = (char *)RTMemAllocZ(cchLatin1 + 1);
        AssertLogRelReturn(pszDst, VERR_NO_MEMORY);

        /* 3. do the actual conversion. */
        rc = VINF_SUCCESS;
        pwsz = pwszBufIn;
        size_t offDst = 0;
        while ((uc = RTUtf16GetCp(pwsz)) != 0)
            if (uc < 0x100)
            {
                AssertBreakStmt(offDst < cchLatin1, rc = VINF_BUFFER_OVERFLOW);
                if (uc != '\r' || pwsz[1] != '\n')
                {
                    pszDst[offDst++] = (char)uc;
                    pwsz++;
                }
                else
                {
                    pszDst[offDst++] = '\n';
                    pwsz += 2;
                }
            }
            else
            {
                AssertReturnStmt(uc != RTUNICP_INVALID, RTMemFree(pszDst), VERR_INVALID_UTF16_ENCODING);
                Assert(uc <= 0x10ffff);
                AssertBreakStmt(offDst + (uc <= 0xffff ? 6 : uc <= 0xfffff ? 6+1 : 6+2) <= cchLatin1, VERR_BUFFER_OVERFLOW);

                pszDst[offDst++] = '\\';
                pszDst[offDst++] = 'u';
                static char const s_szDigits[] = "0123456789abcdef";
                if ((uc >> 20) & 0xf)
                    pszDst[offDst++] = s_szDigits[(uc >> 20) & 0xf];
                if ((uc >> 16) & 0xff)
                    pszDst[offDst++] = s_szDigits[(uc >> 16) & 0xf];
                pszDst[offDst++] = s_szDigits[(uc >> 12) & 0xf];
                pszDst[offDst++] = s_szDigits[(uc >>  8) & 0xf];
                pszDst[offDst++] = s_szDigits[(uc >>  4) & 0xf];
                pszDst[offDst++] = s_szDigits[ uc        & 0xf];

                pwsz = RTUtf16NextCp(pwsz);
                rc = VWRN_NO_TRANSLATION;
            }
        pszDst[offDst] = '\0';

        /* 4. set the return values. */
        *ppvBufOut = pszDst;
        *pcbBufOut = offDst;
    }
    else
        LogRel(("%s: RTUtf16ValidateEncodingEx failed: %Rrc\n", __func__, rc));

    return rc;
}

/**
 * @callback_method_impl{FNVBFMTCONVERTOR,
 *  A helper function that converts  X11/Wayland HTML to VBox HTML (both UTF-8).}
 */
static DECLCALLBACK(int) vbghMimeCvtUtf8HtmlToVBox(void const *pvBufIn, size_t cbBufIn, void **ppvBufOut, size_t *pcbBufOut)
{
    /*
     * Expecting UTF-8 input here.  Validate that this is the case and do a simple
     * passthru to VBox, including the terminator in the output length.
     */
    char const * const pszSrc = (char const *)pvBufIn;
    size_t             cchSrc = 0;
    int rc = RTStrLenAndValidateEncoding(pszSrc, cbBufIn, 0, NULL, &cchSrc);
    if (RT_SUCCESS(rc))
    {
        char * const pszDst = (char *)RTMemAlloc(cchSrc + 1 /* '\0' */);
        if (pszDst)
        {
            memcpy(pszDst, pvBufIn, cchSrc);
            pszDst[cchSrc] = '\0';

            *ppvBufOut = pszDst;
            *pcbBufOut = cchSrc + 1 /* '\0' */;
        }
        else
        {
            LogRel(("%s: Failed to allocate %#zx bytes!\n", __func__, cchSrc + 1));
            rc = VERR_NO_MEMORY;
        }
    }
    else
        LogRel(("%s: RTStrValidateEncodingEx failed: %Rrc\n", __func__, rc));
    return rc;
}

/**
 * @callback_method_impl{FNVBFMTCONVERTOR,
 *  A helper function that converts X11/Wayland HTML to VBox HTML (UTF-8).}
 *
 * @note This is a generic version where the exact input charset isn't
 *       necessarily fixed.
 */
static DECLCALLBACK(int) vbghMimeCvtHtmlToVBox(void const *pvBufIn, size_t cbBufIn, void **ppvBufOut, size_t *pcbBufOut)
{
    /*
     * Older Firefox geared towards the X11 clipboard (like version 61.0.2) will
     * put UTF-16LE with a BOM on the clipboard as 'text/html' instead of UTF-8.
     *
     * Apparently, according to the X11 code, OpenOffice/LibreOffset might have
     * been doing the same. This has not verified.
     */
    int rc;
    const uint8_t *pabSrc = (const uint8_t *)pvBufIn;
    if (   cbBufIn >= sizeof(RTUTF16)
        && (   (pabSrc[0] == 0xff && pabSrc[1] == 0xfe) /* little endian BOM */
            || (pabSrc[0] == 0xfe && pabSrc[1] == 0xff) /* big endian BOM */))
    {
        bool const fLittleEndian = pabSrc[0] == 0xff;
        LogRel2(("%s: converting UTF-16%cE encoded HTML data into VBox format...\n", __func__, fLittleEndian ? 'L': 'B'));
        PCRTUTF16 const pwszSrc = (PCRTUTF16)pvBufIn + 1;
        size_t    const cwcSrc  = RTUtf16NLen(pwszSrc, cbBufIn / sizeof(RTUTF16) - 1);

        size_t cchDst = 0;
        rc = fLittleEndian
           ? RTUtf16LittleCalcUtf8LenEx(pwszSrc, cwcSrc, &cchDst)
           : RTUtf16BigCalcUtf8LenEx(pwszSrc, cwcSrc, &cchDst);  /* (validates the UTF-16 encoding) */
        if (RT_SUCCESS(rc))
        {
            char *pszDst = (char *)RTMemAllocZ(cchDst + 1);
            if (pszDst)
            {
                rc = fLittleEndian
                   ? RTUtf16LittleToUtf8Ex(pwszSrc, cwcSrc, &pszDst, cchDst + 1, &cchDst)
                   : RTUtf16BigToUtf8Ex(pwszSrc, cwcSrc, &pszDst, cchDst + 1, &cchDst);
                if (RT_SUCCESS(rc))
                {
                    *ppvBufOut = pszDst;
                    *pcbBufOut = cchDst + 1;
                }
                else
                {
                    LogRel(("%s: RTUtf16%sToUtf8Ex failed: %Rrc!\n", __func__, fLittleEndian ? "Little" : "Big", rc));
                    RTMemFree(pszDst);
                }
            }
            else
            {
                LogRel(("%s: Failed to allocate %#zx bytes!\n", __func__, cchDst + 1));
                rc = VERR_NO_MEMORY;
            }
        }
        else
            LogRel(("%s: RTUtf16%sCalcUtf8LenEx failed: %Rrc\n", __func__, fLittleEndian ? "Little" : "Big", rc));
    }
    else
    {
        LogRel2(("%s: converting UTF-8 encoded HTML data into VBox format...\n", __func__));
        rc = vbghMimeCvtUtf8HtmlToVBox(pvBufIn, cbBufIn, ppvBufOut, pcbBufOut);
    }

    return rc;
}

/**
 * @callback_method_impl{FNVBFMTCONVERTOR,
 *  A helper function that converts VBox a HTML string to X11/Wayland (both UTF-8).}
 *
 * @note The only difference is that the returned data size excludes the
 *       string terminator.  We are with the input in that regard.
 */
static DECLCALLBACK(int) vbghMimeCvtHtmlFromVBox(void const *pvBufIn, size_t cbBufIn, void **ppvBufOut, size_t *pcbBufOut)
{
    /*
     * This is basically a passthru, just making sure to not include the
     * terminator in the output data size and that the input size is the
     * length of the string (though we don't require it to be terminated).
     */
    const char * const pszSrc = (const char *)pvBufIn;
    size_t             cchSrc = 0;
    int rc = RTStrLenAndValidateEncoding(pszSrc, cbBufIn, 0 /*fFlags*/, NULL, &cchSrc);
    if (RT_SUCCESS(rc))
    {
        if (   cchSrc + 1 == cbBufIn
            || cchSrc     == cbBufIn)
        {
            char * const pszDst = (char *)RTMemAlloc(cchSrc + 1);
            if (pszDst)
            {
                memcpy(pszDst, pszSrc, cchSrc);
                pszDst[cchSrc] = '\0';

                *ppvBufOut = pszDst;
                *pcbBufOut = cchSrc;
            }
            else
            {
                LogRel(("%s: Failed to allocate %#zx bytes!\n", __func__, cchSrc + 1));
                rc = VERR_NO_MEMORY;
            }
        }
        else
        {
            LogRel(("%s: VBox string is too short! cbBufIn=%#zx, but cchSrc=%#zx\n", __func__, cbBufIn, cchSrc));
            rc = VERR_BUFFER_UNDERFLOW;
        }
    }
    else
        LogRel(("%s: RTStrLenAndValidateEncoding failed: %Rrc\n", __func__, rc));
    return rc;
}

/**
 * @callback_method_impl{FNVBFMTCONVERTOR,
 *  A helper function that converts X11/Wayland BMP image data to what VBox desires (DIB). }
 */
static DECLCALLBACK(int) vbghMimeCvtBmpToVBox(void const *pvBufIn, size_t cbBufIn, void **ppvBufOut, size_t *pcbBufOut)
{
    const void *pvBufOutTmp = NULL;
    size_t      cbBufOutTmp = 0;
    int rc = ShClHlpBmpGetDib(pvBufIn, cbBufIn, &pvBufOutTmp, &cbBufOutTmp);
    if (RT_SUCCESS(rc))
    {
        void * const pvBuf = RTMemDup(pvBufOutTmp, cbBufOutTmp);
        if (pvBuf)
        {
            *ppvBufOut = pvBuf;
            *pcbBufOut = cbBufOutTmp;
        }
        else
        {
            LogRel(("%s: Failed to allocate %#zx bytes!\n", __func__, cbBufOutTmp));
            rc = VERR_NO_MEMORY;
        }
    }
    else
        LogRel(("%s: vbghMimeCvtBmpToVBox (cbBufIn=%#zx) failed: %Rrc\n", __func__, cbBufIn, rc));
    return rc;
}

/**
 * @callback_method_impl{FNVBFMTCONVERTOR,
 *  A helper function that converts VBox image date (DIB) to X11/Wayland BMP. }
 */
static DECLCALLBACK(int) vbghMimeCvtBmpFromVBox(void const *pvBufIn, size_t cbBufIn, void **ppvBufOut, size_t *pcbBufOut)
{
    return ShClHlpDibToBmp(pvBufIn, cbBufIn, ppvBufOut, pcbBufOut);
}


/*********************************************************************************************************************************
*   PNG support (image/png <-> VBOX_SHCL_FMT_BITMAP, DIB)                                                                        *
*********************************************************************************************************************************/

/** The PNG file signature. */
static uint8_t const g_abMimePngSignature[8] = { 0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a };

/** Maximum PNG IDAT / decoded pixel buffer size we accept (512 MiB). */
#define VBGH_MIME_PNG_MAX_DATA (_1M * 512)

/** Maximum PNG / DIB image dimensions we accept. */
#define VBGH_MIME_PNG_MAX_DIMENSION UINT32_C(32767)

/** Growable byte buffer. */
typedef struct VBGHMIMEBUF
{
    /** The buffer (NULL if nothing allocated yet). */
    uint8_t *pb;
    /** Number of bytes currently used. */
    size_t   cb;
    /** Number of bytes allocated. */
    size_t   cbAllocated;
} VBGHMIMEBUF;
/** Pointer to a growable byte buffer. */
typedef VBGHMIMEBUF *PVBGHMIMEBUF;

/**
 * Reads a big endian uint32_t.
 */
static uint32_t vbghMimePngGetU32BE(uint8_t const *pb)
{
    return ((uint32_t)pb[0] << 24) | ((uint32_t)pb[1] << 16) | ((uint32_t)pb[2] << 8) | (uint32_t)pb[3];
}

/**
 * Reads a little endian uint32_t.
 */
static uint32_t vbghMimePngGetU32LE(uint8_t const *pb)
{
    return (uint32_t)pb[0] | ((uint32_t)pb[1] << 8) | ((uint32_t)pb[2] << 16) | ((uint32_t)pb[3] << 24);
}

/**
 * Writes a big endian uint32_t.
 */
static void vbghMimePngPutU32BE(uint8_t *pb, uint32_t u32)
{
    pb[0] = (uint8_t)(u32 >> 24);
    pb[1] = (uint8_t)(u32 >> 16);
    pb[2] = (uint8_t)(u32 >>  8);
    pb[3] = (uint8_t)u32;
}

/**
 * Appends data to a growable byte buffer.
 */
static int vbghMimeBufAppend(PVBGHMIMEBUF pBuf, void const *pvData, size_t cbData)
{
    if (pBuf->cb + cbData > pBuf->cbAllocated)
    {
        size_t cbNew = pBuf->cbAllocated ? pBuf->cbAllocated : _32K;
        while (cbNew < pBuf->cb + cbData)
        {
            if (cbNew > VBGH_MIME_PNG_MAX_DATA)
                return VERR_TOO_MUCH_DATA;
            cbNew *= 2;
        }
        uint8_t *pbNew = (uint8_t *)RTMemRealloc(pBuf->pb, cbNew);
        if (!pbNew)
            return VERR_NO_MEMORY;
        pBuf->pb          = pbNew;
        pBuf->cbAllocated = cbNew;
    }
    memcpy(&pBuf->pb[pBuf->cb], pvData, cbData);
    pBuf->cb += cbData;
    return VINF_SUCCESS;
}

/**
 * Releases a growable byte buffer.
 */
static void vbghMimeBufFree(PVBGHMIMEBUF pBuf)
{
    RTMemFree(pBuf->pb);
    pBuf->pb          = NULL;
    pBuf->cb          = 0;
    pBuf->cbAllocated = 0;
}

/**
 * Maps a zlib status code to an IPRT status code.
 */
static int vbghMimePngZlibErr(int rcZ)
{
    switch (rcZ)
    {
        case Z_MEM_ERROR:    return VERR_NO_MEMORY;
        case Z_BUF_ERROR:    return VERR_BUFFER_OVERFLOW;
        case Z_DATA_ERROR:   return VERR_INVALID_PARAMETER;
        case Z_STREAM_ERROR: return VERR_INVALID_STATE;
        default:             return VERR_INVALID_PARAMETER;
    }
}

/**
 * Grows a growable byte buffer, ensuring room for at least @a cbExtra more bytes.
 */
static int vbghMimeBufReserve(PVBGHMIMEBUF pBuf, size_t cbExtra)
{
    if (pBuf->cb + cbExtra > pBuf->cbAllocated)
    {
        size_t cbNew = pBuf->cbAllocated ? pBuf->cbAllocated : _32K;
        while (cbNew < pBuf->cb + cbExtra)
            cbNew *= 2;
        uint8_t *pbNew = (uint8_t *)RTMemRealloc(pBuf->pb, cbNew);
        if (!pbNew)
            return VERR_NO_MEMORY;
        pBuf->pb          = pbNew;
        pBuf->cbAllocated = cbNew;
    }
    return VINF_SUCCESS;
}

/**
 * The PNG Paeth predictor.
 */
static uint8_t vbghMimePngPaeth(int a, int b, int c)
{
    int const p  = a + b - c;
    int const pa = RT_ABS(p - a);
    int const pb = RT_ABS(p - b);
    int const pc = RT_ABS(p - c);
    if (pa <= pb && pa <= pc)
        return (uint8_t)a;
    if (pb <= pc)
        return (uint8_t)b;
    return (uint8_t)c;
}

/**
 * Appends a complete PNG chunk (length, type, data, CRC) to a growable buffer.
 */
static int vbghMimePngAppendChunk(PVBGHMIMEBUF pBuf, const char achType[4], void const *pvData, size_t cbData)
{
    uint8_t abTmp[4];
    size_t const offChunk = pBuf->cb;
    vbghMimePngPutU32BE(abTmp, (uint32_t)cbData);
    int rc = vbghMimeBufAppend(pBuf, abTmp, 4);
    if (RT_SUCCESS(rc))
    {
        rc = vbghMimeBufAppend(pBuf, achType, 4);
        if (RT_SUCCESS(rc) && cbData)
        {
            rc = vbghMimeBufAppend(pBuf, pvData, cbData);
        }
        if (RT_SUCCESS(rc))
        {
            /* Type and data are contiguous in the buffer now. */
            uint32_t const uCrc = RTCrc32(&pBuf->pb[offChunk + 4], 4 + cbData);
            vbghMimePngPutU32BE(abTmp, uCrc);
            rc = vbghMimeBufAppend(pBuf, abTmp, 4);
        }
    }
    return rc;
}

/**
 * Decodes a PNG image into a 32bpp BI_RGB Windows DIB (BITMAPINFOHEADER + BGRA pixels, bottom-up).
 *
 * Supports 8-bit grayscale (0), RGB (2), grayscale+alpha (4) and RGBA (6), all non-interlaced.
 */
static DECLCALLBACK(int) vbghMimeCvtPngToVBox(void const *pvBufIn, size_t cbBufIn, void **ppvBufOut, size_t *pcbBufOut)
{
    AssertPtrReturn(pvBufIn,   VERR_INVALID_POINTER);
    AssertReturn(cbBufIn,      VERR_INVALID_PARAMETER);
    AssertPtrReturn(ppvBufOut, VERR_INVALID_POINTER);
    AssertPtrReturn(pcbBufOut, VERR_INVALID_POINTER);

    *ppvBufOut = NULL;
    *pcbBufOut = 0;

    VBGHMIMEBUF   IdatBuf = { NULL, 0, 0 };
    uint8_t      *pbRaw  = NULL;
    uint8_t      *pbDib  = NULL;

    uint32_t uWidth     = 0;
    uint32_t uHeight    = 0;
    uint8_t  bDepth     = 0xff;
    uint8_t  bColor     = 0xff;
    uint8_t  bComp      = 0xff;
    uint8_t  bInterlace = 0xff;

    int rc;
    if (cbBufIn < sizeof(g_abMimePngSignature) || memcmp(pvBufIn, g_abMimePngSignature, sizeof(g_abMimePngSignature)) != 0)
        rc = VERR_INVALID_PARAMETER;
    else
    {
        /*
         * Walk the chunks, collecting IDAT data and the IHDR values.
         */
        uint8_t const * const pbIn = (uint8_t const *)pvBufIn;
        bool fSeenIhdr = false;
        bool fSeenIend = false;
        size_t off = sizeof(g_abMimePngSignature);
        rc = VINF_SUCCESS;
        while (off + 12 <= cbBufIn)
        {
            uint32_t const    cbChunk = vbghMimePngGetU32BE(&pbIn[off]);
            uint8_t const    *pbType  = &pbIn[off + 4];
            if (cbChunk > cbBufIn - off - 12)
            {
                rc = VERR_INVALID_PARAMETER;
                break;
            }
            if (memcmp(pbType, "IHDR", 4) == 0)
            {
                if (cbChunk != 13)
                {
                    rc = VERR_INVALID_PARAMETER;
                    break;
                }
                uWidth     = vbghMimePngGetU32BE(&pbIn[off + 8]);
                uHeight    = vbghMimePngGetU32BE(&pbIn[off + 12]);
                bDepth     = pbIn[off + 16];
                bColor     = pbIn[off + 17];
                bComp      = pbIn[off + 18];
                bInterlace = pbIn[off + 20];
                fSeenIhdr  = true;
            }
            else if (memcmp(pbType, "IDAT", 4) == 0)
            {
                rc = vbghMimeBufAppend(&IdatBuf, &pbIn[off + 8], cbChunk);
                if (RT_FAILURE(rc))
                    break;
            }
            else if (memcmp(pbType, "IEND", 4) == 0)
            {
                fSeenIend = true;
                break;
            }
            off += 12 + cbChunk;
        }
        if (RT_SUCCESS(rc))
        {
            if (!fSeenIhdr || !fSeenIend)
                rc = VERR_INVALID_PARAMETER;
            else if (bDepth != 8 || bComp != 0 || bInterlace != 0)
                rc = VERR_NOT_SUPPORTED;
            else if (bColor != 0 && bColor != 2 && bColor != 4 && bColor != 6)
                rc = VERR_NOT_SUPPORTED;
            else if (!uWidth || !uHeight || uWidth > VBGH_MIME_PNG_MAX_DIMENSION || uHeight > VBGH_MIME_PNG_MAX_DIMENSION)
                rc = VERR_INVALID_PARAMETER;
            else if (IdatBuf.cb == 0)
                rc = VERR_INVALID_PARAMETER;
        }
    }

    /*
     * Inflate the image data.
     */
    uint32_t cChannels;
    size_t   cbRowSrc;
    size_t   cbRaw;
    if (RT_SUCCESS(rc))
    {
        cChannels = bColor == 0 ? 1 : bColor == 2 ? 3 : bColor == 4 ? 2 : 4;
        cbRowSrc  = (size_t)uWidth * cChannels;
        cbRaw     = (size_t)uHeight * (cbRowSrc + 1);
        if (cbRaw > VBGH_MIME_PNG_MAX_DATA)
            rc = VERR_TOO_MUCH_DATA;
        else
        {
            pbRaw = (uint8_t *)RTMemAllocZ(cbRaw);
            if (!pbRaw)
                rc = VERR_NO_MEMORY;
            else
            {
                z_stream Zs;
                RT_ZERO(Zs);
                if (inflateInit2(&Zs, 15 /* zlib header, 32 KiB window */) != Z_OK)
                    rc = VERR_NO_MEMORY;
                else
                {
                    Zs.next_in   = (Bytef *)(void *)IdatBuf.pb; /* Cast away const, zlib doesn't modify it. */
                    Zs.avail_in  = (uInt)IdatBuf.cb;
                    Zs.next_out  = pbRaw;
                    Zs.avail_out = (uInt)cbRaw;
                    int rcZ;
                    do
                    {
                        rcZ = inflate(&Zs, Z_NO_FLUSH);
                    } while (   rcZ == Z_OK
                             && Zs.avail_out > 0
                             && Zs.avail_in  > 0);
                    if (rcZ == Z_STREAM_END)
                        rc = VINF_SUCCESS;
                    else if (rcZ == Z_OK)
                        rc = Zs.avail_out == 0 ? VINF_SUCCESS : VERR_INVALID_PARAMETER; /* Truncated image data. */
                    else
                        rc = vbghMimePngZlibErr(rcZ);
                    inflateEnd(&Zs);
                }
            }
        }
    }

    /*
     * Unfilter the rows (in place).
     */
    if (RT_SUCCESS(rc))
    {
        for (uint32_t y = 0; y < uHeight; y++)
        {
            uint8_t const bFilter = pbRaw[y * (cbRowSrc + 1)];
            uint8_t       *pbRow  = &pbRaw[y * (cbRowSrc + 1) + 1];
            uint8_t const *pbPrev = y ? &pbRaw[(y - 1) * (cbRowSrc + 1) + 1] : NULL;
            if (bFilter > 4)
            {
                rc = VERR_INVALID_PARAMETER;
                break;
            }
            if (bFilter != 0)
                for (size_t x = 0; x < cbRowSrc; x++)
                {
                    int const a = x >= cChannels ? pbRow[x - cChannels] : 0;
                    int const b = pbPrev ? pbPrev[x] : 0;
                    int const c = pbPrev && x >= cChannels ? pbPrev[x - cChannels] : 0;
                    switch (bFilter)
                    {
                        case 1: pbRow[x] = (uint8_t)(pbRow[x] + a); break;
                        case 2: pbRow[x] = (uint8_t)(pbRow[x] + b); break;
                        case 3: pbRow[x] = (uint8_t)(pbRow[x] + ((a + b) >> 1)); break;
                        default: pbRow[x] = (uint8_t)(pbRow[x] + vbghMimePngPaeth(a, b, c)); break;
                    }
                }
        }
    }

    /*
     * Convert to a 32bpp BI_RGB DIB, bottom-up.
     */
    if (RT_SUCCESS(rc))
    {
        uint32_t const cbRowDst = uWidth * 4;
        size_t const   cbDib    = BMP_HDR_SIZE_WIN3X + (size_t)cbRowDst * uHeight;
        pbDib = (uint8_t *)RTMemAllocZ(cbDib);
        if (!pbDib)
            rc = VERR_NO_MEMORY;
        else
        {
            BMPWIN3XINFOHDR *pHdr = (BMPWIN3XINFOHDR *)pbDib;
            pHdr->cbSize         = RT_H2LE_U32(BMP_HDR_SIZE_WIN3X);
            pHdr->uWidth         = RT_H2LE_U32(uWidth);
            pHdr->uHeight        = RT_H2LE_U32(uHeight);
            pHdr->cPlanes        = RT_H2LE_U16(1);
            pHdr->cBits          = RT_H2LE_U16(32);
            pHdr->enmCompression = RT_H2LE_U32(BMP_COMPRESSION_TYPE_NONE);
            pHdr->cbSizeImage    = RT_H2LE_U32(cbRowDst * uHeight);

            for (uint32_t y = 0; y < uHeight; y++)
            {
                uint8_t const *pbSrc = &pbRaw[y * (cbRowSrc + 1) + 1];
                uint8_t       *pbDst = &pbDib[BMP_HDR_SIZE_WIN3X + (size_t)(uHeight - 1 - y) * cbRowDst];
                for (uint32_t x = 0; x < uWidth; x++)
                {
                    uint8_t const *pbS = &pbSrc[x * cChannels];
                    uint8_t       *pbD = &pbDst[x * 4];
                    if (bColor == 0 || bColor == 4)
                    {
                        /* Grayscale (optionally with an alpha channel we drop). */
                        pbD[0] = pbD[1] = pbD[2] = pbS[0];
                    }
                    else
                    {
                        /* R, G, B -> B, G, R. */
                        pbD[0] = pbS[2];
                        pbD[1] = pbS[1];
                        pbD[2] = pbS[0];
                    }
                    pbD[3] = 0xff;
                }
            }

            *ppvBufOut = pbDib;
            pbDib      = NULL; /* Ownership transferred. */
            *pcbBufOut = cbDib;
        }
    }

    vbghMimeBufFree(&IdatBuf);
    RTMemFree(pbRaw);
    RTMemFree(pbDib);

    if (RT_FAILURE(rc))
        LogRel(("%s: Converting PNG (cbBufIn=%#zx) to DIB failed: %Rrc\n", __func__, cbBufIn, rc));
    return rc;
}

/**
 * Encodes a Windows DIB (BITMAPINFOHEADER, 24bpp or 32bpp BI_RGB / standard BI_BITFIELDS)
 * as an RGBA PNG image.
 */
static DECLCALLBACK(int) vbghMimeCvtPngFromVBox(void const *pvBufIn, size_t cbBufIn, void **ppvBufOut, size_t *pcbBufOut)
{
    AssertPtrReturn(pvBufIn,   VERR_INVALID_POINTER);
    AssertReturn(cbBufIn,      VERR_INVALID_PARAMETER);
    AssertPtrReturn(ppvBufOut, VERR_INVALID_POINTER);
    AssertPtrReturn(pcbBufOut, VERR_INVALID_POINTER);

    *ppvBufOut = NULL;
    *pcbBufOut = 0;

    uint8_t      *pbRaw  = NULL;
    VBGHMIMEBUF   ZipBuf = { NULL, 0, 0 };

    int rc = VINF_SUCCESS;
    if (cbBufIn < sizeof(BMPWIN3XINFOHDR))
        rc = VERR_INVALID_PARAMETER;
    else
    {
        const BMPWIN3XINFOHDR *pHdr = (const BMPWIN3XINFOHDR *)pvBufIn;
        uint32_t const cbHdr       = RT_LE2H_U32(pHdr->cbSize);
        uint32_t const uWidth      = RT_LE2H_U32(pHdr->uWidth);
        int32_t  const iHeight     = (int32_t)RT_LE2H_U32(pHdr->uHeight);
        uint32_t const uHeight     = iHeight == INT32_MIN ? UINT32_C(0xffffffff)
                                   : iHeight > 0 ? (uint32_t)iHeight : (uint32_t)-iHeight;
        uint16_t const cBits       = RT_LE2H_U16(pHdr->cBits);
        uint32_t const enmComp     = RT_LE2H_U32(pHdr->enmCompression);
        bool     const fBottomUp   = iHeight > 0;

        if (   cbHdr != BMP_HDR_SIZE_WIN3X
            || RT_LE2H_U16(pHdr->cPlanes) != 1
            || !uWidth || !uHeight
            || uWidth > VBGH_MIME_PNG_MAX_DIMENSION || uHeight > VBGH_MIME_PNG_MAX_DIMENSION
            || (cBits != 24 && cBits != 32)
            || (enmComp != BMP_COMPRESSION_TYPE_NONE
                && (enmComp != BMP_COMPRESSION_TYPE_BITFIELDS || cBits != 32)))
            rc = VERR_NOT_SUPPORTED;
        else
        {
            uint32_t offPixels = sizeof(BMPWIN3XINFOHDR);
            if (enmComp == BMP_COMPRESSION_TYPE_BITFIELDS)
            {
                /*
                 * Only the standard BGRA byte layout is supported.
                 */
                static uint32_t const s_auStandardMasks[3] =
                    { UINT32_C(0x00ff0000), UINT32_C(0x0000ff00), UINT32_C(0x000000ff) }; /* R, G, B. */
                uint8_t const *pbMasks = (uint8_t const *)pvBufIn + offPixels;
                if (   cbBufIn < offPixels + 12
                    || vbghMimePngGetU32LE(pbMasks) != s_auStandardMasks[0]
                    || vbghMimePngGetU32LE(pbMasks + 4) != s_auStandardMasks[1]
                    || vbghMimePngGetU32LE(pbMasks + 8) != s_auStandardMasks[2])
                    rc = VERR_NOT_SUPPORTED;
                else
                    offPixels += 12;
            }
            if (RT_SUCCESS(rc))
            {
                uint32_t const cbRowSrc = ((uWidth * cBits + 31) / 32) * 4;
                uint64_t const cbPixels = (uint64_t)cbRowSrc * uHeight;
                if (cbBufIn < offPixels + cbPixels)
                    rc = VERR_INVALID_PARAMETER;
                else
                {
                    /*
                     * Build top-down unfiltered RGBA rows.
                     */
                    size_t const cbRowDst = (size_t)uWidth * 4;
                    size_t const cbRaw    = (size_t)uHeight * (cbRowDst + 1);
                    if (cbRaw > VBGH_MIME_PNG_MAX_DATA)
                        rc = VERR_TOO_MUCH_DATA;
                    pbRaw = rc == VINF_SUCCESS ? (uint8_t *)RTMemAllocZ(cbRaw) : NULL;
                    if (!pbRaw)
                        rc = VERR_NO_MEMORY;
                    else
                    {
                        for (uint32_t y = 0; y < uHeight; y++)
                        {
                            uint32_t const ySrc  = fBottomUp ? uHeight - 1 - y : y;
                            uint8_t const *pbSrc = (uint8_t const *)pvBufIn + offPixels + (size_t)ySrc * cbRowSrc;
                            uint8_t       *pbDst = &pbRaw[y * (cbRowDst + 1) + 1];
                            for (uint32_t x = 0; x < uWidth; x++)
                            {
                                uint8_t const *pbS = &pbSrc[(size_t)x * (cBits / 8)];
                                uint8_t       *pbD = &pbDst[x * 4];
                                pbD[0] = pbS[2]; /* R */
                                pbD[1] = pbS[1]; /* G */
                                pbD[2] = pbS[0]; /* B */
                                pbD[3] = 0xff;
                            }
                        }

                        /*
                         * Compress the filtered rows (raw zlib stream) and assemble the PNG file.
                         */
                        z_stream Zs;
                        RT_ZERO(Zs);
                        if (deflateInit2(&Zs, 6 /* Z_DEFAULT_COMPRESSION */, Z_DEFLATED,
                                         15 /* zlib header, 32 KiB window */, 9, Z_DEFAULT_STRATEGY) != Z_OK)
                            rc = VERR_NO_MEMORY;
                        else
                        {
                            Zs.next_in  = pbRaw;
                            Zs.avail_in = (uInt)cbRaw;
                            for (;;)
                            {
                                rc = vbghMimeBufReserve(&ZipBuf, _64K);
                                if (RT_FAILURE(rc))
                                    break;
                                Zs.next_out  = ZipBuf.pb + ZipBuf.cb;
                                Zs.avail_out = (uInt)_64K;
                                int const rcZ = deflate(&Zs, Z_FINISH);
                                ZipBuf.cb += _64K - Zs.avail_out;
                                if (rcZ == Z_STREAM_END)
                                {
                                    rc = VINF_SUCCESS;
                                    break;
                                }
                                if (rcZ != Z_OK)
                                {
                                    rc = vbghMimePngZlibErr(rcZ);
                                    break;
                                }
                            }
                            deflateEnd(&Zs);
                        }
                        if (RT_SUCCESS(rc))
                        {
                            VBGHMIMEBUF FileBuf = { NULL, 0, 0 };
                            rc = vbghMimeBufAppend(&FileBuf, g_abMimePngSignature, sizeof(g_abMimePngSignature));
                            if (RT_SUCCESS(rc))
                            {
                                uint8_t abIhdr[13];
                                vbghMimePngPutU32BE(&abIhdr[0], uWidth);
                                vbghMimePngPutU32BE(&abIhdr[4], uHeight);
                                abIhdr[8]  = 8; /* Bit depth. */
                                abIhdr[9]  = 6; /* Color type RGBA. */
                                abIhdr[10] = 0; /* Compression. */
                                abIhdr[11] = 0; /* Filter. */
                                abIhdr[12] = 0; /* Interlace. */
                                rc = vbghMimePngAppendChunk(&FileBuf, "IHDR", abIhdr, sizeof(abIhdr));
                            }
                            if (RT_SUCCESS(rc))
                                rc = vbghMimePngAppendChunk(&FileBuf, "IDAT", ZipBuf.pb, ZipBuf.cb);
                            if (RT_SUCCESS(rc))
                                rc = vbghMimePngAppendChunk(&FileBuf, "IEND", "", 0);
                            if (RT_SUCCESS(rc))
                            {
                                *ppvBufOut = FileBuf.pb;
                                FileBuf.pb = NULL; /* Ownership transferred. */
                                *pcbBufOut = FileBuf.cb;
                            }
                            vbghMimeBufFree(&FileBuf);
                        }
                    }
                }
            }
        }
    }

    vbghMimeBufFree(&ZipBuf);
    RTMemFree(pbRaw);

    if (RT_FAILURE(rc))
        LogRel(("%s: Converting DIB (cbBufIn=%#zx) to PNG failed: %Rrc\n", __func__, cbBufIn, rc));
    return rc;
}


#ifdef VBOX_WITH_SHARED_CLIPBOARD_TRANSFERS
# if 0 /** @todo r=bird: see details in the list below */
/**
 * A helper function that validates and copies a UTF-8 URI list unchanged.
 *
 * @returns IPRT status code.
 * @param   pvBufIn         Input buffer containing URI-list data.
 * @param   cbBufIn         Size of input buffer in bytes.
 * @param   ppvBufOut       Newly allocated output buffer which will contain URI-list data (must be freed by caller).
 * @param   pcbBufOut       Size of output buffer.
 */
static DECLCALLBACK(int) vbghMimeCvtUriListCopy(void const *pvBufIn, size_t cbBufIn, void **ppvBufOut, size_t *pcbBufOut)
{
    AssertPtrReturn(ppvBufOut, VERR_INVALID_POINTER);
    AssertPtrReturn(pcbBufOut, VERR_INVALID_POINTER);
    AssertReturn(pvBufIn || cbBufIn == 0, VERR_INVALID_POINTER);

    *ppvBufOut = NULL;
    *pcbBufOut = 0;

    /** @todo r=bird: The issue of whether the zero terminator is part of
     * cbBufIn/pcbBufOut or not is not mentioned anywhere... Iff
     * VBOX_SHCL_FMT_URI_LIST follows the same rules as VBOX_SHCL_FMT_UNICODETEXT,
     * then we can assume that VBox will include it.  The native clipboard
     * text/uri-list data, though, should probably not include it.
     *
     * The code in ShClTransferRootsSetFromStringListEx indicates that VBox expects
     * the zero terminator to be included in the output length.
     *
     * The GNOME file manager uses CRLF in it's text/uri-list, so we probably don't
     * need to pay too much attention CRLF vs LF here. No zero terminator, though.
     * Same for KDE in kubuntu 26.04.
     */
    int rc = cbBufIn ? RTStrValidateEncodingEx((char *)pvBufIn, cbBufIn, 0) : VINF_SUCCESS;
    if (RT_SUCCESS(rc))
    {
        char *pszDst = (char *)RTMemAllocZ(cbBufIn + 1);
        if (pszDst)
        {
            if (cbBufIn)
                memcpy(pszDst, pvBufIn, cbBufIn);
            *ppvBufOut = pszDst;
            *pcbBufOut = cbBufIn;
        }
        else
            rc = VERR_NO_MEMORY;
    }
    else
        LogRel(("Data Converter: unable to validate URI-list data, rc=%Rrc\n", rc));

    return rc;
}
# endif /* VBOX_WITH_SHARED_CLIPBOARD_TRANSFERS */
#endif /* VBOX_WITH_SHARED_CLIPBOARD_TRANSFERS */

/**
 * @callback_method_impl{FNVBFMTCONVERTOR, Dummy converter.}
 */
static DECLCALLBACK(int) vbghMimeCvtInvalid(void const *pvBufIn, size_t cbBufIn, void **ppvBufOut, size_t *pcbBufOut)
{
    RT_NOREF(pvBufIn, cbBufIn, ppvBufOut, pcbBufOut);
    return VERR_NO_TRANSLATION;
}


/**
 * This table represents MIME types cache and contains its
 * content converted into VirtualBox internal clipboard representation.
 */
static struct VBCONVERTERFMTTABLE
{
    /** Content MIME type / X11 type as reported by X11/Wayland. */
    const char             *pszMimeType;
    /** The length of pszMimeType. */
    unsigned                cchMimeType;
    /** VBox content type representation. */
    SHCLFORMAT              uFmtVBox;
    /** Function converting from X11/Wayland to VirtualBox clipboard data format. */
    PFNVBFMTCONVERTOR       pfnConvertToVBox;
    /** Function converting from VirtualBox to X11/Wayland clipboard data format. */
    PFNVBFMTCONVERTOR       pfnConvertFromVBox;
    /** The priority of MIME types mapping to the same SHCLFORMAT and flags.
     * Higher value means higher priority. Range is range 0 thru 15.
     * @note This assumes that we can use one common priority for all
     *       clipboard/toolkit implementations. Should we end up with different
     *       preferences, we'd have to partition it.
     * @todo We would also use part of this for flags... */
    uint32_t                fFlagsAndPriority;
} const g_aConverterFormats[] =
{
#define T(a_sz)  RT_STR_TUPLE(a_sz)
    /** @todo r=bird: What is the purpose of this one??! Who puts INVALID on the
     *        clipboard and why do we care enough to have it here? */
    { T("INVALID"),                  VBOX_SHCL_FMT_NONE,        vbghMimeCvtInvalid,        vbghMimeCvtInvalid,        0 | VBGH_MIME_CONV_F_X11 },

    { T("UTF8_STRING"),              VBOX_SHCL_FMT_UNICODETEXT, vbghMimeCvtUtf8ToVBox,     vbghMimeCvtUtf8FromVBox,  14 | VBGH_MIME_CONV_F_X11 },
    { T("text/plain;charset=utf-8"), VBOX_SHCL_FMT_UNICODETEXT, vbghMimeCvtUtf8ToVBox,     vbghMimeCvtUtf8FromVBox,  12                        },
    { T("STRING"),                   VBOX_SHCL_FMT_UNICODETEXT, vbghMimeCvtLatin1ToVBox,   vbghMimeCvtLatin1FromVBox, 3 | VBGH_MIME_CONV_F_X11 },
    { T("TEXT"),                     VBOX_SHCL_FMT_UNICODETEXT, vbghMimeCvtLatin1ToVBox,   vbghMimeCvtLatin1FromVBox, 2 | VBGH_MIME_CONV_F_X11 },
    { T("text/plain"),               VBOX_SHCL_FMT_UNICODETEXT, vbghMimeCvtLatin1ToVBox,   vbghMimeCvtLatin1FromVBox, 1                        },
    /** @todo add text/plain;charset=utf-16 for input (LibreOffice 25.2 produces it)? */

    { T("text/html;charset=utf-8"),  VBOX_SHCL_FMT_HTML,        vbghMimeCvtUtf8HtmlToVBox, vbghMimeCvtHtmlFromVBox,  14},
    { T("text/html"),                VBOX_SHCL_FMT_HTML,        vbghMimeCvtHtmlToVBox,     vbghMimeCvtHtmlFromVBox,  12},
#if 0 /** @todo nobody seems to produce this. */
    /** @todo r=bird: application/x-moz-nativehtml (kNativeHTMLMime) is Windows
     * CF_HTML, see ShClWinConvertCFHTMLToMIME() and ShClWinConvertMIMEToCFHTML for
     * how to properly convert it. For reference:
     * https://github.com/mozilla-firefox/firefox/blob/2dad02d1765ec525589c574612ecad90a714a5bb/editor/libeditor/HTMLEditorDataTransfer.cpp#L2175
     */
    { RT_STR_TUPLE("application/x-moz-nativehtml"), VBOX_SHCL_FMT_HTML,    vbghMimeCvtHtmlToVBox,     vbghMimeCvtHtmlFromVBox,  4 | VBGH_MIME_CONV_F_RO  },
#endif
#ifdef VBOX_WITH_SHARED_CLIPBOARD_TRANSFERS
# if 0 /** @todo r=bird: text/uri-list is pointless, unless it's all references
        * to shared networked locations using protocols supported by the other
        * side.  These types needs entirely different handling, most likely.  */
    { T("text/uri-list"),            VBOX_SHCL_FMT_URI_LIST,    vbghMimeCvtUriListCopy,    vbghMimeCvtUriListCopy,    1 },
# endif
#endif
    /** @todo prioritize these.   */
    { T("image/png"),                VBOX_SHCL_FMT_BITMAP,      vbghMimeCvtPngToVBox,      vbghMimeCvtPngFromVBox,   14 },
    { T("image/bmp"),                VBOX_SHCL_FMT_BITMAP,      vbghMimeCvtBmpToVBox,      vbghMimeCvtBmpFromVBox,    1 },
    { T("image/x-bmp"),              VBOX_SHCL_FMT_BITMAP,      vbghMimeCvtBmpToVBox,      vbghMimeCvtBmpFromVBox,    1 },
    { T("image/x-MS-bmp"),           VBOX_SHCL_FMT_BITMAP,      vbghMimeCvtBmpToVBox,      vbghMimeCvtBmpFromVBox,    1 },
};


/**
 * Compares two MIME types.
 *
 * This ASSUMES relatively standard MIME types in the @a pszOtherType string,
 * that is: no blanks, unnecessary semicolons, unnecessary quotations,
 * or other weird crap. (If this isn't the case, take a look at
 * https://mimesniff.spec.whatwg.org/#parsing-a-mime-type for details.)
 *
 * @retval  true if they match.
 * @retval  false if they do not match.
 * @param   pszOurType      Our MIME type string, i.e. from g_aConverterFormats,
 *                          so completely under our control.
 * @param   cchOurType      The length of our MIME type.
 * @param   pszOtherType    The extern MIME type.
 * @param   cchOtherType    The length of the external MIME type.
 * @param   fFlags          VBGH_MIME_CONV_F_XXXX
 */
static bool vbghMimeIsMatching(const char *pszOurType, size_t cchOurType,
                               const char *pszOtherType, size_t cchOtherType, uint32_t fFlags)
{
    /*
     * The length has to match with our ASSUMPTIONS, regardless of the flavor.
     */
    if (cchOurType == cchOtherType)
    {
        /*
         * Legacy X11 types are considered case sensitive and requires no special handling.
         */
        if (fFlags & VBGH_MIME_CONV_F_X11)
            return strcmp(pszOurType, pszOtherType) == 0;

        /*
         * Everything except most parameter values are treated as case insensitive.
         * The parameter value of 'charset' is considered case insensitive as well.
         *
         * So, we start by doing a complete case insensitive compare of the two
         * strings and then perform case sensitive compares of any parameter values
         * if the two strings match.
         */
        if (RTStrICmp(pszOurType, pszOtherType) == 0)
        {
            /* ASSUMES that '=' only occures in the parameter part, at least for our MIME types.*/
            const char *pszEqual = strchr(pszOurType, '=');
            while (pszEqual)
            {
                size_t offStart = pszEqual - pszOurType + 1;
                size_t offEnd   = RTStrOffNextCharOrTerm(pszOurType, ';', offStart);
#define IS_PRECEEDED_BY_ICASE(a_psz, a_off, a_sz) \
                ((a_off) >= sizeof(a_sz) && RTStrNICmp(&(a_psz)[(a_off) - sizeof(a_sz) + 1], a_sz, sizeof(a_sz) - 1) == 0)
                if (   memcmp(&pszOurType[offStart], &pszOtherType[offStart], offEnd - offStart) != 0
                    && !IS_PRECEEDED_BY_ICASE(pszOurType, offStart, ";charset="))
                    return false;
#undef IS_PRECEEDED_BY_ICASE

                /* next */
                pszEqual = strchr(&pszOurType[offEnd], '=');
            }
            return true;
        }
    }
    return false;
}

/**
 * Enumerate list of MIME types by ID mask.
 *
 * This function goes through the list of supported MIME types and
 * triggers given callback function for each of them.
 *
 * @param   fVBoxFmts       One or more VBOX_SHCL_FMT_XXX values ORed together.
 * @param   pfnCallback     Callback function.
 * @param   pvUser          User data.
 */
VBGH_DECL(void) VbghMimeConvEnumerateByVBoxFormats(SHCLFORMATS fVBoxFmts, PFNVBGHMIMECONVENUM pfnCallback, void *pvUser)
{
    for (unsigned i = 0; i < RT_ELEMENTS(g_aConverterFormats); i++)
        if (g_aConverterFormats[i].uFmtVBox & fVBoxFmts)
            pfnCallback(g_aConverterFormats[i].pszMimeType, g_aConverterFormats[i].fFlagsAndPriority, pvUser);
}

/**
 * Find VBox format for the given MIME type.
 *
 * @returns VBox format. VBOX_SHCL_FMT_NONE if no translation found.
 * @param   pcszMimeType            MIME type to convert.
 * @param   pfFlagsAndPriority      The priority and flags (VBGH_MIME_CONV_F_XXX).
 *                                  Optional.
 * @param   ppszPersistentMimeType  Where to return a persisten, readonly, MIME
 *                                  type string upon a successful mapping.  This
 *                                  does not necessarily match @a pcszMimeType
 *                                  exactly. Optional.
 */
VBGH_DECL(SHCLFORMAT) VbghMimeConvGetVBoxFormatByMime(const char *pcszMimeType, uint32_t *pfFlagsAndPriority,
                                                      const char **ppszPersistentMimeType)
{
    size_t const cchMimeType = pcszMimeType ? strlen(pcszMimeType) : 0;
    for (unsigned i = 0; i < RT_ELEMENTS(g_aConverterFormats); i++)
        if (vbghMimeIsMatching(g_aConverterFormats[i].pszMimeType, g_aConverterFormats[i].cchMimeType,
                               pcszMimeType, cchMimeType, g_aConverterFormats[i].fFlagsAndPriority))
        {
            if (pfFlagsAndPriority)
                *pfFlagsAndPriority = g_aConverterFormats[i].fFlagsAndPriority;
            if (ppszPersistentMimeType)
                *ppszPersistentMimeType = g_aConverterFormats[i].pszMimeType; /* Kind of ASSUMES exact match! */
            return g_aConverterFormats[i].uFmtVBox;
        }

    if (pfFlagsAndPriority)
        *pfFlagsAndPriority = 0;
    if (ppszPersistentMimeType)
        *ppszPersistentMimeType = NULL;
    return VBOX_SHCL_FMT_NONE;
}

/**
 * Converts from VirtualBox to X11/Wayland clipboard data format.
 *
 * @returns IPRT status code.
 * @param   pcszMimeType    Target MIME type.
 * @param   pvBufIn         Input buffer which contains data in VBox format.
 * @param   cbBufIn         Size of input buffer in bytes.
 * @param   ppvBufOut       Newly allocated output buffer which will contain data
 *                          in specified MIME type format (must be freed by caller).
 * @param   pcbBufOut       Size of output buffer.
 */
VBGH_DECL(int) VbghMimeConvFromVBox(const char *pcszMimeType, void const *pvBufIn, size_t cbBufIn,
                                    void **ppvBufOut, size_t *pcbBufOut)
{
    size_t const cchMimeType = pcszMimeType ? strlen(pcszMimeType) : 0;
    for (unsigned i = 0; i < RT_ELEMENTS(g_aConverterFormats); i++)
        if (vbghMimeIsMatching(g_aConverterFormats[i].pszMimeType, g_aConverterFormats[i].cchMimeType,
                               pcszMimeType, cchMimeType, g_aConverterFormats[i].fFlagsAndPriority))
            return g_aConverterFormats[i].pfnConvertFromVBox(pvBufIn, cbBufIn, ppvBufOut, pcbBufOut);

    return VERR_NOT_FOUND;
}

/**
 * Converts data from native format into VBox internal representation.
 *
 * @returns IPRT status code.
 * @param   pcszMimeType    Source MIME type.
 * @param   pvBufIn         Input buffer which contains data in specified MIME type format.
 * @param   cbBufIn         Size of input buffer in bytes.
 * @param   ppvBufOut       Newly allocated output buffer which will contain image data
 *                          in VBox internal representation format (must be freed by caller).
 * @param   pcbBufOut       Size of output buffer.
 */
VBGH_DECL(int) VbghMimeConvToVBox(const char *pcszMimeType, void const *pvBufIn, size_t cbBufIn,
                                  void **ppvBufOut, size_t *pcbBufOut)
{
    size_t const cchMimeType = pcszMimeType ? strlen(pcszMimeType) : 0;
    for (unsigned i = 0; i < RT_ELEMENTS(g_aConverterFormats); i++)
        if (vbghMimeIsMatching(g_aConverterFormats[i].pszMimeType, g_aConverterFormats[i].cchMimeType,
                               pcszMimeType, cchMimeType, g_aConverterFormats[i].fFlagsAndPriority))
            return g_aConverterFormats[i].pfnConvertToVBox(pvBufIn, cbBufIn, ppvBufOut, pcbBufOut);

    return VERR_NOT_FOUND;
}


/**
 * Frees a buffer returned by VbghMimeConvFromVBox or VbghMimeConvToVBox.
 *
 * @param   pvBuf           Buffer to free. Optional.
 * @param   cbBuf           Size of the buffer in bytes.
 */
VBGH_DECL(void) VbghMimeConvFreeBuf(void *pvBuf, size_t cbBuf)
{
    ShClHlpFreeBuf(pvBuf, cbBuf);
}


/*********************************************************************************************************************************
*   Cached Conversion                                                                                                            *
*********************************************************************************************************************************/
#if 0 /* unused */

/** Mime-type cache instance. */
typedef struct VBGHMIMECONVCACHEINT
{
    /** Cache lock (serves as magic). */
    RTCRITSECT  CritSect;

    /** Cache entries running parallel to g_aConverterFormats. */
    RT_FLEXIBLE_ARRAY_EXTENSION
    struct
    {
        /** A buffer which contains mime-type data cache in VirtualBox
         *  internal representation. */
        void   *pvBuf;
        /** Size of cached data. */
        size_t  cbBuf;
    } aEntries[RT_ELEMENTS(g_aConverterFormats)];
} VBGHMIMECONVCACHEINT;

VBGH_DECL(int) VbghMimeConvCacheCreate(PVBGHMIMECONVCACHE phCache)
{
    AssertPtrReturn(phCache, VERR_INVALID_PARAMETER);

    int rc;
    VBGHMIMECONVCACHEINT *pThis = (VBGHMIMECONVCACHEINT *)RTMemAllocZ(sizeof(*pThis));
    if (pThis)
        rc = RTCritSectInit(&pThis->CritSect);
    else
        rc = VERR_NO_MEMORY;
    *phCache = RT_SUCCESS(rc) ? pThis : NIL_VBGHMIMECONVCACHE;
    return rc;
}

/** Helper for validating a cache handle.   */
#define VBGH_MIME_CONV_CACHE_VALIDATE_RETURN(a_hCache) do { \
        AssertPtrReturn(a_hCache, VERR_INVALID_HANDLE); \
        AssertReturn(RTCritSectIsInitialized(&(a_hCache)->CritSect), VERR_INVALID_HANDLE); \
    } while (0)

/**
 * Helper for clearing the cache.
 */
static void vbghMimeConvCacheClearLocked(VBGHMIMECONVCACHEINT *pThis)
{
    for (unsigned i = 0; i < RT_ELEMENTS(g_aConverterFormats); i++)
    {
        pThis->aEntries[i].pvBuf = NULL;
        pThis->aEntries[i].cbBuf = 0;
    }
}

VBGH_DECL(int) VbghMimeConvCacheDestroy(VBGHMIMECONVCACHE hCache)
{
    if (hCache == NIL_VBGHMIMECONVCACHE)
        return VINF_SUCCESS;

    VBGHMIMECONVCACHEINT * const pThis = hCache;
    VBGH_MIME_CONV_CACHE_VALIDATE_RETURN(pThis);

    int rc = RTCritSectDelete(&pThis->CritSect);
    AssertRCReturn(rc, rc);
    vbghMimeConvCacheClearLocked(pThis);
    RTMemFree(pThis);

    return VINF_SUCCESS;
}

VBGH_DECL(int) VbghMimeConvCacheClear(VBGHMIMECONVCACHE hCache)
{
    VBGHMIMECONVCACHEINT * const pThis = hCache;
    VBGH_MIME_CONV_CACHE_VALIDATE_RETURN(pThis);

    int rc = RTCritSectEnter(&pThis->CritSect);
    if (RT_SUCCESS(rc))
    {
        vbghMimeConvCacheClearLocked(pThis);
        RTCritSectLeave(&pThis->CritSect);
    }
    return rc;
}

/**
 * Helper for looking up the index of a MIME type.
 */
static unsigned vbghMimeConvLookupType(const char *pcszMimeType)
{
    for (unsigned i = 0; i < RT_ELEMENTS(g_aConverterFormats); i++)
        if (RTStrNCmp(g_aConverterFormats[i].pcszMimeType, pcszMimeType, VBOX_WAYLAND_MIME_TYPE_NAME_MAX) == 0)
            return i;
    return ~0U;
}

VBGH_DECL(int) VbghMimeConvCacheSetByMime(VBGHMIMECONVCACHE hCache, const char *pcszMimeType, void *pvBuf, int cbBuf)
{
    /*
     * Validate input.
     */
    VBGHMIMECONVCACHEINT * const pThis = hCache;
    VBGH_MIME_CONV_CACHE_VALIDATE_RETURN(pThis);
    AssertPtr(pcszMimeType);
    AssertPtrReturn(pvBuf, VERR_INVALID_PARAMETER);
    AssertReturn(cbBuf > 0, VERR_INVALID_PARAMETER);

    /*
     * Lookup, lock and set.
     */
    int rc;
    unsigned const idx = vbghMimeConvLookupType(pcszMimeType);
    if (idx < RT_ELEMENTS(g_aConverterFormats))
    {
        rc = RTCritSectEnter(&pThis->CritSect);
        if (RT_SUCCESS(rc))
        {
            pThis->aEntries[idx].pvBuf = pvBuf;
            pThis->aEntries[idx].cbBuf = cbBuf;
            RTCritSectLeave(&pThis->CritSect);
            rc = VINF_SUCCESS; /* paranoia */
        }
    }
    else
        rc = VERR_NOT_FOUND;
    return rc;
}

VBGH_DECL(int) VbghMimeConvCacheGetByMime(VBGHMIMECONVCACHE hCache, const char *pcszMimeType, void **ppvBufOut, size_t *pcbBufOut)
{
    /*
     * Validate input.
     */
    VBGHMIMECONVCACHEINT * const pThis = hCache;
    VBGH_MIME_CONV_CACHE_VALIDATE_RETURN(pThis);
    AssertPtr(pcszMimeType);
    AssertPtr(ppvBufOut);
    AssertPtr(pcbBufOut);
    *ppvBufOut = NULL;
    *pcbBufOut = 0;

    /*
     * Lookup, lock and set.
     */
    int rc;
    unsigned const idx = vbghMimeConvLookupType(pcszMimeType);
    if (idx < RT_ELEMENTS(g_aConverterFormats))
    {
        rc = RTCritSectEnter(&pThis->CritSect);
        if (RT_SUCCESS(rc))
        {
            if (   pThis->aEntries[idx].pvBuf != NULL
                && pThis->aEntries[idx].cbBuf > 0)
            {
                *ppvBufOut = pThis->aEntries[idx].pvBuf;
                *pcbBufOut = pThis->aEntries[idx].cbBuf;
                rc = VINF_SUCCESS; /* paranoia */
            }
            else
                rc = VERR_NOT_FOUND;
            RTCritSectLeave(&pThis->CritSect);
        }
    }
    else
        rc = VERR_NOT_FOUND;
    return rc;
}

VBGH_DECL(int) VbghMimeConvCacheGetByVBoxFormat(VBGHMIMECONVCACHE hCache, const SHCLFORMAT uFmtVBox,
                                                void **ppvBufOut, size_t *pcbBufOut)
{
    /*
     * Validate input.
     */
    VBGHMIMECONVCACHEINT * const pThis = hCache;
    VBGH_MIME_CONV_CACHE_VALIDATE_RETURN(pThis);
    AssertPtr(ppvBufOut);
    AssertPtr(pcbBufOut);
    *ppvBufOut = NULL;
    *pcbBufOut = 0;

    /*
     * Lock the cache and pick the highest priority MIME type with data in cache.
     */
    int rc = RTCritSectEnter(&pThis->CritSect);
    if (RT_SUCCESS(rc))
    {
        uint32_t uBestMatch = 0;
        rc = VERR_NOT_FOUND;

        for (unsigned idx = 0; idx < RT_ELEMENTS(g_aConverterFormats); idx++)
            if (g_aConverterFormats[idx].uFmtVBox == uFmtVBox)
                if ((g_aConverterFormats[idx].fFlagsAndPriority & VBGH_MIME_CONV_F_PRIORITY_MASK) > uBestMatch)
                    if (   pThis->aEntries[idx].pvBuf != NULL
                        && pThis->aEntries[idx].cbBuf > 0)
                    {
                        *ppvBufOut = pThis->aEntries[idx].pvBuf;
                        *pcbBufOut = pThis->aEntries[idx].cbBuf;
                        rc = VINF_SUCCESS;
                    }

        RTCritSectLeave(&pThis->CritSect);
    }

    return rc;
}

#endif /* unused */
