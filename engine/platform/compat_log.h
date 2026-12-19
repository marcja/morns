// Compat log: one JSON object per line, {"category":..,"detail":..,"frame":..}.
// Goes to --compat-log, else <out>/compat.jsonl, else stderr as "compat: " lines.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Opens the destination (path NULL means stderr), and exports a file path as
// MORNS_COMPAT_LOG so child processes can append records. Returns 0, or -1.
int morns_compat_log_open(const char* path);
void morns_compat_log_close(void);

// Appends one record. frame is the engine sample frame (0 until #111 adds time).
void morns_compat_log(const char* category, const char* detail);

#ifdef __cplusplus
}
#endif
