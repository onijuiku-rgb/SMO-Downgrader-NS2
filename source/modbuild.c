// SPDX-License-Identifier: MIT
// Install SMO 1.0.0 for kaiHEN from the user's own cart, straight into the game's kaiHEN folder:
//   sdmc:/kaihen/contents/0100000000010000/
//     exefs.nsp      1.0.0's code from the cart (main with the adaptive memory setup), main.npdm, rtld, sdk, subsdk0 (it replaces the installed
//                    version's ExeFS whole; kaiHEN keeps the game's own signed main.npdm for the process whatever the
//                    package holds, so 1.0.0's own goes in it)
//     romfs.bin      1.0.0's whole RomFS (about 5.5 GB), copied as it is from the cart's base program
//     romfs.replace  empty: romfs.bin is the WHOLE RomFS, not a layer over the installed version's
// Mods' loose exefs/ and romfs/ folders there still apply on top. main's nninitStartup picks the memory at boot:
// 1.0.0's own (video capture works) with kaiHEN's compat-ips build and its nnCompatThin memory IPS, as the randomizer
// ships them, else the memfix memory (no video capture). So it boots on any kaiHEN.
#include "common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KAIHEN_DIR "/kaihen/contents/0100000000010000"
// nso_patch.c: 1.0.0's main with the adaptive nninitStartup, rebuilt uncompressed
Result nso_build_patched_main(const u8 *in, size_t in_len, u8 **out, size_t *out_len);
#define ROMFS_CHUNK 0x1000000                // 16 MiB per read/write (RING of them in flight)
#define ROMFS_SPARE (64ull * 1024 * 1024)    // free space kept beyond romfs.bin

static void wr32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void wr64(u8 *p, u64 v) { for (int i = 0; i < 8; i++) p[i] = (u8)(v >> (8 * i)); }

typedef struct { const char *name; const u8 *data; u64 size; } ExeFile;

static FsFileSystem *sd(void) { return fsdevGetDeviceFileSystem("sdmc"); }

// Every directory of an absolute SD path ("/a/b/c"), itself included. Existing ones are fine.
static void sd_mkdirs(const char *path) {
    char buf[FS_MAX_PATH];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1;; p++) {
        if (*p == '/' || *p == 0) {
            const char c = *p;
            *p = 0;
            fsFsCreateDirectory(sd(), buf);
            *p = c;
            if (!c) break;
        }
    }
}

// Writes `len` bytes as a new file at `path` (replacing it).
static Result sd_write_new(const char *path, const void *data, u64 len) {
    fsFsDeleteFile(sd(), path);
    Result rc = fsFsCreateFile(sd(), path, (s64)len, 0);
    if (R_FAILED(rc)) return rc;
    if (!len) return 0;
    FsFile f;
    rc = fsFsOpenFile(sd(), path, FsOpenMode_Write, &f);
    if (R_FAILED(rc)) return rc;
    rc = fsFileWrite(&f, 0, data, len, FsWriteOption_Flush);
    fsFileClose(&f);
    return rc;
}

// Moves a finished `<path>.tmp` over `path`.
static Result sd_commit(const char *path) {
    char tmp[FS_MAX_PATH];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    fsFsDeleteFile(sd(), path);
    return fsFsRenameFile(sd(), tmp, path);
}

// A PFS0 (the ExeFS package format) in memory.
static u8 *build_pfs0(const ExeFile *files, int n, u64 *out_len) {
    u32 header_len = 0x10 + (u32)n * 0x18;
    u32 strtab = 0;
    for (int i = 0; i < n; i++) strtab += (u32)strlen(files[i].name) + 1;
    u32 data_start = (header_len + strtab + 0x1F) & ~0x1Fu; // 0x20-aligned
    u64 total = data_start;
    for (int i = 0; i < n; i++) total += files[i].size;
    u8 *p = calloc(1, total);
    if (!p) return NULL;
    memcpy(p, "PFS0", 4);
    wr32(p + 4, (u32)n);
    wr32(p + 8, data_start - header_len);
    u64 off = 0;
    u32 noff = 0;
    char *strs = (char *)p + header_len;
    for (int i = 0; i < n; i++) {
        u8 *e = p + 0x10 + i * 0x18;
        wr64(e, off);
        wr64(e + 8, files[i].size);
        wr32(e + 16, noff);
        u32 l = (u32)strlen(files[i].name) + 1;
        memcpy(strs + noff, files[i].name, l);
        memcpy(p + data_start + off, files[i].data, files[i].size);
        noff += l;
        off += files[i].size;
    }
    *out_len = total;
    return p;
}

