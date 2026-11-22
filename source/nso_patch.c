// SPDX-License-Identifier: MIT
// Bake the downgrader's memory patch into SMO 1.0.0's main NSO and rebuild it
// uncompressed, exactly as make_memfix_main.py does (that output boots on HW).
// Patch: 0x536F44 mov w0,#0xC8000000 -> #0xC3000000; 0x536F68 skip the 96 MiB alloc.
#include "common.h"
#include <switch/crypto/sha256.h>
#include <stdlib.h>
#include <string.h>

static u32 rd32(const u8 *p) { return (u32)p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static void wr32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

// Decompress one LZ4 block. Returns bytes written, or -1 on overrun.
static s64 lz4_decompress(const u8 *src, size_t srclen, u8 *dst, size_t dstlen) {
    size_t i = 0, o = 0;
    while (i < srclen) {
        u8 tok = src[i++];
        size_t lit = tok >> 4;
        if (lit == 15) { u8 b; do { if (i >= srclen) return -1; b = src[i++]; lit += b; } while (b == 255); }
        if (i + lit > srclen || o + lit > dstlen) return -1;
        memcpy(dst + o, src + i, lit); i += lit; o += lit;
        if (i >= srclen) break;
        if (i + 2 > srclen) return -1;
        size_t off = src[i] | (src[i + 1] << 8); i += 2;
        size_t ml = tok & 15;
        if (ml == 15) { u8 b; do { if (i >= srclen) return -1; b = src[i++]; ml += b; } while (b == 255); }
        ml += 4;
        if (off == 0 || off > o || o + ml > dstlen) return -1;
        size_t st = o - off;
        for (size_t k = 0; k < ml; k++) dst[o + k] = dst[st + k]; // overlap-safe
        o += ml;
    }
    return (s64)o;
}

static const struct { u32 mem_off, orig, patched; } kPatches[] = {
    {0x536F44, 0x52B90000, 0x52B86000}, // mov w0,#0xC8000000 -> #0xC3000000
    {0x536F68, 0x910023E0, 0x14000006}, // add x0,sp,#8 -> b +0x18 (skip 96 MiB alloc)
};

Result nso_build_patched_main(const u8 *in, size_t in_len, u8 **out, size_t *out_len) {
    if (in_len < 0x100 || memcmp(in, "NSO0", 4) != 0) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    u32 flags = rd32(in + 0xC);
    u8 *seg[3] = {0}; u32 seg_moff[3], seg_size[3];
    Result rc = 0;
    for (int s = 0; s < 3; s++) {
        u32 foff = rd32(in + 0x10 + s * 0x10);
        seg_moff[s] = rd32(in + 0x14 + s * 0x10);
        seg_size[s] = rd32(in + 0x18 + s * 0x10);
        u32 csize = rd32(in + 0x60 + s * 4);
        if ((u64)foff + csize > in_len) { rc = MAKERESULT(Module_Libnx, LibnxError_BadInput); goto done; }
        seg[s] = malloc(seg_size[s] ? seg_size[s] : 1);
        if (!seg[s]) { rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory); goto done; }
        if (flags & (1u << s)) {
            if (lz4_decompress(in + foff, csize, seg[s], seg_size[s]) != (s64)seg_size[s]) { rc = MAKERESULT(Module_Libnx, LibnxError_BadInput); goto done; }
        } else {
            if (csize < seg_size[s]) { rc = MAKERESULT(Module_Libnx, LibnxError_BadInput); goto done; }
            memcpy(seg[s], in + foff, seg_size[s]);
        }
    }
    // Patch .text (segment 0).
    for (unsigned p = 0; p < sizeof kPatches / sizeof *kPatches; p++) {
        u32 at = kPatches[p].mem_off - seg_moff[0];
        if (at + 4 > seg_size[0] || rd32(seg[0] + at) != kPatches[p].orig) { rc = MAKERESULT(Module_Libnx, LibnxError_BadInput); goto done; }
        wr32(seg[0] + at, kPatches[p].patched);
    }
    // Module name (right after the 0x100 header, kept where it is).
    u32 name_off = rd32(in + 0x1C), name_size = rd32(in + 0x2C);
    if ((u64)name_off + name_size > in_len) { rc = MAKERESULT(Module_Libnx, LibnxError_BadInput); goto done; }

    // Rebuild: 0x100 header + name + 16-aligned uncompressed segments, fresh hashes.
    u64 cap = 0x100 + name_size + 0x30;
    for (int s = 0; s < 3; s++) cap += seg_size[s] + 0x10;
    u8 *buf = calloc(1, cap);
    if (!buf) { rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory); goto done; }
    memcpy(buf, in, 0x100);
    wr32(buf + 0xC, 0x38);    // all segments uncompressed, hash-checked
    wr32(buf + 0x1C, 0x100);  // module name offset
    memcpy(buf + 0x100, in + name_off, name_size);
    u64 pos = 0x100 + name_size;
    for (int s = 0; s < 3; s++) {
        pos = (pos + 0xF) & ~(u64)0xF;
        wr32(buf + 0x10 + s * 0x10, (u32)pos);
        wr32(buf + 0x14 + s * 0x10, seg_moff[s]);
        wr32(buf + 0x18 + s * 0x10, seg_size[s]);
        wr32(buf + 0x60 + s * 4, seg_size[s]);
        sha256CalculateHash(buf + 0xA0 + s * 0x20, seg[s], seg_size[s]);
        memcpy(buf + pos, seg[s], seg_size[s]);
        pos += seg_size[s];
    }
    *out = buf; *out_len = (size_t)pos;
done:
    for (int s = 0; s < 3; s++) free(seg[s]);
    return rc;
}
