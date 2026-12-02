// QR codes (ISO/IEC 18004), only the encoder: a short text (an address, a link) as a QR code the phone's camera reads.
// Byte mode, versions 1..10 (up to 57 x 57 modules: ~270 bytes at level L, ~210 at M), the four error correction
// levels, the mask with the lowest penalty. Written for the Mocap tab (MC11): the PC shows a QR with the link
// "tlender://mocap?h=<address>&p=<port>" and Tlender Mobile, opened by it, becomes a camera of that PC.
// Pure: no UI. The modules are drawn by the caller (dark = true).
#ifndef TLENDER_QRCODE_H
#define TLENDER_QRCODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define QR_MAX_VERSION 10
#define QR_MAX_SIZE (17 + 4 * QR_MAX_VERSION)

enum { QR_ECC_LOW = 0, QR_ECC_MEDIUM, QR_ECC_QUARTILE, QR_ECC_HIGH };

typedef struct QrCode {
    int version;   // 1..10
    int size;      // 17 + 4 * version modules per side
    int ecc;       // QR_ECC_*
    int mask;      // 0..7
    uint8_t m[QR_MAX_SIZE * QR_MAX_SIZE]; // row-major: m[y * size + x], 1 = dark
} QrCode;

// Encodes len bytes (UTF-8 text) at the smallest version that holds them with at least min_ecc; the level is raised
// when it still fits the same version. False when too long for version 10.
bool qr_encode(const uint8_t* data, size_t len, int min_ecc, QrCode* out);
bool qr_encode_text(const char* text, int min_ecc, QrCode* out);
// A module (x right, y down); outside the code: light.
bool qr_module(const QrCode* q, int x, int y);

// The pieces, for the tests' independent check (a decoder in tests/test_mocap_tab.c).
int qr_data_codewords(int version, int ecc);   // data codewords of a version and level
int qr_ecc_per_block(int version, int ecc);
int qr_block_count(int version, int ecc);
// The 15 format bits (with their BCH code and mask 0x5412) of a level and a mask.
int qr_format_bits(int ecc, int mask);

#endif
