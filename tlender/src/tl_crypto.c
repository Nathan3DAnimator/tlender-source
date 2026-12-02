#include "tl_crypto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- SHA-256 in C (FIPS 180-4): the hash where there is no CNG (Android), and the tests compare it with the CNG's ------
static const uint32_t k_sha_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
    0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
    0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};
#define ROR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(TlSha256* c, const uint8_t* p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR32(w[i - 15], 7) ^ ROR32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR32(w[i - 2], 17) ^ ROR32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3], e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (ROR32(e, 6) ^ ROR32(e, 11) ^ ROR32(e, 25)) + ((e & f) ^ (~e & g)) + k_sha_k[i] + w[i];
        uint32_t t2 = (ROR32(a, 2) ^ ROR32(a, 13) ^ ROR32(a, 22)) + ((a & b) ^ (a & cc) ^ (b & cc));
        h = g, g = f, f = e, e = d + t1, d = cc, cc = b, b = a, a = t1 + t2;
    }
    c->h[0] += a, c->h[1] += b, c->h[2] += cc, c->h[3] += d, c->h[4] += e, c->h[5] += f, c->h[6] += g, c->h[7] += h;
}

void tl_sha256_begin(TlSha256* c) {
    static const uint32_t h0[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                    0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memcpy(c->h, h0, sizeof h0);
    c->total = 0;
    c->fill = 0;
}

void tl_sha256_add(TlSha256* c, const void* data, size_t len) {
    const uint8_t* p = data;
    c->total += len;
    if (c->fill) {
        size_t take = 64 - c->fill < len ? 64 - c->fill : len;
        memcpy(c->buf + c->fill, p, take);
        c->fill += (unsigned)take, p += take, len -= take;
        if (c->fill < 64) return;
        sha_block(c, c->buf);
        c->fill = 0;
    }
    for (; len >= 64; p += 64, len -= 64) sha_block(c, p);
    memcpy(c->buf, p, len);
    c->fill = (unsigned)len;
}

void tl_sha256_end(TlSha256* c, uint8_t out[TL_SHA256_LEN]) {
    uint64_t bits = c->total * 8;
    uint8_t pad[72] = { 0x80 };
    size_t padn = (c->fill < 56 ? 56 : 120) - c->fill;
    for (int i = 0; i < 8; i++) pad[padn + i] = (uint8_t)(bits >> (56 - 8 * i));
    tl_sha256_add(c, pad, padn + 8);
    for (int i = 0; i < 8; i++)
        out[i * 4] = (uint8_t)(c->h[i] >> 24), out[i * 4 + 1] = (uint8_t)(c->h[i] >> 16),
        out[i * 4 + 2] = (uint8_t)(c->h[i] >> 8), out[i * 4 + 3] = (uint8_t)c->h[i];
}

void tl_sha256_soft(const void* data, size_t len, uint8_t out[TL_SHA256_LEN]) {
    TlSha256 c;
    tl_sha256_begin(&c);
    tl_sha256_add(&c, data, len);
    tl_sha256_end(&c, out);
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>

#ifndef NT_SUCCESS
#define NT_SUCCESS(s) (((NTSTATUS)(s)) >= 0)
#endif

typedef struct HashCtx {
    BCRYPT_ALG_HANDLE alg;
    BCRYPT_HASH_HANDLE h;
} HashCtx;

static bool hash_begin(HashCtx* c) {
    memset(c, 0, sizeof *c);
    if (!NT_SUCCESS(BCryptOpenAlgorithmProvider(&c->alg, BCRYPT_SHA256_ALGORITHM, NULL, 0))) return false;
    if (!NT_SUCCESS(BCryptCreateHash(c->alg, &c->h, NULL, 0, NULL, 0, 0))) {
        BCryptCloseAlgorithmProvider(c->alg, 0);
        return false;
    }
    return true;
}

static void hash_end(HashCtx* c) {
    if (c->h) BCryptDestroyHash(c->h);
    if (c->alg) BCryptCloseAlgorithmProvider(c->alg, 0);
}

bool tl_sha256(const void* data, size_t len, uint8_t out[TL_SHA256_LEN]) {
    HashCtx c;
    if (!hash_begin(&c)) return false;
    bool ok = true;
    const uint8_t* p = data;
    while (ok && len) { // BCryptHashData takes a ULONG
        ULONG n = len > 0x40000000u ? 0x40000000u : (ULONG)len;
        ok = NT_SUCCESS(BCryptHashData(c.h, (PUCHAR)p, n, 0));
        p += n;
        len -= n;
    }
    ok = ok && NT_SUCCESS(BCryptFinishHash(c.h, out, TL_SHA256_LEN, 0));
    hash_end(&c);
    return ok;
}

bool tl_sha256_file(const char* path_utf8, uint8_t out[TL_SHA256_LEN]) {
    wchar_t wpath[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, path_utf8, -1, wpath, 1024)) return false;
    FILE* f = _wfopen(wpath, L"rb");
    if (!f) return false;
    HashCtx c;
    if (!hash_begin(&c)) {
        fclose(f);
        return false;
    }
    enum { BLOCK = 1 << 20 };
    uint8_t* buf = malloc(BLOCK);
    bool ok = buf != NULL;
    size_t n;
    while (ok && (n = fread(buf, 1, BLOCK, f)) > 0) ok = NT_SUCCESS(BCryptHashData(c.h, buf, (ULONG)n, 0));
    ok = ok && !ferror(f) && NT_SUCCESS(BCryptFinishHash(c.h, out, TL_SHA256_LEN, 0));
    free(buf);
    hash_end(&c);
    fclose(f);
    return ok;
}

// A key of the ECDSA P-256 provider from a CNG blob (header + the coordinates).
static BCRYPT_KEY_HANDLE import_key(BCRYPT_ALG_HANDLE alg, const uint8_t* bytes, int n, bool priv) {
    uint8_t blob[sizeof(BCRYPT_ECCKEY_BLOB) + TL_P256_PRIV_LEN];
    BCRYPT_ECCKEY_BLOB* hdr = (BCRYPT_ECCKEY_BLOB*)blob;
    hdr->dwMagic = priv ? BCRYPT_ECDSA_PRIVATE_P256_MAGIC : BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
    hdr->cbKey = 32;
    memcpy(blob + sizeof *hdr, bytes, (size_t)n);
    BCRYPT_KEY_HANDLE key = NULL;
    if (!NT_SUCCESS(BCryptImportKeyPair(alg, NULL, priv ? BCRYPT_ECCPRIVATE_BLOB : BCRYPT_ECCPUBLIC_BLOB, &key, blob,
                                        (ULONG)(sizeof *hdr + n), 0)))
        return NULL;
    return key;
}

bool tl_p256_verify(const uint8_t pub[TL_P256_PUB_LEN], const uint8_t hash[TL_SHA256_LEN], const uint8_t sig[TL_P256_SIG_LEN]) {
    BCRYPT_ALG_HANDLE alg = NULL;
    if (!NT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, NULL, 0))) return false;
    BCRYPT_KEY_HANDLE key = import_key(alg, pub, TL_P256_PUB_LEN, false);
    bool ok = key && NT_SUCCESS(BCryptVerifySignature(key, NULL, (PUCHAR)hash, TL_SHA256_LEN, (PUCHAR)sig, TL_P256_SIG_LEN, 0));
    if (key) BCryptDestroyKey(key);
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

