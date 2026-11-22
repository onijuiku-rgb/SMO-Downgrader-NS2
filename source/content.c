// SPDX-License-Identifier: MIT
// Resolve the inserted cartridge's SMO base Program NCA via NS + NCM.
// Pattern from moader/native/game_availability.hpp (gamecard base-NCA resolution).
#include "common.h"
#include <stdio.h>
#include <string.h>

static bool card_has_smo(bool *inserted, char *err, size_t err_len) {
    *inserted = false;
    Result rc = nsIsGameCardInserted(inserted);
    if (R_FAILED(rc)) { snprintf(err, err_len, "game-card query failed " RC_FMT, RC_ARGS(rc)); return false; }
    if (!*inserted) { snprintf(err, err_len, "no game card inserted"); return false; }

    u64 ids[64];
    s32 total = 0;
    rc = nsListApplicationIdOnGameCard(ids, 64, &total);
    if (R_FAILED(rc)) { snprintf(err, err_len, "card application query failed " RC_FMT, RC_ARGS(rc)); return false; }
    if (total <= 0 || total > 64) { snprintf(err, err_len, "card returned an invalid app count (%d)", (int)total); return false; }
    for (s32 i = 0; i < total; i++)
        if (ids[i] == SMO_PROGRAM_ID) return true;
    snprintf(err, err_len, "the inserted cart is not Super Mario Odyssey");
    return false;
}

bool content_resolve(SmoContent *out, char *err, size_t err_len) {
    memset(out, 0, sizeof *out);
    out->storage = NcmStorageId_GameCard;

    bool inserted = false;
    if (!card_has_smo(&inserted, err, err_len)) {
        out->card_inserted = inserted;
        return false;
    }
    out->card_inserted = true;
    out->smo_on_card = true;

    NcmContentMetaDatabase db;
    Result rc = ncmOpenContentMetaDatabase(&db, NcmStorageId_GameCard);
    if (R_FAILED(rc)) { snprintf(err, err_len, "open card meta db failed " RC_FMT, RC_ARGS(rc)); return false; }

    NcmContentMetaKey key;
    rc = ncmContentMetaDatabaseGetLatestContentMetaKey(&db, &key, SMO_PROGRAM_ID);
    if (R_FAILED(rc)) {
        ncmContentMetaDatabaseClose(&db);
        snprintf(err, err_len, "no SMO meta on card " RC_FMT, RC_ARGS(rc));
        return false;
    }
    if (key.type != NcmContentMetaType_Application) {
        ncmContentMetaDatabaseClose(&db);
        snprintf(err, err_len, "card meta is not an Application (type %u)", key.type);
        return false;
    }

    // idOffset 0 = the BASE Program NCA (standalone 1.0.0), not the update's patch.
    rc = ncmContentMetaDatabaseGetContentIdByTypeAndIdOffset(&db, &out->base_content, &key, NcmContentType_Program, 0);
    ncmContentMetaDatabaseClose(&db);
    if (R_FAILED(rc)) { snprintf(err, err_len, "no base Program NCA " RC_FMT, RC_ARGS(rc)); return false; }

    NcmContentStorage cs;
    rc = ncmOpenContentStorage(&cs, NcmStorageId_GameCard);
    if (R_FAILED(rc)) { snprintf(err, err_len, "open card storage failed " RC_FMT, RC_ARGS(rc)); return false; }
    bool present = false;
    rc = ncmContentStorageHas(&cs, &present, &out->base_content);
    if (R_SUCCEEDED(rc) && !present) {
        ncmContentStorageClose(&cs);
        snprintf(err, err_len, "base Program NCA not present on card");
        return false;
    }
    rc = ncmContentStorageGetPath(&cs, out->base_path, sizeof out->base_path, &out->base_content);
    if (R_FAILED(rc)) { ncmContentStorageClose(&cs); snprintf(err, err_len, "base NCA path failed " RC_FMT, RC_ARGS(rc)); return false; }
    ncmContentStorageGetSizeFromContentId(&cs, &out->base_size, &out->base_content);
    ncmContentStorageClose(&cs);

    for (int j = 0; j < 16; j++) sprintf(&out->base_cid_hex[j * 2], "%02x", out->base_content.c[j]);

    // Best-effort: the installed update (Patch meta, base|0x800) Program NCA, which
    // carries the 1.3.0 main.npdm. On a cart this is on the GameCard too.
    const u64 patch_id = SMO_PROGRAM_ID | 0x800ULL;
    NcmContentMetaDatabase pdb;
    if (R_SUCCEEDED(ncmOpenContentMetaDatabase(&pdb, NcmStorageId_GameCard))) {
        NcmContentMetaKey pkey;
        if (R_SUCCEEDED(ncmContentMetaDatabaseGetLatestContentMetaKey(&pdb, &pkey, patch_id))
            && pkey.type == NcmContentMetaType_Patch
            && R_SUCCEEDED(ncmContentMetaDatabaseGetContentIdByType(&pdb, &out->update_content, &pkey, NcmContentType_Program))) {
            NcmContentStorage pcs;
            if (R_SUCCEEDED(ncmOpenContentStorage(&pcs, NcmStorageId_GameCard))) {
                if (R_SUCCEEDED(ncmContentStorageGetPath(&pcs, out->update_path, sizeof out->update_path, &out->update_content))) {
                    out->update_resolved = true;
                    for (int j = 0; j < 16; j++) sprintf(&out->update_cid_hex[j * 2], "%02x", out->update_content.c[j]);
                }
                ncmContentStorageClose(&pcs);
            }
        }
        ncmContentMetaDatabaseClose(&pdb);
    }
    return true;
}
