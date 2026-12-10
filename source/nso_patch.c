// SPDX-License-Identifier: MIT
// SMO 1.0.0's main with an ADAPTIVE nninitStartup, rebuilt uncompressed (fresh segment hashes).
// 1.0.0's nninitStartup asks for a 3200 MiB heap and never checks the result; on Switch 2 that fits only with kaiHEN's
// compat-ips build and its nnCompatThin memory patch, and otherwise the game aborts later. The replacement, placed in
// the free space after .text (0xbf1838..0xbf2000; the loader maps it, as make_hook_main.py's veneer proved), tries the
// full heap first: when it fits, everything is stock 1.0.0 (the 96 MiB gameplay-recording buffer included, so video
// capture works); when it does not, it takes the memfix heap (3120 MiB) and skips the recording buffer, exactly what
// make_memfix_main.py's patch does. One main for any kaiHEN.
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

#define NNINIT_STARTUP   0x536F34u   // 1.0.0 nninitStartup: sub sp,sp,#0x30
#define NNINIT_ORIG      0xD100C3FFu
#define CAVE             0xBF1840u   // after .text (which ends at 0xBF1838), before .rodata (0xBF2000)

// The adaptive nninitStartup at CAVE (devkitA64 as/ld, -Ttext=0xbf1840; calls: SetMemoryHeapSize PLT 0xbef528,
// AllocateMemoryBlock PLT 0xbef538, nn::init::InitializeAllocator 0x724ae4, EnableGamePlayRecording PLT 0xbef548):
//   sub sp,#0x30; str x19; stp x29,x30; add x29
//   w0 = SetMemoryHeapSize(0xC8000000); [sp] = w0; if (w0) SetMemoryHeapSize(0xC3000000)
//   AllocateMemoryBlock(&blk, 0x2400000); InitializeAllocator(blk, 0x2400000)
//   if ([sp] == 0) { AllocateMemoryBlock(&rec, 0x6000000); EnableGamePlayRecording(rec, 0x6000000) }
//   restore; ret
static const u32 kCave[] = {
    0xD100C3FF, 0xF9000BF3, 0xA9027BFD, 0x910083FD, 0x52B90000, 0x97FFF735, 0xB90003E0, 0x34000060,
    0x52B86000, 0x97FFF731, 0x52A04813, 0xD10023A0, 0xAA1303E1, 0x97FFF731, 0xF85F83A0, 0xAA1303E1,
    0x97ECCC99, 0xB94003E8, 0x350000E8, 0x910023E0, 0x52A0C001, 0x97FFF729, 0xF94007E0, 0x52A0C001,
    0x97FFF72A, 0xA9427BFD, 0xF9400BF3, 0x9100C3FF, 0xD65F03C0,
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
    // .text (segment 0): grow it over the gap to hold the adaptive nninitStartup, then jump there from the original.
    {
        const u32 text_end = seg_moff[0] + seg_size[0];
        const u32 cave_end = CAVE + (u32)sizeof kCave;
        const u32 at = NNINIT_STARTUP - seg_moff[0];
        if (seg_moff[0] != 0 || text_end > CAVE || cave_end > seg_moff[1] || at + 4 > seg_size[0] ||
            rd32(seg[0] + at) != NNINIT_ORIG) { rc = MAKERESULT(Module_Libnx, LibnxError_BadInput); goto done; }
        u8 *grown = realloc(seg[0], cave_end);
        if (!grown) { rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory); goto done; }
        seg[0] = grown;
        memset(seg[0] + text_end, 0, CAVE - text_end);
        for (unsigned i = 0; i < sizeof kCave / sizeof *kCave; i++) wr32(seg[0] + CAVE + i * 4, kCave[i]);
        seg_size[0] = cave_end;
        wr32(seg[0] + at, 0x14000000u | (((CAVE - NNINIT_STARTUP) >> 2) & 0x3FFFFFFu));  // b CAVE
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
