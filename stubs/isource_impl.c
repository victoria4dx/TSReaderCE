/* _ISource replacement implementation using stb_image + GDI.
   Replaces the commercial ImgSource/Pegasus SDK.
   All image data is 24-bit RGB, the top row first and without padding, as the
   video decoders write it and as ImgSource had it. GDI wants BGR rows that are
   padded to 4 bytes, the bottom row first. */

#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#define STB_IMAGE_RESIZE2_IMPLEMENTATION
#include "stb_image_resize2.h"

/* ======================================================================
   Source/Dest handle types (simple file path wrappers)
   ====================================================================== */
typedef struct { char szPath[MAX_PATH]; } ISOURCE_FILE;
typedef struct { char szPath[MAX_PATH]; } IDEST_FILE;

typedef ISOURCE_FILE * HISSRC;
typedef IDEST_FILE * HISDEST;

/* ======================================================================
   Initialization (no-op)
   ====================================================================== */
void _ISInitialize(const char * key) { (void)key; }

/* ======================================================================
   Source file operations
   ====================================================================== */
HISSRC _ISOpenFileSource(const char * filename)
{
    ISOURCE_FILE * src;
    FILE * f;
    if (!filename) return NULL;
    f = fopen(filename, "rb");
    if (!f) return NULL;
    fclose(f);
    src = (ISOURCE_FILE *)malloc(sizeof(ISOURCE_FILE));
    if (!src) return NULL;
    lstrcpynA(src->szPath, filename, MAX_PATH);
    return src;
}

void _ISCloseSource(HISSRC h)
{
    if (h) free(h);
}

/* ======================================================================
   Dest file operations
   ====================================================================== */
HISDEST _ISOpenFileDest(const char * filename)
{
    IDEST_FILE * dst;
    if (!filename) return NULL;
    dst = (IDEST_FILE *)malloc(sizeof(IDEST_FILE));
    if (!dst) return NULL;
    lstrcpynA(dst->szPath, filename, MAX_PATH);
    return dst;
}

void _ISCloseDest(HISDEST h)
{
    if (h) free(h);
}

/* ======================================================================
   Helpers: a row of RGB to BGR or back, and the length of a row in a DIB
   ====================================================================== */
static void swap_row(BYTE * dst, const BYTE * src, int w)
{
    int col;
    for (col = 0; col < w; col++, dst += 3, src += 3)
    {
        BYTE first = src[0];
        dst[0] = src[2];
        dst[1] = src[1];
        dst[2] = first;
    }
}

static int dib_stride(int w)
{
    return (w * 3 + 3) & ~3;
}

static void dib_header(BITMAPINFO * pbmi, int w, int h)
{
    ZeroMemory(pbmi, sizeof(*pbmi));
    pbmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    pbmi->bmiHeader.biWidth = w;
    pbmi->bmiHeader.biHeight = h; /* positive = bottom-up */
    pbmi->bmiHeader.biPlanes = 1;
    pbmi->bmiHeader.biBitCount = 24;
    pbmi->bmiHeader.biCompression = BI_RGB;
}

/* ======================================================================
   Read BMP/JPG to RGB buffer
   ====================================================================== */
void * _ISReadBMPToRGB(HISSRC h, DWORD * pw, DWORD * ph)
{
    int w, h2, channels;
    unsigned char * data;
    BYTE * result;
    if (!h || !pw || !ph) return NULL;
    data = stbi_load(h->szPath, &w, &h2, &channels, 3);
    if (!data) return NULL;
    result = (BYTE *)GlobalAlloc(GPTR, w * h2 * 3); /* the callers free it with GlobalFree */
    if (result) memcpy(result, data, w * h2 * 3);
    stbi_image_free(data);
    *pw = (DWORD)w;
    *ph = (DWORD)h2;
    return result;
}

void * _ISReadJPGToRGB(HISSRC h, DWORD * pw, DWORD * ph)
{
    return _ISReadBMPToRGB(h, pw, ph); /* stb handles both */
}

/* ======================================================================
   Write RGB buffer to JPG
   ====================================================================== */
