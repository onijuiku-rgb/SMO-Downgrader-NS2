// SPDX-License-Identifier: MIT
// Decrypt and read an NCA's ExeFS (code) on-console using the user's keys.
// Verified against the real cart NCA on a host (nca_proto.py): NCA3 header XTS,
// key-area ECB, section AES-CTR, HierarchicalSha256 -> PFS0. Base SMO NCA uses
// standard key-area crypto (no rights id); title-key NCAs (updates) are rejected
// here (their key comes from the ticket, handled separately).
#include "common.h"
#include <switch/crypto/aes.h>
#include <switch/crypto/aes_xts.h>
#include <switch/crypto/aes_ctr.h>
#include <stdlib.h>
#include <string.h>

#define NCA_HEADER_LEN 0xC00

static u32 rd32(const u8 *p) { return (u32)p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static u64 rd64(const u8 *p) { u64 v = 0; for (int i = 0; i < 8; i++) v |= (u64)p[i] << (8 * i); return v; }

// Decrypt the 0xC00 NCA header in 0x200 sectors (Nintendo XTS tweak).
static void decrypt_header(const SmoKeys *k, const u8 *enc, u8 *dec) {
    Aes128XtsContext ctx;
    aes128XtsContextCreate(&ctx, k->header_key, k->header_key + 16, false);
    for (int s = 0; s < NCA_HEADER_LEN / 0x200; s++) {
        aes128XtsContextResetSector(&ctx, (u64)s, true);
        aes128XtsDecrypt(&ctx, dec + s * 0x200, enc + s * 0x200, 0x200);
    }
}

// CTR-decrypt `len` bytes of the NCA at absolute offset `off` (any alignment).
static Result ctr_read(NcaExefs *x, s64 off, void *out, u64 len) {
    s64 a = off & ~(s64)0xF;
    u64 pre = (u64)(off - a), total = len + pre;
    u8 *buf = malloc(total + 16);
    if (!buf) return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    Result rc = ncmContentStorageReadContentIdFile(&x->cs, buf, total, &x->cid, a);
    if (R_SUCCEEDED(rc)) {
        u8 ctr[16];
        for (int i = 0; i < 8; i++) ctr[i] = x->nonce[7 - i];     // upper = section_ctr reversed
        u64 blk = (u64)a >> 4;
        for (int i = 0; i < 8; i++) { ctr[15 - i] = (u8)(blk & 0xFF); blk >>= 8; }
        Aes128CtrContext c;
        aes128CtrContextCreate(&c, x->ctr_key, ctr);
        aes128CtrCrypt(&c, buf, buf, total);
        memcpy(out, buf + pre, len);
    }
    free(buf);
    return rc;
}

Result nca_exefs_open(const SmoKeys *k, NcmStorageId storage, const NcmContentId *cid, NcaExefs *out) {
    memset(out, 0, sizeof *out);
    out->cid = *cid;
    Result rc = ncmOpenContentStorage(&out->cs, storage);
    if (R_FAILED(rc)) return rc;
    out->cs_open = true;

    u8 enc[NCA_HEADER_LEN], hdr[NCA_HEADER_LEN];
    rc = ncmContentStorageReadContentIdFile(&out->cs, enc, sizeof enc, cid, 0);
    if (R_FAILED(rc)) return rc;
    decrypt_header(k, enc, hdr);
    if (memcmp(hdr + 0x200, "NCA3", 4) != 0) return MAKERESULT(Module_Libnx, LibnxError_BadInput);

    // The section AES-CTR key: from the ticket (rights id set) or the NCA key area.
    bool has_rights = false;
    for (int i = 0; i < 16; i++) if (hdr[0x230 + i]) has_rights = true;
    if (has_rights) {
        rc = ticket_title_key(k, hdr + 0x230, out->ctr_key);
        if (R_FAILED(rc)) return rc;
    } else {
        int kgen = hdr[0x206] > hdr[0x220] ? hdr[0x206] : hdr[0x220];
        if (kgen > 0) kgen--;
        if (hdr[0x207] != 0 || kgen >= 0x20) return MAKERESULT(Module_Libnx, LibnxError_NotFound); // application only
        Aes128Context ecb;
        aes128ContextCreate(&ecb, k->kak_app[kgen], false);
        u8 area[0x40];
        for (int b = 0; b < 4; b++) aes128DecryptBlock(&ecb, area + b * 0x10, hdr + 0x300 + b * 0x10);
        memcpy(out->ctr_key, area + 0x20, 16); // key index 2 = the CTR section key
    }

    // Find the PFS0 (ExeFS) section: fs_header.fs_type == 1.
    int section = -1;
    for (int i = 0; i < 4; i++) {
        u32 st = rd32(hdr + 0x240 + i * 0x10), en = rd32(hdr + 0x244 + i * 0x10);
        if (!st && !en) continue;
        const u8 *fsh = hdr + 0x400 + i * 0x200;
        if (fsh[0x02] == 1) { section = i; break; }
    }
    if (section < 0) return MAKERESULT(Module_Libnx, LibnxError_NotFound);
    const u8 *fsh = hdr + 0x400 + section * 0x200;
    s64 sec_off = (s64)rd32(hdr + 0x240 + section * 0x10) * 0x200;
    memcpy(out->nonce, fsh + 0x140, 8);
    // HierarchicalSha256: layer[1] (at fs_header+0x08+0x38) = PFS0 data region.
    s64 l1_off = (s64)rd64(fsh + 0x08 + 0x38);
    out->pfs_size = (s64)rd64(fsh + 0x08 + 0x40);
    out->pfs_data_abs = sec_off + l1_off;

    // Read + decrypt the PFS0 header and tables (bounded) to list files.
    out->dir = malloc(0x10000);
    if (!out->dir) return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    rc = ctr_read(out, out->pfs_data_abs, out->dir, 0x10000);
    if (R_FAILED(rc)) return rc;
    if (memcmp(out->dir, "PFS0", 4) != 0) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    out->count = rd32(out->dir + 4);
    out->strsz = rd32(out->dir + 8);
    if (!out->count || out->count > 64 || out->strsz > 0x4000) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    out->data_start = 0x10 + (s64)out->count * 0x18 + out->strsz;
    if (out->data_start > 0x10000) return MAKERESULT(Module_Libnx, LibnxError_BadInput); // tables beyond our window
    return 0;
}

Result nca_exefs_read(NcaExefs *x, const char *name, void **data, s64 *size) {
    const u8 *ents = x->dir + 0x10;
    const char *strs = (const char *)(x->dir + 0x10 + (s64)x->count * 0x18);
    for (u32 i = 0; i < x->count; i++) {
        u64 off = rd64(ents + i * 0x18), sz = rd64(ents + i * 0x18 + 8);
        u32 noff = rd32(ents + i * 0x18 + 16);
        if (noff >= x->strsz || strncmp(strs + noff, name, x->strsz - noff) != 0) continue;
        void *buf = malloc(sz ? (size_t)sz : 1);
        if (!buf) return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
        Result rc = ctr_read(x, x->pfs_data_abs + x->data_start + (s64)off, buf, sz);
        if (R_FAILED(rc)) { free(buf); return rc; }
        *data = buf; *size = (s64)sz;
        return 0;
    }
    return MAKERESULT(Module_Libnx, LibnxError_NotFound);
}

void nca_exefs_close(NcaExefs *x) {
    free(x->dir);
    x->dir = NULL;
    if (x->cs_open) { ncmContentStorageClose(&x->cs); x->cs_open = false; }
}
