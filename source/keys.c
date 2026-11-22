// SPDX-License-Identifier: MIT
// Parse the keys we need from an Atmosphere-style prod.keys on the SD card:
// header_key (NCA header XTS) and key_area_key_application_XX (NCA key area ECB).
#include "common.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_hex(const char *s, u8 *out, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int hi = hexval(s[i * 2]), lo = hexval(s[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (u8)(hi << 4 | lo);
    }
    return true;
}

bool keys_load(SmoKeys *k, const char *path, char *err, size_t err_len) {
    memset(k, 0, sizeof *k);
    FILE *f = fopen(path, "r");
    if (!f) { snprintf(err, err_len, "could not open %s (put your prod.keys there)", path); return false; }
    char line[256];
    bool have_header = false;
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *name = line, *val = eq + 1;
        while (*name == ' ' || *name == '\t') name++;
        char *e = name + strlen(name);
        while (e > name && (e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
        while (*val == ' ' || *val == '\t') val++;
        for (char *p = val; *p; p++) if (isspace((unsigned char)*p)) { *p = 0; break; }

        if (!strcasecmp(name, "header_key")) have_header = parse_hex(val, k->header_key, 32);
        else if (!strncasecmp(name, "key_area_key_application_", 25)) {
            unsigned g;
            if (sscanf(name + 25, "%02x", &g) == 1 && g < 0x20) parse_hex(val, k->kak_app[g], 16);
        } else if (!strncasecmp(name, "titlekek_", 9)) {
            unsigned g;
            if (sscanf(name + 9, "%02x", &g) == 1 && g < 0x20) parse_hex(val, k->titlekek[g], 16);
        }
    }
    fclose(f);
    if (!have_header) { snprintf(err, err_len, "header_key missing from %s", path); return false; }
    k->have = true;
    return true;
}
