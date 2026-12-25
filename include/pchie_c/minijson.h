/* Bolt PCHIE (C port) - minimal JSON value + parser. Port of MiniJson.h (the MCP client's reader).
 * Serial, no mutex, no atomic. Objects, arrays, strings (\uXXXX -> UTF-8), numbers, true/false/null.
 * Same ceilings as the original: whole text, depth, one string, items per container, values per document, and a
 * memory budget charged before each buffer grows. The charge models the original's buffers exactly (a value is
 * charged as 96 bytes, an object member as 128, a string grows from a 15-byte inline buffer the way libstdc++'s
 * std::string does), so every limit refuses at the same byte as the C++ build. Error messages are the same text.
 * Difference: on a refused parse *out is reset to null (the original left a partial tree behind).
 * Not on any chain; nothing here is hashed.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_MINIJSON_H
#define PCHIE_C_MINIJSON_H
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_MINIJSON_ERR_JSON_INPUT_TOO_LARGE "json: input too large"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum
{
	MJ_NULL,
	MJ_BOOL,
	MJ_NUMBER,
	MJ_STRING,
	MJ_ARRAY,
	MJ_OBJECT
} mj_type;

typedef struct mj_value mj_value;
typedef struct mj_member mj_member;

struct mj_value
{
	mj_type type;
	bool boolean;
	double number;
	char *str; /* NUL-terminated; may hold embedded NULs (\u0000), so use str_len */
	size_t str_len;
	mj_value *arr;
	size_t arr_len;
	mj_member *obj;
	size_t obj_len;
	/* Charge bookkeeping: the original's capacities. Implementation detail
	 * (B-012): these three fields exist only so the parser's memory-charge
	 * accounting matches the original's, byte for byte. Callers must not
	 * read, write, or depend on them; they carry no parsed content and may
	 * be restructured in any release. They remain in the public struct only
	 * because mj_value is caller-allocated... removing them is an API
	 * restructure, not a documentation fix. */
	size_t str_cap_, arr_cap_, obj_cap_;
};

struct mj_member
{
	char *key;
	size_t key_len;
	mj_value value;
};

#define MJ_MAX_DEPTH 64
#define MJ_MAX_BYTES ((size_t)16 << 20)
#define MJ_MAX_STRING_BYTES ((size_t)16 << 20)
#define MJ_MAX_ITEMS ((size_t)1 << 20)
#define MJ_MAX_VALUES ((size_t)4 << 20)
#define MJ_MAX_MEMORY_BYTES ((size_t)64 << 20)

/* Zero, or anything above the matching MJ_MAX_*, means the default. */
typedef struct
{
	size_t max_bytes;
	int max_depth;
	size_t max_string_bytes;
	size_t max_items;
	size_t max_values;
	size_t max_memory_bytes;
	bool reject_duplicate_keys;
} mj_limits;

mj_limits mj_limits_default(void);

/* Parses text[0..len). True on success. On failure *err points at a static message ("json: ...") and *out is null.
 * lim may be NULL for the defaults. Free *out with mj_free either way. */
bool mj_parse(const char *text, size_t len, mj_value *out, const char **err, const mj_limits *lim);
void mj_free(mj_value *v);

const mj_value *mj_get(const mj_value *v, const char *key);
bool mj_is_true(const mj_value *v, const char *key);
double mj_num_or(const mj_value *v, const char *key, double dflt);
const char *mj_str_or(const mj_value *v, const char *key, const char *dflt);

/* JSON string literal (quotes included) for s[0..len). Returns a malloc'd NUL-terminated string, or NULL on OOM. */
char *mj_quote(const char *s, size_t len, size_t *out_len);
#endif
