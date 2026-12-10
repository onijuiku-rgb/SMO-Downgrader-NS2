// SPDX-License-Identifier: MIT
// kaiHEN FS session + opening an NCA section (by path) as a batch-read storage.
// Switch 2 (23.0.0+) reads cart content by path via OpenDataStorageByPathForBatchRead;
// the kaiHEN FS session (cmd 213) does the same with HEN's permissions.
// Mount/command machinery adapted from ns2-fwftp/source/vfs.c.
#include "common.h"
#include <kaihen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Service g_hen_fs, g_ldr;
static bool g_have_hen_fs, g_have_ldr;

void fs_hen_open(void) {
    Service ro, hen;
    Result rc = kaihenGetRoSession(&ro);
    if (R_SUCCEEDED(rc)) rc = kaihenOpenHomebrewSession(&ro, &hen);
    if (R_FAILED(rc)) { log_msg("kaiHEN session: " RC_FMT " (HEN methods skipped)\n", RC_ARGS(rc)); return; }
    Handle h = INVALID_HANDLE;
    if (R_SUCCEEDED(henGetFilesystemRoot(&hen, &h))) { serviceCreate(&g_hen_fs, h); g_have_hen_fs = true; }
    h = INVALID_HANDLE;
    if (R_SUCCEEDED(henGetLoaderRoot(&hen, &h))) { serviceCreate(&g_ldr, h); g_have_ldr = true; }
    serviceClose(&hen);
    log_msg("kaiHEN fs root: %s, loader root: %s\n", g_have_hen_fs ? "OK" : "no", g_have_ldr ? "OK" : "no");
}

void fs_hen_close(void) {
    if (g_have_hen_fs) { serviceClose(&g_hen_fs); g_have_hen_fs = false; }
    if (g_have_ldr) { serviceClose(&g_ldr); g_have_ldr = false; }
}

// fsp-ldr OpenCodeFileSystem (0) on kaiHEN's loader root (Switch 2 layout, as kaidump and smo-update-dump use it): the
// code filesystem the loader would boot, decrypted by the system. For the application id on the GameCard, while the
// game is not running, that is the cart's BASE program: 1.0.0. No keys involved.
Result fs_open_base_code_fs(u64 program_id, FsFileSystem *out) {
    if (!g_have_ldr) return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    static const u8 attrs[] = {0, 1, 0xF};
    Result rc = 0;
    for (unsigned i = 0; i < sizeof attrs; i++) {
        const struct { u8 attr; u8 storage_id; u8 pad[6]; u64 program_id; } in = {attrs[i], NcmStorageId_GameCard, {0}, program_id};
        static u8 code_info[0x1a4];
        rc = serviceDispatchIn(&g_ldr, 0, in, .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                               .buffers = {{code_info, sizeof code_info}}, .out_num_objects = 1, .out_objects = &out->s);
        log_msg("  code (loader) GameCard attr=0x%x -> %s " RC_FMT "\n", attrs[i], R_SUCCEEDED(rc) ? "OK" : "fail", RC_ARGS(rc));
        if (R_SUCCEEDED(rc)) return 0;
    }
    return rc;
}

static const u8 g_attrs[] = {0, 1, 0xF};

// OpenDataStorageByPathForBatchRead (cmd 213) on HEN's fsp-srv session.
static Result hen_path_batch(const char *path, u32 type, u8 attr, FsStorage *out) {
    if (!g_have_hen_fs) return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    const struct { u8 attr; u8 pad[3]; u32 type; } in = { attr, {0}, type };
    char buf[FS_MAX_PATH];
    snprintf(buf, sizeof buf, "%s", path);
    return serviceDispatchIn(&g_hen_fs, 213, in,
        .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_In},
        .buffers = {{buf, FS_MAX_PATH}},
        .out_num_objects = 1, .out_objects = &out->s);
}

// OpenFileSystemWithId (cmd 10) on HEN's fsp-srv session, with id (0 = by path).
static Result hen_with_id(u64 id, u32 type, u8 attr, const char *path, FsFileSystem *out) {
    if (!g_have_hen_fs) return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    const struct { u8 attr; u32 type; u64 id; } in = { attr, type, id };
    char buf[FS_MAX_PATH];
    snprintf(buf, sizeof buf, "%s", path);
    return serviceDispatchIn(&g_hen_fs, 10, in,
        .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_In},
        .buffers = {{buf, FS_MAX_PATH}},
        .out_num_objects = 1, .out_objects = &out->s);
}

// Open the gamecard SECURE partition through kaiHEN's fs session (the plain app
// device-operator path aborts on permission). OpenDeviceOperator=400, then on it
// GetGameCardHandle=202, then OpenGameCardFileSystem=31 on the fs root.
Result fs_hen_gamecard_secure(FsFileSystem *out) {
    if (!g_have_hen_fs) return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    Service devop;
    Result rc = serviceDispatch(&g_hen_fs, 400, .out_num_objects = 1, .out_objects = &devop);
    log_msg("    gc: OpenDeviceOperator(400) -> " RC_FMT "\n", RC_ARGS(rc));
    if (R_FAILED(rc)) return rc;
    FsGameCardHandle handle = {0};
    rc = serviceDispatchOut(&devop, 202, handle);
    log_msg("    gc: GetGameCardHandle(202) -> " RC_FMT " handle=0x%x\n", RC_ARGS(rc), handle.value);
    serviceClose(&devop);
    if (R_FAILED(rc)) return rc;
    const struct { FsGameCardHandle handle; u32 partition; } in = { handle, FsGameCardPartition_Secure };
    rc = serviceDispatchIn(&g_hen_fs, 31, in, .out_num_objects = 1, .out_objects = &out->s);
    log_msg("    gc: OpenGameCardFileSystem(31) -> " RC_FMT "\n", RC_ARGS(rc));
    return rc;
}