bool tl_p256_keygen(uint8_t pub[TL_P256_PUB_LEN], uint8_t priv[TL_P256_PRIV_LEN]) {
    BCRYPT_ALG_HANDLE alg = NULL;
    if (!NT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, NULL, 0))) return false;
    BCRYPT_KEY_HANDLE key = NULL;
    bool ok = NT_SUCCESS(BCryptGenerateKeyPair(alg, &key, 256, 0)) && NT_SUCCESS(BCryptFinalizeKeyPair(key, 0));
    uint8_t blob[sizeof(BCRYPT_ECCKEY_BLOB) + TL_P256_PRIV_LEN];
    ULONG got = 0;
    ok = ok && NT_SUCCESS(BCryptExportKey(key, NULL, BCRYPT_ECCPRIVATE_BLOB, blob, sizeof blob, &got, 0)) &&
         got == sizeof blob;
    if (ok) {
        memcpy(priv, blob + sizeof(BCRYPT_ECCKEY_BLOB), TL_P256_PRIV_LEN);
        memcpy(pub, priv, TL_P256_PUB_LEN);
    }
    SecureZeroMemory(blob, sizeof blob);
    if (key) BCryptDestroyKey(key);
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

bool tl_p256_sign(const uint8_t priv[TL_P256_PRIV_LEN], const uint8_t hash[TL_SHA256_LEN], uint8_t sig[TL_P256_SIG_LEN]) {
    BCRYPT_ALG_HANDLE alg = NULL;
    if (!NT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, NULL, 0))) return false;
    BCRYPT_KEY_HANDLE key = import_key(alg, priv, TL_P256_PRIV_LEN, true);
    ULONG got = 0;
    bool ok = key && NT_SUCCESS(BCryptSignHash(key, NULL, (PUCHAR)hash, TL_SHA256_LEN, sig, TL_P256_SIG_LEN, &got, 0)) &&
              got == TL_P256_SIG_LEN;
    if (key) BCryptDestroyKey(key);
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

