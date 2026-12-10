// SPDX-License-Identifier: MIT
// SMO-Downgrader NS2: builds the SMO 1.0.0 Moader downgrade mod from the user's
// own cartridge, on-console. Stage 0 resolves the cart's base Program NCA;
// Stage 1 proves we can read base 1.0.0 ExeFS/RomFS and the 1.3.0 main.npdm.
#pragma once
#include <switch.h>
#include <stdbool.h>
#include <stddef.h>

#ifndef APP_VERSION
#define APP_VERSION "dev"
#endif

// Super Mario Odyssey application (base) program id. Every cart's base is 1.0.0.
#define SMO_PROGRAM_ID 0x0100000000010000ULL

// NSO build ids (first 0x10 bytes at file offset 0x40) that identify the versions.
extern const u8 kBuildId100[0x10]; // 1.0.0 main: 3CA12DFA...
extern const u8 kBuildId130[0x10]; // 1.3.0 main: B424BE15...

// Result as the system's shown code, e.g. 2002-1001. Switch 2 varies the high bits.
#define RC_FMT "%04u-%04u"
#define RC_ARGS(rc) (unsigned)(2000 + R_MODULE(rc)), (unsigned)R_DESCRIPTION(rc)

// app.c: logging (to a buffer the UI shows + the SD log file) and setup.
void log_msg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void app_log_init(void);
const char *app_log_text(u32 *generation); // whole log so far, NUL-terminated
void app_log_close(void);
void app_fix_hosversion(void);

// content.c: resolve the inserted cart's SMO base Program NCA.
// NCA section types for the by-path open (FileSystemProxyType): Code(0)=ExeFS, Rom(1)=RomFS.
#define SMO_SECTION_CODE 0
#define SMO_SECTION_ROM  1

typedef struct {
    bool card_inserted;
    bool smo_on_card;            // SMO's application id present on the inserted card
    NcmStorageId storage;        // NcmStorageId_GameCard when on a cart
    NcmContentId base_content;   // the base (idOffset 0) Program NCA = standalone 1.0.0
    char base_path[FS_MAX_PATH]; // its on-storage path (@GcS...)
    s64 base_size;
    char base_cid_hex[33];
    bool update_resolved;        // the installed update's (1.3.0) Program NCA, for main.npdm
    NcmContentId update_content;
    char update_path[FS_MAX_PATH];
    char update_cid_hex[33];
} SmoContent;

// Fills *out. Returns true if the base Program NCA was resolved (card in, SMO present).
// Also best-effort resolves the update NCA (out->update_resolved).
bool content_resolve(SmoContent *out, char *err, size_t err_len);

// fs_access.c: kaiHEN sessions + opening the cart's filesystems.
void fs_hen_open(void);        // best-effort; logs what it got
void fs_hen_close(void);

// Open an NCA's RomFS (Rom section) by path as a raw storage, via the 23.0.0+
// batch-read path (app session, then kaiHEN). Hand it to romfsMountFromStorage.
Result fs_open_rom_storage(const char *nca_path, FsStorage *out);

// The cart's base code filesystem (main, main.npdm, rtld, sdk, subsdk0) through kaiHEN's loader root: no keys.
Result fs_open_base_code_fs(u64 program_id, FsFileSystem *out);

// Open an NCA's ExeFS (Code section) by path as a raw batch-read storage (a PFS0): decrypted by the system, no keys.
Result fs_open_code_storage(const char *nca_path, FsStorage *out);

// Open an NCA's ExeFS (Code section) by path as a FILESYSTEM (id=0, type Code),
// trying fsOpenFileSystem / fsOpenFileSystemWithId / the HEN session, several attrs.
// Its files are /main, /main.npdm, /rtld, /sdk, /subsdk0. Logs attempts.
Result fs_open_code_fs(const char *nca_path, FsFileSystem *out);

// Locate a file inside a PFS0 (ExeFS) storage: its absolute data offset and size.
Result fs_pfs0_find(FsStorage *st, const char *name, s64 *data_off, s64 *size);

// Open the gamecard secure partition (holds the .tik) via kaiHEN's elevated session.
Result fs_hen_gamecard_secure(FsFileSystem *out);

// keys.c: the keys we need from prod.keys on the SD card.
typedef struct {
    bool have;
    u8 header_key[32];     // NCA header AES-XTS
    u8 kak_app[0x20][16];  // key_area_key_application_00..1f (NCA key area AES-ECB)
    u8 titlekek[0x20][16]; // titlekek_00..1f (decrypts a ticket's title key)
} SmoKeys;
bool keys_load(SmoKeys *k, const char *path, char *err, size_t err_len);

// ticket.c: get a title key for a rights id by reading <rights_id>.tik from the
// gamecard secure partition and decrypting it with titlekek. Returns 0 on success.
Result ticket_title_key(const SmoKeys *k, const u8 rights_id[0x10], u8 out_key[0x10]);

// nca.c: decrypt and read an NCA's ExeFS (code) on-console with the user's keys.
typedef struct {
    NcmContentStorage cs; bool cs_open;
    NcmContentId cid;
    u8 ctr_key[16];        // the section AES-CTR key (from the key area)
    u8 nonce[8];           // the ExeFS section_ctr
    s64 pfs_data_abs;      // absolute NCA offset of the PFS0 data
    s64 pfs_size;
    u8 *dir;               // decrypted PFS0 header+tables (first 0x10000)
    u32 count, strsz;
    s64 data_start;        // PFS0 file-data start, relative to pfs_data_abs
} NcaExefs;
// Open the ExeFS of the NCA `cid` on `storage` (GameCard). Rejects title-key NCAs.
Result nca_exefs_open(const SmoKeys *k, NcmStorageId storage, const NcmContentId *cid, NcaExefs *out);
// Read+decrypt one ExeFS file (e.g. "main") into a malloc'd buffer (caller frees).
Result nca_exefs_read(NcaExefs *x, const char *name, void **data, s64 *size);
void nca_exefs_close(NcaExefs *x);

// modbuild.c: install 1.0.0 for kaiHEN (exefs.nsp + romfs.bin + romfs.replace in sdmc:/kaihen/contents/<id>/).
Result mod_build(const SmoKeys *keys, const SmoContent *c);
// exefs.nsp's main is 1.0.0 with an adaptive nninitStartup (nso_patch.c): the full 1.0.0 memory and video capture
// where it fits (kaiHEN's compat-ips build with its memory patch), the memfix memory without video capture elsewhere.
// So it boots on any kaiHEN.
// While romfs.bin is being copied: bytes done, total, and the average speed. False when no copy is running.
bool build_progress(s64 *done, s64 *total, double *mb_per_s);

// nso.c: read an NSO's build id (bytes at 0x40). buf must hold >= 0x50 header bytes.
bool nso_build_id(const void *header, size_t header_len, u8 out_id[0x10]);
void hex16(const u8 id[0x10], char out[33]);