static const char *const kExeNames[] = {"main", "main.npdm", "rtld", "sdk", "subsdk0"};
enum { N_EXE = sizeof kExeNames / sizeof kExeNames[0] };

// Without keys, 1: the loader's code filesystem for the cart (what kaidump reads).
static Result read_exefs_loader(void *data[N_EXE], s64 size[N_EXE]) {
    FsFileSystem fs;
    Result rc = fs_open_base_code_fs(SMO_PROGRAM_ID, &fs);
    if (R_FAILED(rc)) return rc;
    for (int i = 0; i < N_EXE && R_SUCCEEDED(rc); i++) {
        char path[32];
        snprintf(path, sizeof path, "/%s", kExeNames[i]);
        FsFile f;
        rc = fsFsOpenFile(&fs, path, FsOpenMode_Read, &f);
        if (R_FAILED(rc)) break;
        rc = fsFileGetSize(&f, &size[i]);
        if (R_SUCCEEDED(rc) && !(data[i] = malloc(size[i] ? (size_t)size[i] : 1)))
            rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
        u64 got = 0;
        if (R_SUCCEEDED(rc)) rc = fsFileRead(&f, 0, data[i], (u64)size[i], FsReadOption_None, &got);
        if (R_SUCCEEDED(rc) && got != (u64)size[i]) rc = MAKERESULT(Module_Libnx, LibnxError_IoError);
        fsFileClose(&f);
    }
    fsFsClose(&fs);
    return rc;
}

// Without keys, 2: the base NCA's Code section through fsp-srv (batch read), parsed as the PFS0 it is.
static Result read_exefs_keyless(const SmoContent *c, void *data[N_EXE], s64 size[N_EXE]) {
    FsStorage st;
    Result rc = fs_open_code_storage(c->base_path, &st);
    if (R_FAILED(rc)) return rc;
    for (int i = 0; i < N_EXE && R_SUCCEEDED(rc); i++) {
        s64 off = 0;
        rc = fs_pfs0_find(&st, kExeNames[i], &off, &size[i]);
        if (R_SUCCEEDED(rc) && !(data[i] = malloc(size[i] ? (size_t)size[i] : 1)))
            rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
        if (R_SUCCEEDED(rc)) rc = fsStorageRead(&st, off, data[i], (u64)size[i]);
    }
    fsStorageClose(&st);
    return rc;
}

// With the user's prod.keys: the raw NCA, decrypted in the app.
static Result read_exefs_keyed(const SmoKeys *keys, const SmoContent *c, void *data[N_EXE], s64 size[N_EXE]) {
    NcaExefs x;
    Result rc = nca_exefs_open(keys, c->storage, &c->base_content, &x);
    if (R_FAILED(rc)) { log_msg("  exefs: open base NCA " RC_FMT "\n", RC_ARGS(rc)); return rc; }
    for (int i = 0; i < N_EXE && R_SUCCEEDED(rc); i++) rc = nca_exefs_read(&x, kExeNames[i], &data[i], &size[i]);
    nca_exefs_close(&x);
    return rc;
}

