// Engine logging: one-line messages to stderr, and once-per-name stub notices.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// printf-style line to stderr with a "morns-engine: " prefix.
void morns_log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// Prints "stub: <name>" to stderr the first time it is called for a name.
void morns_stub_once(const char* name);

#ifdef __cplusplus
}
#endif
