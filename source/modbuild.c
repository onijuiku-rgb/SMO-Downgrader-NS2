// SPDX-License-Identifier: MIT
// Assemble the downgrade mod on the SD card from the user's own cart:
//   sdmc:/SMO-Downgrader/smo-downgrader-ns2/
//     exefs.nsp  = memory-patched 1.0.0 main + 1.0.0 rtld/sdk/subsdk0 + bundled 1.3.0 main.npdm
//     romfs/     = the 1.0.0 versions of the 239 files 1.3.0 changed (from the base NCA RomFS)
//     mod.meta   = "SMO-Downgrader NS2"
#include "common.h"
#include "changed_files.h"
#include "npdm130_bin.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define OUT_DIR "sdmc:/SMO-Downgrader/smo-downgrader-ns2"
#define ROMFS_DEV "smobase"

// nso_patch.c
Result nso_build_patched_main(const u8 *in, size_t in_len, u8 **out, size_t *out_len);

static void wr32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void wr64(u8 *p, u64 v) { for (int i = 0; i < 8; i++) p[i] = (u8)(v >> (8 * i)); }

// Create every parent directory of a "sdmc:/.../a/b/c" path (not the leaf).
static void mkdirs(const char *path) {
    char buf[FS_MAX_PATH];
    snprintf(buf, sizeof buf, "%s", path);
    char *p = strchr(buf, ':'); // skip "sdmc:"
    p = p ? p + 1 : buf;
    if (*p == '/') p++;
    for (; *p; p++)
        if (*p == '/') { *p = 0; mkdir(buf, 0777); *p = '/'; }
}

typedef struct { const char *name; const u8 *data; u64 size; } ExeFile;

static Result write_exefs_nsp(const char *path, const ExeFile *files, int n) {
    u32 header_len = 0x10 + (u32)n * 0x18;
    u32 strtab = 0;
    for (int i = 0; i < n; i++) strtab += (u32)strlen(files[i].name) + 1;
    u32 data_start = (header_len + strtab + 0x1F) & ~0x1Fu; // 0x20-aligned
    u32 strtab_field = data_start - header_len;

    FILE *f = fopen(path, "wb");
    if (!f) return MAKERESULT(Module_Libnx, LibnxError_IoError);
    u8 *head = calloc(1, data_start);
    if (!head) { fclose(f); return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory); }
    memcpy(head, "PFS0", 4);
    wr32(head + 4, (u32)n);
    wr32(head + 8, strtab_field);
    u64 off = 0; u32 noff = 0;
    char *strs = (char *)head + header_len;
    for (int i = 0; i < n; i++) {
        u8 *e = head + 0x10 + i * 0x18;
        wr64(e, off); wr64(e + 8, files[i].size); wr32(e + 16, noff);
        u32 l = (u32)strlen(files[i].name) + 1;
        memcpy(strs + noff, files[i].name, l);
        noff += l; off += files[i].size;
    }
    bool ok = fwrite(head, 1, data_start, f) == data_start;
    free(head);
    for (int i = 0; i < n && ok; i++) ok = fwrite(files[i].data, 1, files[i].size, f) == files[i].size;
    fclose(f);
    return ok ? 0 : MAKERESULT(Module_Libnx, LibnxError_IoError);
}

