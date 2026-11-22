// SPDX-License-Identifier: MIT
// Shared app helpers: logging (to a growable buffer the UI shows, plus the SD
// log file) and the firmware-version workaround. UI-agnostic.
#include "common.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define LOG_DIR  "sdmc:/SMO-Downgrader"
#define LOG_FILE LOG_DIR "/log.txt"

static Mutex g_lock;
static bool g_lock_init;
static FILE *g_file;
static char *g_buf;
static size_t g_len, g_cap;
static volatile u32 g_gen; // bumps on every append, so the UI knows to re-read

void app_log_init(void) {
    mutexInit(&g_lock);
    g_lock_init = true;
    mkdir(LOG_DIR, 0777);
    g_file = fopen(LOG_FILE, "w");
}

void log_msg(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n >= sizeof line) n = sizeof line - 1;
    if (g_lock_init) mutexLock(&g_lock);
    if (g_file) { fputs(line, g_file); fflush(g_file); }
    if (g_len + n + 1 > g_cap) {
        size_t cap = g_cap ? g_cap * 2 : 16384;
        while (cap < g_len + n + 1) cap *= 2;
        char *p = realloc(g_buf, cap);
        if (p) { g_buf = p; g_cap = cap; }
    }
    if (g_len + n + 1 <= g_cap) { memcpy(g_buf + g_len, line, n + 1); g_len += n; }
    g_gen++;
    if (g_lock_init) mutexUnlock(&g_lock);
}

// The whole log so far (NUL-terminated). Valid until the next log_msg.
const char *app_log_text(u32 *generation) {
    if (generation) *generation = g_gen;
    return g_buf ? g_buf : "";
}

void app_log_close(void) {
    if (g_file) { fclose(g_file); g_file = NULL; }
}

void app_fix_hosversion(void) {
    if (R_FAILED(setsysInitialize())) return;
    SetSysFirmwareVersion fw;
    if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) {
        u32 old = hosversionGet();
        u32 real = MAKEHOSVERSION(fw.major, fw.minor, fw.micro);
        if (real > old)
            hosversionSet(real | (hosversionIsKaiHEN() ? BIT(30) : 0) | (hosversionIsAtmosphere() ? BIT(31) : 0));
    }
    setsysExit();
}