Result fs_open_rom_storage(const char *nca_path, FsStorage *out) {
    Result rc = MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    for (unsigned i = 0; i < sizeof g_attrs; i++) {
        FsStorageForBatchRead batch;
        rc = fsOpenDataStorageByPathForBatchRead(&batch, nca_path, (FsContentAttributes)g_attrs[i], (FsFileSystemType)SMO_SECTION_ROM);
        log_msg("  rom batch (app) attr=0x%x -> %s " RC_FMT "\n", g_attrs[i], R_SUCCEEDED(rc) ? "OK" : "fail", RC_ARGS(rc));
        if (R_SUCCEEDED(rc)) { out->s = batch.s; return 0; }
    }
    for (unsigned i = 0; i < sizeof g_attrs; i++) {
        rc = hen_path_batch(nca_path, SMO_SECTION_ROM, g_attrs[i], out);
        log_msg("  rom batch (HEN) attr=0x%x -> %s " RC_FMT "\n", g_attrs[i], R_SUCCEEDED(rc) ? "OK" : "fail", RC_ARGS(rc));
        if (R_SUCCEEDED(rc)) return 0;
    }
    return rc;
}

// The same batch-read route for an NCA's Code (ExeFS) section: the system decrypts it, so no keys are needed when it
// is allowed. Logs each attempt.
Result fs_open_code_storage(const char *nca_path, FsStorage *out) {
    Result rc = MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    for (unsigned i = 0; i < sizeof g_attrs; i++) {
        FsStorageForBatchRead batch;
        rc = fsOpenDataStorageByPathForBatchRead(&batch, nca_path, (FsContentAttributes)g_attrs[i], (FsFileSystemType)SMO_SECTION_CODE);
        log_msg("  code batch (app) attr=0x%x -> %s " RC_FMT "\n", g_attrs[i], R_SUCCEEDED(rc) ? "OK" : "fail", RC_ARGS(rc));
        if (R_SUCCEEDED(rc)) { out->s = batch.s; return 0; }
    }
    for (unsigned i = 0; i < sizeof g_attrs; i++) {
        rc = hen_path_batch(nca_path, SMO_SECTION_CODE, g_attrs[i], out);
        log_msg("  code batch (HEN) attr=0x%x -> %s " RC_FMT "\n", g_attrs[i], R_SUCCEEDED(rc) ? "OK" : "fail", RC_ARGS(rc));
        if (R_SUCCEEDED(rc)) return 0;
    }
    return rc;
}

Result fs_open_code_fs(const char *nca_path, FsFileSystem *out) {
    // id = 0: open the content AT THIS PATH directly (no program-id patch resolution).
    Result rc = fsOpenFileSystem(out, (FsFileSystemType)SMO_SECTION_CODE, nca_path);
    log_msg("  code OpenFileSystem(Code) -> %s " RC_FMT "\n", R_SUCCEEDED(rc) ? "OK" : "fail", RC_ARGS(rc));
    if (R_SUCCEEDED(rc)) return 0;
    for (unsigned i = 0; i < sizeof g_attrs; i++) {
        rc = fsOpenFileSystemWithId(out, 0, (FsFileSystemType)SMO_SECTION_CODE, nca_path, (FsContentAttributes)g_attrs[i]);
        log_msg("  code WithId(0,Code) attr=0x%x -> %s " RC_FMT "\n", g_attrs[i], R_SUCCEEDED(rc) ? "OK" : "fail", RC_ARGS(rc));
        if (R_SUCCEEDED(rc)) return 0;
    }
    for (unsigned i = 0; i < sizeof g_attrs; i++) {
        rc = hen_with_id(0, SMO_SECTION_CODE, g_attrs[i], nca_path, out);
        log_msg("  code WithId(0,Code) (HEN) attr=0x%x -> %s " RC_FMT "\n", g_attrs[i], R_SUCCEEDED(rc) ? "OK" : "fail", RC_ARGS(rc));
        if (R_SUCCEEDED(rc)) return 0;
    }
    return rc;
}

// PFS0 (ExeFS): "PFS0", u32 count, u32 strtab size, u32 pad; then count entries of
// {u64 offset, u64 size, u32 name_off, u32 pad}; then the string table; then data.
Result fs_pfs0_find(FsStorage *st, const char *name, s64 *data_off, s64 *size) {
    u8 hdr[0x10];
    Result rc = fsStorageRead(st, 0, hdr, sizeof hdr);
    if (R_FAILED(rc)) return rc;
    if (memcmp(hdr, "PFS0", 4) != 0) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    u32 count = *(u32 *)(hdr + 4), strsz = *(u32 *)(hdr + 8);
    if (!count || count > 64 || strsz > 0x4000) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    u32 table = count * 0x18;
    s64 data_start = 0x10 + table + strsz;
    u8 *ents = malloc(table);
    char *strs = malloc(strsz);
    rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    if (ents && strs
        && R_SUCCEEDED(fsStorageRead(st, 0x10, ents, table))
        && R_SUCCEEDED(fsStorageRead(st, 0x10 + table, strs, strsz))) {
        rc = MAKERESULT(Module_Libnx, LibnxError_NotFound);
        for (u32 i = 0; i < count; i++) {
            u64 off = *(u64 *)(ents + i * 0x18);
            u64 sz = *(u64 *)(ents + i * 0x18 + 8);
            u32 noff = *(u32 *)(ents + i * 0x18 + 16);
            if (noff < strsz && !strncmp(strs + noff, name, strsz - noff)) {
                *data_off = data_start + (s64)off;
                *size = (s64)sz;
                rc = 0;
                break;
            }
        }
    }
    free(ents);
    free(strs);
    return rc;
}