int _ISWriteRGBToJPG(HISDEST hd, void * pData, int nWidth, int nHeight, int nQuality, int nFlags)
{
    (void)nFlags;
    if (!hd || !pData || nWidth <= 0 || nHeight <= 0) return 0;
    return stbi_write_jpg(hd->szPath, nWidth, nHeight, 3, pData, nQuality);
}

/* ======================================================================
   Draw RGB buffer to a device context (using GDI StretchDIBits)
   ====================================================================== */
void _ISDrawRGB(HDC hDC, void * pData, int srcW, int srcH,
                int dstX, int dstY, int dstW, int dstH, void * reserved)
{
    BITMAPINFO bmi;
    BYTE * dib;
    int row, stride = dib_stride(srcW);
    (void)reserved;
    if (!hDC || !pData || srcW <= 0 || srcH <= 0) return;
    dib = (BYTE *)malloc(stride * srcH);
    if (!dib) return;
    for (row = 0; row < srcH; row++)
        swap_row(dib + (srcH - 1 - row) * stride, (BYTE *)pData + row * srcW * 3, srcW);
    dib_header(&bmi, srcW, srcH);
    /* A picture that is larger than its place is cut off on the right and at the bottom, not made smaller */
    dstW = min(dstW, srcW);
    dstH = min(dstH, srcH);
    if (dstW > 0 && dstH > 0)
        StretchDIBits(hDC, dstX, dstY, dstW, dstH,
                      0, srcH - dstH, dstW, dstH,
                      dib, &bmi, DIB_RGB_COLORS, SRCCOPY);
    free(dib);
}

/* ======================================================================
   Overlay one RGB image onto another with transparency color key
   ====================================================================== */
void _ISOverlayRGBTrans(void * pDst, int dstW, int dstH,
                        void * pSrc, int srcW, int srcH,
                        int x, int y, double alpha, DWORD transColor)
{
    int row, col;
    BYTE transB, transG, transR;
    if (!pDst || !pSrc) return;

    /* transColor is a COLORREF: 0x00BBGGRR */
    transR = GetRValue(transColor);
    transG = GetGValue(transColor);
    transB = GetBValue(transColor);

    for (row = 0; row < srcH; row++)
    {
        int dstRow = y + row;
        if (dstRow < 0 || dstRow >= dstH) continue;
        for (col = 0; col < srcW; col++)
        {
            int dstCol = x + col;
            BYTE * sp, *dp;
            if (dstCol < 0 || dstCol >= dstW) continue;
            sp = (BYTE *)pSrc + row * srcW * 3 + col * 3;
            dp = (BYTE *)pDst + dstRow * dstW * 3 + dstCol * 3;
            if (sp[0] == transR && sp[1] == transG && sp[2] == transB)
                continue;
            if (alpha >= 1.0)
            {
                dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2];
            }
            else
            {
                dp[0] = (BYTE)(sp[0] * alpha + dp[0] * (1.0 - alpha));
                dp[1] = (BYTE)(sp[1] * alpha + dp[1] * (1.0 - alpha));
                dp[2] = (BYTE)(sp[2] * alpha + dp[2] * (1.0 - alpha));
            }
        }
    }
}

/* ======================================================================
   Resize RGB image (upscale/general)
   ====================================================================== */
void _ISResizeRGB(void * pSrc, int srcW, int srcH,
                  void * pDst, int dstW, int dstH)
{
    if (!pSrc || !pDst || srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0) return;
    stbir_resize_uint8_linear((unsigned char *)pSrc, srcW, srcH, 0,
                              (unsigned char *)pDst, dstW, dstH, 0, STBIR_RGB);
}

/* ======================================================================
   Decimate RGB image (downscale — same as resize)
   ====================================================================== */
void _ISDecimateRGB(void * pSrc, int srcW, int srcH,
                    void * pDst, int dstW, int dstH)
{
    _ISResizeRGB(pSrc, srcW, srcH, pDst, dstW, dstH);
}

/* ======================================================================
   Draw text onto an RGB buffer using GDI
   ====================================================================== */