#else
// Elsewhere (Tlender Mobile): SHA-256 in C (below) and the signature check through Java's ECDSA (the system's
// Conscrypt, glfw_android.c). Without them every update failed with "não foi possível ler o pacote".
bool tl_sha256(const void* data, size_t len, uint8_t out[TL_SHA256_LEN]) {
    tl_sha256_soft(data, len, out);
    return true;
}
bool tl_sha256_file(const char* path_utf8, uint8_t out[TL_SHA256_LEN]) {
    FILE* f = fopen(path_utf8, "rb");
    if (!f) return false;
    TlSha256 c;
    tl_sha256_begin(&c);
    enum { BLOCK = 1 << 20 };
    uint8_t* buf = malloc(BLOCK);
    bool ok = buf != NULL;
    size_t n;
    while (ok && (n = fread(buf, 1, BLOCK, f)) > 0) tl_sha256_add(&c, buf, n);
    ok = ok && !ferror(f);
    if (ok) tl_sha256_end(&c, out);
    free(buf);
    fclose(f);
    return ok;
}
#ifdef __ANDROID__
#include "tl_android.h"
bool tl_p256_verify(const uint8_t pub[TL_P256_PUB_LEN], const uint8_t hash[TL_SHA256_LEN], const uint8_t sig[TL_P256_SIG_LEN]) {
    return tl_android_p256_verify(pub, hash, sig);
}
#else
bool tl_p256_verify(const uint8_t* a, const uint8_t* b, const uint8_t* c) { (void)a; (void)b; (void)c; return false; }
#endif
bool tl_p256_keygen(uint8_t* a, uint8_t* b) { (void)a; (void)b; return false; }
bool tl_p256_sign(const uint8_t* a, const uint8_t* b, uint8_t* c) { (void)a; (void)b; (void)c; return false; }
#endif

void tl_hex_encode(const uint8_t* in, size_t n, char* out) {
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[2 * i] = digits[in[i] >> 4];
        out[2 * i + 1] = digits[in[i] & 15];
    }
    out[2 * n] = 0;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int tl_hex_decode(const char* text, uint8_t* out, size_t n) {
    size_t got = 0;
    int hi = -1;
    for (const char* c = text; *c; c++) {
        if (got == n && hi < 0) break; // "<hex>  file.zip" (sha256sum's form): the name after it is not read
        if (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n' || *c == ':') continue;
        int v = hexval(*c);
        if (v < 0) break; // "<hex>  file.zip" (sha256sum's form): stop at the name
        if (hi < 0) {
            hi = v;
        } else {
            if (got >= n) return -1;
            out[got++] = (uint8_t)(hi << 4 | v);
            hi = -1;
        }
    }
    return got == n && hi < 0 ? (int)got : -1;
}
