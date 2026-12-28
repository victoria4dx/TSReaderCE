// qr_ce.h - makes QR codes (ISO/IEC 18004) of bytes, error correction level M (TSReader CE)
#ifndef QR_CE_H
#define QR_CE_H

#include <windows.h>

#define QR_MAX_VERSION 15
#define QR_MAX_SIZE (17 + 4 * QR_MAX_VERSION)
#define QR_MAX_BYTES 412			// that fit in the largest version

typedef struct tagQRCODE
{
	int nVersion;
	int nSize;						// modules in a row, without the white border of 4 modules it needs
	BYTE bModule[QR_MAX_SIZE][QR_MAX_SIZE];		// [row][column], 1 is black
} QRCODE;

// The smallest version that has enough room. FALSE if the data is too long
BOOL QR_Create(QRCODE * pCode, const void * pData, int nLength);

#endif