static Result build_exefs(const SmoKeys *keys, const SmoContent *c) {
    NcaExefs x;
    Result rc = nca_exefs_open(keys, c->storage, &c->base_content, &x);
    if (R_FAILED(rc)) { log_msg("  exefs: open base NCA " RC_FMT "\n", RC_ARGS(rc)); return rc; }

    void *raw_main = NULL, *rtld = NULL, *sdk = NULL, *subsdk0 = NULL, *patched = NULL;
    s64 ms = 0, rs = 0, ss = 0, us = 0;
    size_t pl = 0;
    rc = nca_exefs_read(&x, "main", &raw_main, &ms);
    if (R_SUCCEEDED(rc)) rc = nca_exefs_read(&x, "rtld", &rtld, &rs);
    if (R_SUCCEEDED(rc)) rc = nca_exefs_read(&x, "sdk", &sdk, &ss);
    if (R_SUCCEEDED(rc)) rc = nca_exefs_read(&x, "subsdk0", &subsdk0, &us);
    nca_exefs_close(&x);
    if (R_FAILED(rc)) { log_msg("  exefs: read file " RC_FMT "\n", RC_ARGS(rc)); goto done; }

    log_msg("  patching main (memory patch)...\n");
    rc = nso_build_patched_main(raw_main, (size_t)ms, (u8 **)&patched, &pl);
    if (R_FAILED(rc)) { log_msg("  exefs: patch main " RC_FMT "\n", RC_ARGS(rc)); goto done; }

    ExeFile files[] = {
        {"main", patched, pl},
        {"main.npdm", npdm130_bin, npdm130_bin_size},
        {"rtld", rtld, (u64)rs},
        {"sdk", sdk, (u64)ss},
        {"subsdk0", subsdk0, (u64)us},
    };
    rc = write_exefs_nsp(OUT_DIR "/exefs.nsp", files, 5);
    log_msg(R_SUCCEEDED(rc) ? "  exefs.nsp written (%zu-byte main)\n" : "  exefs.nsp write failed\n", pl);
done:
    free(raw_main); free(rtld); free(sdk); free(subsdk0); free(patched);
    return rc;
}

static Result copy_romfs(const SmoContent *c) {
    FsStorage st;
    Result rc = fs_open_rom_storage(c->base_path, &st);
    if (R_FAILED(rc)) { log_msg("  romfs: open base " RC_FMT "\n", RC_ARGS(rc)); return rc; }
    rc = romfsMountFromStorage(st, 0, ROMFS_DEV);
    if (R_FAILED(rc)) { log_msg("  romfs: mount " RC_FMT "\n", RC_ARGS(rc)); return rc; }

    static u8 chunk[0x100000];
    int done = 0, failed = 0;
    for (int i = 0; i < SMO_CHANGED_FILE_COUNT; i++) {
        char src[FS_MAX_PATH], dst[FS_MAX_PATH];
        snprintf(src, sizeof src, "%s:/%s", ROMFS_DEV, kSmoChangedFiles[i]);
        snprintf(dst, sizeof dst, "%s/romfs/%s", OUT_DIR, kSmoChangedFiles[i]);
        mkdirs(dst);
        FILE *in = fopen(src, "rb"), *out = in ? fopen(dst, "wb") : NULL;
        bool ok = in && out;
        size_t r;
        while (ok && (r = fread(chunk, 1, sizeof chunk, in)) > 0) ok = fwrite(chunk, 1, r, out) == r;
        if (in) fclose(in);
        if (out) fclose(out);
        if (ok) done++; else { failed++; if (failed <= 3) log_msg("  romfs: failed %s\n", kSmoChangedFiles[i]); }
        if ((i & 31) == 31) { log_msg("  romfs: %d/%d\n", i + 1, SMO_CHANGED_FILE_COUNT); }
    }
    romfsUnmount(ROMFS_DEV);
    log_msg("  romfs: %d copied, %d failed\n", done, failed);
    return failed ? MAKERESULT(Module_Libnx, LibnxError_IoError) : 0;
}

Result mod_build(const SmoKeys *keys, const SmoContent *c) {
    mkdir("sdmc:/SMO-Downgrader", 0777);
    mkdir(OUT_DIR, 0777);
    mkdir(OUT_DIR "/romfs", 0777);

    log_msg("Building exefs.nsp...\n");
    Result rc = build_exefs(keys, c);
    if (R_FAILED(rc)) return rc;

    log_msg("Copying 1.0.0 data (%d files)...\n", SMO_CHANGED_FILE_COUNT);
    rc = copy_romfs(c);
    if (R_FAILED(rc)) return rc;

    FILE *m = fopen(OUT_DIR "/mod.meta", "wb");
    if (m) { fputs("SMO-Downgrader NS2", m); fclose(m); } // no trailing newline
    log_msg("Done: " OUT_DIR "\n");
    return 0;
}