static Result build_exefs(const SmoKeys *keys, const SmoContent *c) {
    static const char *const *const names = kExeNames;
    enum { N = N_EXE };
    void *data[N] = {0};
    s64 size[N] = {0};
    log_msg("  trying to read the code without keys...\n");
    Result rc = read_exefs_loader(data, size);
    if (R_FAILED(rc)) {
        for (int i = 0; i < N; i++) { free(data[i]); data[i] = NULL; }
        rc = read_exefs_keyless(c, data, size);
    }
    if (R_SUCCEEDED(rc)) {
        log_msg("  OK: code read without keys (prod.keys not needed)\n");
    } else {
        for (int i = 0; i < N; i++) { free(data[i]); data[i] = NULL; }
        if (!keys->have) {
            log_msg("  the system did not give the code (" RC_FMT "), and there is no prod.keys:\n"
                    "  put your console's prod.keys at sdmc:/switch/prod.keys and try again\n", RC_ARGS(rc));
            return rc;
        }
        log_msg("  not without keys (" RC_FMT "): decrypting with prod.keys\n", RC_ARGS(rc));
        rc = read_exefs_keyed(keys, c, data, size);
    }
    if (R_FAILED(rc)) { log_msg("  exefs: read file " RC_FMT "\n", RC_ARGS(rc)); goto done; }

    // Only 1.0.0's main runs the downgrade: refuse anything else.
    u8 id[0x10];
    char hex[33];
    if (!nso_build_id(data[0], (size_t)size[0], id) || memcmp(id, kBuildId100, sizeof id) != 0) {
        hex16(id, hex);
        log_msg("  exefs: the cart's base main is not SMO 1.0.0 (build id %s)\n", hex);
        rc = MAKERESULT(Module_Libnx, LibnxError_BadInput);
        goto done;
    }
    log_msg("  main is SMO 1.0.0 (3CA12DFA...)\n");
    {  // the adaptive nninitStartup: full 1.0.0 memory where it fits, the memfix memory elsewhere (any kaiHEN)
        u8 *patched = NULL;
        size_t plen = 0;
        rc = nso_build_patched_main(data[0], (size_t)size[0], &patched, &plen);
        if (R_FAILED(rc)) { log_msg("  exefs: adaptive memory setup " RC_FMT "\n", RC_ARGS(rc)); goto done; }
        free(data[0]);
        data[0] = patched;
        size[0] = (s64)plen;
        log_msg("  main: adaptive memory (stock with kaiHEN compat-ips, memfix on any other kaiHEN)\n");
    }

    ExeFile files[N];
    for (int i = 0; i < N; i++) files[i] = (ExeFile){names[i], data[i], (u64)size[i]};
    u64 len = 0;
    u8 *nsp = build_pfs0(files, N, &len);
    if (!nsp) { rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory); goto done; }
    rc = sd_write_new(KAIHEN_DIR "/exefs.nsp.tmp", nsp, len);
    free(nsp);
    if (R_SUCCEEDED(rc)) rc = sd_commit(KAIHEN_DIR "/exefs.nsp");
    log_msg(R_SUCCEEDED(rc) ? "  exefs.nsp written (%llu bytes)\n" : "  exefs.nsp write failed\n",
            (unsigned long long)len);
    if (R_FAILED(rc)) log_msg("  " RC_FMT "\n", RC_ARGS(rc));
done:
    for (int i = 0; i < N; i++) free(data[i]);
    return rc;
}

// The cart's 1.0.0 RomFS as one file: the base program's RomFS storage, which the system already decrypts and
// checks, is exactly the RomFS image kaiHEN reads from romfs.bin. A reader thread fills a ring of buffers from the cart
// while this thread writes them to the SD card, so the two run at once instead of taking turns.
#define RING 4

typedef struct {
    FsStorage *st;
    s64 total;
    u8 *buf[RING];
    u64 len[RING];
    Semaphore free_slots, full_slots;
    Result rc;            // the first read error (0 = none)
    volatile bool stop;   // set by the writer when it gives up
    u64 wait_ticks;       // time the reader waited for a free buffer (the SD card was the slower side)
} CopyRing;

static volatile s64 g_copy_done, g_copy_total;
static volatile u64 g_copy_start;

bool build_progress(s64 *done, s64 *total, double *mb_per_s) {
    const s64 t = g_copy_total;
    if (t <= 0) return false;
    const s64 d = g_copy_done;
    const double secs = g_copy_start ? armTicksToNs(armGetSystemTick() - g_copy_start) / 1e9 : 0.0;
    *done = d;
    *total = t;
    *mb_per_s = secs > 0.5 ? d / 1e6 / secs : 0.0;
    return true;
}

