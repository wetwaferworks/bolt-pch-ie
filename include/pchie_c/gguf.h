/* Bolt PCHIE (C port) - read-only GGUF v3 reader with metadata (port of pchie_gguf.h/.cpp).
 * Parses the header, metadata and tensor directory; it never writes to the file. The file is untrusted:
 * counts, string and array lengths, the alignment, every tensor's shape, offset and byte extent are
 * checked against the file size before anything is allocated or any pointer is formed.
 * The C++ std::map members become one list of keys; each key keeps the four maps' separate slots
 * (string, number, array length, string array, number array) with the same overwrite/append rules.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#ifndef PCHIE_C_GGUF_H
#define PCHIE_C_GGUF_H
#include "pchie_c/common.h"

typedef struct pchie_bytes {
    char *p; /* NUL-terminated copy (the value may also hold NUL bytes; len is authoritative) */
    size_t len;
} pchie_bytes;

typedef struct pchie_gguf_key {
    pchie_bytes key;
    bool has_str, has_num, has_arr_len, has_str_arr, has_num_arr;
    pchie_bytes str;
    double num;
    uint64_t arr_len;
    pchie_bytes *str_arr;
    size_t n_str_arr, cap_str_arr;
    double *num_arr;
    size_t n_num_arr, cap_num_arr;
} pchie_gguf_key;

typedef struct pchie_gguf_tensor {
    pchie_bytes name;
    uint32_t n_dims;
    uint64_t dims[4];
    uint32_t type;       /* ggml type id (0 F32, 1 F16, 2 Q4_0, 8 Q8_0, 12 Q4_K, 14 Q6_K, 30 BF16, ...) */
    uint64_t offset;     /* relative to the data section */
    uint64_t n_elements; /* product of dims (checked for overflow) */
    uint64_t nbytes;     /* byte extent in the data section; 0 when the type's block size is unknown */
    bool size_known;
} pchie_gguf_tensor;

typedef struct pchie_gguf {
    uint32_t version;
    uint64_t alignment, data_offset, file_size;
    pchie_gguf_key *keys;
    size_t n_keys, cap_keys;
    pchie_gguf_tensor *tensors;
    size_t n_tensors;
} pchie_gguf;

bool pchie_ggml_type_block(uint32_t type, uint64_t *block_elems, uint64_t *block_bytes);
const char *pchie_ggml_type_name(uint32_t t);

void pchie_gguf_init(pchie_gguf *g);
void pchie_gguf_free(pchie_gguf *g);
/* Returns false and sets err on any malformed input (same messages as the C++ reader). */
bool pchie_gguf_open(pchie_gguf *g, const char *path, pchie_err *err);
const pchie_gguf_tensor *pchie_gguf_find(const pchie_gguf *g, const char *name);
const pchie_gguf_key *pchie_gguf_key_find(const pchie_gguf *g, const char *key);
/* Stable digest of the directory (names, dims, types, offsets) for the hash gate. */
uint64_t pchie_gguf_directory_digest(const pchie_gguf *g);

uint64_t pchie_hash_mix64(uint64_t h, uint64_t val);
#define PCHIE_FNV_OFFSET 14695981039346656037ULL

#endif
