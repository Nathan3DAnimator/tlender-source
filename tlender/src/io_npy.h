// NumPy's .npy and .npz (plan RG5: the mocap engine's results), read as floats. .npz is a zip of .npy files, stored or
// deflated (zip64 aware). Supported element types: f2 f4 f8, i1 i4 i8, u1 u4 u8, b1 (little endian, C order).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct TlNpy {
    int ndim;
    long long shape[6];
    size_t count; // elements
    float* data;  // malloc'd, count floats
} TlNpy;

bool npy_read_mem(const uint8_t* b, size_t n, TlNpy* out, char* err, size_t cap);
bool npy_read_file(const char* path, TlNpy* out, char* err, size_t cap);
void npy_free(TlNpy* a);

typedef struct TlNpz {
    int count;
    char (*names)[128]; // entry names without ".npy"
    TlNpy* arrays;      // arrays[i] (ndim 0, data NULL: an entry of a type we do not read, e.g. strings)
} TlNpz;

// Every .npy entry; entries of an unsupported type are kept empty (not an error). False when the file is not a zip.
bool npz_read_file(const char* path, TlNpz* out, char* err, size_t cap);
const TlNpy* npz_get(const TlNpz* z, const char* name); // NULL when missing or unread
void npz_free(TlNpz* z);

// The strings of a NumPy unicode entry of an .npz ('<U' dtype: UTF-32, the shape's count of them; 0-d is one), each
// UTF-8, joined by '\n', in a malloc'd text (free it); *count the strings. NULL with the reason (also when the entry is
// missing or is not text). The mocap engine keeps names and identities like that (face_capture.npz).
char* npz_read_unicode(const char* path, const char* name, int* count, char* err, size_t cap);