static void reader_main(void *arg) {
    CopyRing *r = arg;
    s64 off = 0;
    for (int slot = 0; off < r->total && !r->stop; slot = (slot + 1) % RING) {
        const u64 t0 = armGetSystemTick();
        semaphoreWait(&r->free_slots);
        r->wait_ticks += armGetSystemTick() - t0;
        if (r->stop) break;
        const u64 n = (u64)(r->total - off) < ROMFS_CHUNK ? (u64)(r->total - off) : ROMFS_CHUNK;
        Result rc = fsStorageRead(r->st, off, r->buf[slot], n);
        if (R_FAILED(rc)) {
            r->rc = rc;
            log_msg("  romfs: read at %lld " RC_FMT "\n", (long long)off, RC_ARGS(rc));
            r->len[slot] = 0;
            semaphoreSignal(&r->full_slots);  // the writer sees len 0 and stops
            return;
        }
        r->len[slot] = n;
        off += (s64)n;
        semaphoreSignal(&r->full_slots);
    }
}

// True when romfs.bin is already the cart's RomFS: the same size, and its first and last MiB match. Saves the long copy
// when the app is run again.
static bool romfs_already_there(FsStorage *st, s64 total) {
    FsFile f;
    if (R_FAILED(fsFsOpenFile(sd(), KAIHEN_DIR "/romfs.bin", FsOpenMode_Read, &f))) return false;
    s64 size = 0;
    bool same = R_SUCCEEDED(fsFileGetSize(&f, &size)) && size == total;
    const u64 span = total < 0x100000 ? (u64)total : 0x100000;
    u8 *a = same ? malloc(span) : NULL, *b = same ? malloc(span) : NULL;
    if (same && (!a || !b)) same = false;
    const s64 offs[2] = {0, total - (s64)span};
    for (int i = 0; same && i < 2; i++) {
        u64 got = 0;
        same = R_SUCCEEDED(fsStorageRead(st, offs[i], a, span)) &&
               R_SUCCEEDED(fsFileRead(&f, offs[i], b, span, FsReadOption_None, &got)) && got == span &&
               memcmp(a, b, span) == 0;
    }
    free(a);
    free(b);
    fsFileClose(&f);
    return same;
}