void _ISDrawTextOnRGB2(void * pImage, int nWidth, int nHeight,
                       const char * szText, LOGFONTA * pLogFont,
                       int nX, int nY, DWORD dwColor)
{
    HDC hDC, hMemDC;
    HBITMAP hBmp, hOldBmp;
    HFONT hFont, hOldFont;
    BITMAPINFO bmi;
    RECT rc;
    int row, stride = dib_stride(nWidth);
    BYTE * pBits;

    if (!pImage || !szText || nWidth <= 0 || nHeight <= 0) return;
    if (!szText[0]) return;

    hDC = GetDC(NULL);
    hMemDC = CreateCompatibleDC(hDC);

    dib_header(&bmi, nWidth, nHeight);

    hBmp = CreateDIBSection(hMemDC, &bmi, DIB_RGB_COLORS, (void **)&pBits, NULL, 0);
    if (!hBmp) { DeleteDC(hMemDC); ReleaseDC(NULL, hDC); return; }

    hOldBmp = (HBITMAP)SelectObject(hMemDC, hBmp);

    /* Copy existing image into the DIB so text overlays on it */
    for (row = 0; row < nHeight; row++)
        swap_row(pBits + (nHeight - 1 - row) * stride, (BYTE *)pImage + row * nWidth * 3, nWidth);

    hFont = pLogFont ? CreateFontIndirectA(pLogFont) : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    hOldFont = (HFONT)SelectObject(hMemDC, hFont);

    SetBkMode(hMemDC, TRANSPARENT);
    SetTextColor(hMemDC, (COLORREF)dwColor);

    rc.left = nX; rc.top = nY;
    rc.right = nWidth - 2; rc.bottom = nHeight;
    DrawTextA(hMemDC, szText, -1, &rc, DT_LEFT | DT_TOP | DT_NOPREFIX);

    SelectObject(hMemDC, hOldFont);
    if (pLogFont && hFont) DeleteObject(hFont);

    GdiFlush();

    /* Copy back */
    for (row = 0; row < nHeight; row++)
        swap_row((BYTE *)pImage + row * nWidth * 3, pBits + (nHeight - 1 - row) * stride, nWidth);

    SelectObject(hMemDC, hOldBmp);
    DeleteObject(hBmp);
    DeleteDC(hMemDC);
    ReleaseDC(NULL, hDC);
}

/* ======================================================================
   Convert HBITMAP to RGB buffer
   ====================================================================== */
BYTE * _ISHBITMAPToRGB(HBITMAP hBitmap, int * pWidth, int * pHeight, HDC hDC, void * reserved)
{
    BITMAP bm;
    BITMAPINFO bmi;
    BYTE * pBits, * dib;
    HDC hMemDC;
    int row, stride;
    (void)reserved;

    if (!hBitmap || !pWidth || !pHeight) return NULL;
    GetObject(hBitmap, sizeof(bm), &bm);

    *pWidth = bm.bmWidth;
    *pHeight = bm.bmHeight;

    stride = dib_stride(bm.bmWidth);
    dib = (BYTE *)calloc(bm.bmHeight, stride);
    pBits = (BYTE *)GlobalAlloc(GPTR, bm.bmWidth * bm.bmHeight * 3);
    if (!dib || !pBits)
    {
        free(dib);
        if (pBits) GlobalFree(pBits);
        return NULL;
    }

    dib_header(&bmi, bm.bmWidth, bm.bmHeight);
    hMemDC = hDC ? hDC : GetDC(NULL);
    GetDIBits(hMemDC, hBitmap, 0, bm.bmHeight, dib, &bmi, DIB_RGB_COLORS);
    if (!hDC) ReleaseDC(NULL, hMemDC);
    for (row = 0; row < bm.bmHeight; row++)
        swap_row(pBits + row * bm.bmWidth * 3, dib + (bm.bmHeight - 1 - row) * stride, bm.bmWidth);
    free(dib);

    return pBits;
}

/* ======================================================================
   Load bitmap from resources
   ====================================================================== */
HBITMAP _ISLoadResourceBitmap(HINSTANCE hInst, const char * szName, void * reserved)
{
    (void)reserved;
    if (!hInst || !szName) return NULL;
    return LoadBitmapA(hInst, szName);
}
