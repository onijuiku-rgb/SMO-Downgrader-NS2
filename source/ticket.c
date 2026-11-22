// SPDX-License-Identifier: MIT
// Get a title key by reading <rights_id>.tik from the gamecard secure partition
// and decrypting it with titlekek. Verified against the real cart ticket on host.
#include "common.h"
#include <switch/crypto/aes.h>
#include <string.h>

#define TICKET_MAX 0x400

Result ticket_title_key(const SmoKeys *k, const u8 rights_id[0x10], u8 out_key[0x10]) {
    log_msg("  ticket: open secure partition (HEN)...\n");
    FsFileSystem gc;
    Result rc = fs_hen_gamecard_secure(&gc);
    if (R_FAILED(rc)) { log_msg("  ticket: secure partition " RC_FMT "\n", RC_ARGS(rc)); return rc; }

    char name[64];
    name[0] = '/';
    static const char *hexd = "0123456789abcdef";
    for (int i = 0; i < 16; i++) { name[1 + i * 2] = hexd[rights_id[i] >> 4]; name[2 + i * 2] = hexd[rights_id[i] & 0xF]; }
    memcpy(name + 33, ".tik", 5);
    log_msg("  ticket: open %s...\n", name);

    FsFile f;
    rc = fsFsOpenFile(&gc, name, FsOpenMode_Read, &f);
    if (R_FAILED(rc)) { log_msg("  ticket: open tik " RC_FMT "\n", RC_ARGS(rc)); fsFsClose(&gc); return rc; }
    u8 tik[TICKET_MAX];
    u64 got = 0;
    rc = fsFileRead(&f, 0, tik, sizeof tik, FsReadOption_None, &got);
    fsFileClose(&f);
    fsFsClose(&gc);
    if (R_FAILED(rc)) return rc;
    if (got < 0x2C0) return MAKERESULT(Module_Libnx, LibnxError_IoError);

    // enc title key at 0x180 (16 bytes); key generation byte at 0x285.
    u8 keygen = tik[0x285];
    int gen = keygen > 0 ? keygen - 1 : 0;
    if (gen >= 0x20) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    Aes128Context ecb;
    aes128ContextCreate(&ecb, k->titlekek[gen], false);
    aes128DecryptBlock(&ecb, out_key, tik + 0x180);
    return 0;
}
