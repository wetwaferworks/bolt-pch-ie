/* Bolt PCHIE (C port) - reading a ternary converter's output folder: manifest.tsv, and each
 * tensor file checked against the SHA-256 the manifest gives for it. Tensors are looked up by
 * their header names. A file name must be a plain name inside the folder.
 * Port of include/pchie/hemispheres/TernaryFolder.h. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_TERNARY_FOLDER_H
#define PCHIE_C_TERNARY_FOLDER_H
#include "pchie_c/common.h"

typedef struct pchie_ternary_entry {
    char *name;      /* tensor name */
    char *file;      /* a plain file name inside the folder */
    char sha256[65]; /* 64 lowercase hex digits */
} pchie_ternary_entry;

typedef struct pchie_ternary_folder {
    char *dir;
    char manifest_sha256[65];      /* of manifest.tsv as read ("" until a manifest checks out) */
    pchie_ternary_entry *by_name;  /* sorted by name (std::map order) */
    size_t n;
} pchie_ternary_folder;

void pchie_ternary_folder_init(pchie_ternary_folder *t);
void pchie_ternary_folder_free(pchie_ternary_folder *t);
/* Reads and checks DIR/manifest.tsv (at most 16 MB). */
bool pchie_ternary_folder_open(pchie_ternary_folder *t, const char *dir, pchie_err *err);
/* Checks manifest bytes already in memory (what open does after reading; fuzzed). */
bool pchie_ternary_folder_parse(pchie_ternary_folder *t, const uint8_t *data, size_t n, pchie_err *err);
const pchie_ternary_entry *pchie_ternary_folder_find(const pchie_ternary_folder *t, const char *name);
/* Reads the file for a tensor (at most max_bytes) and checks its SHA-256 against the manifest.
 * On any failure out is left empty. */
bool pchie_ternary_folder_read_verified(const pchie_ternary_folder *t, const char *name, uint64_t max_bytes,
                                        pchie_buf *out, pchie_err *err);

/* Reads a whole file, refusing one larger than max_bytes. */
bool pchie_read_whole_file(const char *path, uint64_t max_bytes, pchie_buf *out, pchie_err *err);

#endif
