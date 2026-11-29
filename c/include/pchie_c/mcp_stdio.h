/* Bolt PCHIE (C port) - MCP stdio client: launches LithoKraft with --mcp-stdio and speaks JSON-RPC, one
 * message per line (engine docs/MCP-GAME-SEAM.md section 5), on the child's stdin/stdout.
 * Port of include/pchie/McpStdioClient.h (7227c05; Windows only there). Here: POSIX (fork/execv, a socket
 * for the child's stdin so a closed reader is EPIPE and never SIGPIPE, poll() on its stdout) and Win32
 * (CreateProcessW with an inherit list of exactly three handles, PeekNamedPipe polling), same messages.
 * Serial and single-threaded: no mutex, no atomic, no reader thread. Process I/O and waits only. The game's
 * stderr goes straight to a file so no pipe can fill. The library core never links this (src/mcp/ is not
 * in libpchie_c.a); only the tools and its own test do.
 * Stop order: close stdin (the game's MCP thread sees EOF), then a polite close (POSIX: SIGTERM to the
 * child's own pid; Win32: WM_CLOSE to the child's own windows), wait the grace period, and only then a hard
 * kill of the child's own process (SIGKILL / TerminateProcess), and reap it.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_MCP_STDIO_H
#define PCHIE_C_MCP_STDIO_H
#include "pchie_c/common.h"
#include "pchie_c/minijson.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
#ifdef _WIN32
    void *proc, *in_w, *out_r;
    unsigned long pid;
#else
    int pid;            /* 0 = none */
    int in_w, out_r;    /* -1 = closed */
    bool reaped;
    int exit_status;
#endif
    pchie_buf buf;
    int next_id;
    int skipped_lines;
} pchie_mcp_client;

void pchie_mcp_init(pchie_mcp_client *c);
/* stop(3000) and free the buffer (the C++ destructor). */
void pchie_mcp_free(pchie_mcp_client *c);
/* argv[0] is the program, started by its absolute path (never searched for along PATH); argv is NULL-ended.
 * workdir NULL/"" = ours. stderr_log: file the child's stderr is written to (created/truncated). The child
 * inherits only its three standard handles. */
bool pchie_mcp_start(pchie_mcp_client *c, const char *const *argv, const char *workdir, const char *stderr_log, pchie_buf *err);
long pchie_mcp_pid(const pchie_mcp_client *c);
int pchie_mcp_skipped_lines(const pchie_mcp_client *c);
bool pchie_mcp_alive(pchie_mcp_client *c);
bool pchie_mcp_send_line(pchie_mcp_client *c, const char *line, pchie_buf *err);
bool pchie_mcp_notify(pchie_mcp_client *c, const char *method, const char *params_json, pchie_buf *err);
/* Sends a request and waits for the response with the same id (notifications and non-JSON lines skipped).
 * On success *msg holds the whole parsed response (mj_free it) and *result points into it. */
bool pchie_mcp_request(pchie_mcp_client *c, const char *method, const char *params_json, mj_value *msg, const mj_value **result,
                       pchie_buf *err, uint32_t timeout_ms);
#define PCHIE_MCP_DEFAULT_TIMEOUT_MS 15000u
void pchie_mcp_stop(pchie_mcp_client *c, uint32_t grace_ms);
/* Win32: brings the child's own visible top-level window forward. POSIX: no-op (no window system here). */
void pchie_mcp_focus_window(const pchie_mcp_client *c);
#endif
