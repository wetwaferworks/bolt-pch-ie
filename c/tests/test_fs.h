/* Bolt PCHIE (C port) - small file helpers shared by the NanoQuant tests (C11 plus POSIX or Win32). */
#ifndef PCHIE_C_TEST_FS_H
#define PCHIE_C_TEST_FS_H
#include <stddef.h>
/* Reads a whole file into a malloc'd buffer (*n bytes); NULL when it cannot be read. */
unsigned char *tf_read_all(const char *path, size_t *n);
/* SHA-256 of a file as 64 lowercase hex digits; returns 0 when it cannot be read. */
int tf_sha256_file(const char *path, char hex[65]);
void tf_make_dir(const char *path);
/* Removes a folder and everything under it (sub-folders included). */
void tf_rm_tree(const char *path);
/* The system temp folder joined with leaf, created; written to out. */
void tf_test_root(const char *leaf, char *out, size_t cap);
#endif
