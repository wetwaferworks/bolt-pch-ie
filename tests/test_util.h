/* Bolt PCHIE (C port) - tiny test helpers (CHECK counters, temp folders, files). C11. */
#ifndef PCHIE_C_TEST_UTIL_H
#define PCHIE_C_TEST_UTIL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

extern int g_pass, g_fail;
#define CHECK(c)                                                                                                       \
	do                                                                                                                 \
	{                                                                                                                  \
		if(c)                                                                                                          \
			++g_pass;                                                                                                  \
		else                                                                                                           \
		{                                                                                                              \
			++g_fail;                                                                                                  \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                                        \
		}                                                                                                              \
	} while(0)

/* A fresh folder <temp>/<leaf> (emptied of plain files first); path written to out. */
bool tu_temp_dir(const char *leaf, char *out, size_t cap);
/* Removes the plain files in dir, then dir. */
void tu_remove_dir(const char *dir);
bool tu_write_bytes(const char *path, const void *data, size_t n);
bool tu_write_str(const char *path, const char *s);
bool tu_exists(const char *path);

#endif