static Result build_romfs(const SmoContent *c) {
    FsStorage st;
    Result rc = fs_open_rom_storage(c->base_path, &st);
    if (R_FAILED(rc)) { log_msg("  romfs: open base " RC_FMT "\n", RC_ARGS(rc)); return rc; }
    s64 total = 0;
    rc = fsStorageGetSize(&st, &total);
    if (R_FAILED(rc) || total <= 0) {
        log_msg("  romfs: size " RC_FMT "\n", RC_ARGS(rc));
        fsStorageClose(&st);
        return R_FAILED(rc) ? rc : MAKERESULT(Module_Libnx, LibnxError_BadInput);
    }

    if (romfs_already_there(&st, total)) {
        log_msg("  romfs.bin is already there and matches the cart: kept (delete it to copy it again)\n");
        fsStorageClose(&st);
        return 0;
    }

    s64 free_space = 0;
    fsFsGetFreeSpace(sd(), "/", &free_space);
    log_msg("  romfs: %.2f GB to copy, %.2f GB free on the SD card\n", total / 1e9, free_space / 1e9);
    if ((u64)free_space < (u64)total + ROMFS_SPARE) {
        log_msg("  romfs: not enough free space (it needs %.2f GB)\n", ((u64)total + ROMFS_SPARE) / 1e9);
        fsStorageClose(&st);
        return MAKERESULT(Module_Libnx, LibnxError_IoError);
    }

    const char *tmp = KAIHEN_DIR "/romfs.bin.tmp";
    fsFsDeleteFile(sd(), tmp);
    // Grown as it is written (append). Creating it at its full size first was slower on an exFAT SanDisk Ultra.
    FsFile f;
    rc = fsFsCreateFile(sd(), tmp, 0, 0);
    if (R_SUCCEEDED(rc)) rc = fsFsOpenFile(sd(), tmp, FsOpenMode_Write | FsOpenMode_Append, &f);
    if (R_FAILED(rc)) {
        log_msg("  romfs: create " RC_FMT "\n", RC_ARGS(rc));
        fsStorageClose(&st);
        return rc;
    }

    static CopyRing r;
    memset(&r, 0, sizeof r);
    r.st = &st;
    r.total = total;
    for (int i = 0; i < RING && R_SUCCEEDED(rc); i++)
        if (!(r.buf[i] = malloc(ROMFS_CHUNK))) rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    semaphoreInit(&r.free_slots, RING);
    semaphoreInit(&r.full_slots, 0);
    Thread reader;
    bool reader_live = false;
    if (R_SUCCEEDED(rc)) rc = threadCreate(&reader, reader_main, &r, NULL, 0x10000, 0x2C, -2);
    if (R_SUCCEEDED(rc)) rc = threadStart(&reader);
    if (R_SUCCEEDED(rc)) reader_live = true;

    g_copy_total = total;
    g_copy_done = 0;
    g_copy_start = armGetSystemTick();
    u64 write_wait = 0;  // time this thread waited for a filled buffer (the cart was the slower side)
    s64 next_report = total / 10;
    s64 off = 0;
    for (int slot = 0; R_SUCCEEDED(rc) && off < total; slot = (slot + 1) % RING) {
        const u64 t0 = armGetSystemTick();
        semaphoreWait(&r.full_slots);
        write_wait += armGetSystemTick() - t0;
        if (!r.len[slot]) { rc = r.rc ? r.rc : MAKERESULT(Module_Libnx, LibnxError_IoError); break; }
        rc = fsFileWrite(&f, off, r.buf[slot], r.len[slot], FsWriteOption_None);
        if (R_FAILED(rc)) {
            log_msg("  romfs: write at %lld " RC_FMT "%s\n", (long long)off, RC_ARGS(rc),
                    off >= 0xFFFFFFFFll - ROMFS_CHUNK ? " (a FAT32 SD card cannot hold a 4 GB+ file: use exFAT)" : "");
            break;
        }
        off += (s64)r.len[slot];
        g_copy_done = off;
        semaphoreSignal(&r.free_slots);
        if (off >= next_report || off == total) {  // the UI's bar is live; the log only notes every 10%
            double mbps = 0;
            s64 d, t;
            build_progress(&d, &t, &mbps);
            log_msg("  romfs: %3.0f%%  (%.2f / %.2f GB, %.0f MB/s)\n", 100.0 * off / total, off / 1e9, total / 1e9, mbps);
            next_report += total / 10;
        }
    }
    r.stop = true;
    semaphoreSignal(&r.free_slots);  // wake the reader if it waits for a slot
    if (reader_live) { threadWaitForExit(&reader); threadClose(&reader); }
    for (int i = 0; i < RING; i++) free(r.buf[i]);
    if (R_SUCCEEDED(rc)) rc = fsFileFlush(&f);
    fsFileClose(&f);
    fsStorageClose(&st);
    const double secs = armTicksToNs(armGetSystemTick() - g_copy_start) / 1e9;
    log_msg("  romfs: %.0f s; waited on the cart %.0f s, on the SD card %.0f s\n", secs, armTicksToNs(write_wait) / 1e9,
            armTicksToNs(r.wait_ticks) / 1e9);
    g_copy_total = 0;
    if (R_FAILED(rc)) { fsFsDeleteFile(sd(), tmp); return rc; }
    rc = sd_commit(KAIHEN_DIR "/romfs.bin");
    log_msg(R_SUCCEEDED(rc) ? "  romfs.bin written\n" : "  romfs.bin rename failed\n");
    return rc;
}

Result mod_build(const SmoKeys *keys, const SmoContent *c) {
    sd_mkdirs(KAIHEN_DIR);
    log_msg("Installing SMO 1.0.0 for kaiHEN in sdmc:" KAIHEN_DIR "\n");

    log_msg("Building exefs.nsp...\n");
    Result rc = build_exefs(keys, c);
    if (R_FAILED(rc)) return rc;

    log_msg("Copying the 1.0.0 RomFS to romfs.bin (a few minutes)...\n");
    rc = build_romfs(c);
    if (R_FAILED(rc)) return rc;

    rc = sd_write_new(KAIHEN_DIR "/romfs.replace", NULL, 0);
    log_msg(R_SUCCEEDED(rc) ? "  romfs.replace written\n" : "  romfs.replace failed\n");
    if (R_FAILED(rc)) return rc;
    fsFsCommit(sd());
    log_msg("Done: sdmc:" KAIHEN_DIR "\n");
    return 0;
}
