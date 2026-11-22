// SPDX-License-Identifier: MIT
// Minimal NSO helpers. Stage 2 will add the LZ4 decompress + memory patch + rebuild.
#include "common.h"
#include <string.h>

const u8 kBuildId100[0x10] = {0x3C,0xA1,0x2D,0xFA,0xAF,0x9C,0x82,0xDA,0x06,0x4D,0x16,0x98,0xDF,0x79,0xCD,0xA1};
const u8 kBuildId130[0x10] = {0xB4,0x24,0xBE,0x15,0x0A,0x8E,0x7D,0x78,0x70,0x1C,0xBE,0x7A,0x43,0x9D,0x9E,0xBF};

bool nso_build_id(const void *header, size_t header_len, u8 out_id[0x10]) {
    const u8 *h = (const u8 *)header;
    if (header_len < 0x50) return false;
    if (memcmp(h, "NSO0", 4) != 0) return false;
    memcpy(out_id, h + 0x40, 0x10);
    return true;
}

void hex16(const u8 id[0x10], char out[33]) {
    static const char *x = "0123456789ABCDEF";
    for (int i = 0; i < 16; i++) { out[i * 2] = x[id[i] >> 4]; out[i * 2 + 1] = x[id[i] & 0xF]; }
    out[32] = 0;
}
