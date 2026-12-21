/*
 * OSAL 通道（kernel/kern_osal.c）：壳子/HUD/快照的文件、GR1 显示与
 * CRUS 请求经此在 OSAL 上下文执行（DFS/DISP 只能在该上下文调用，
 * 直调会换错上下文）。剥离批C 已删音频播放/录音 broker。
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"

static bool    g_bg_mode            = false;
static bool    g_inject_export_fail = false;

/* P0: Internal open-once append handle shared by both AArch64 and host builds */
static int     g_append_cache_fd        = -1;
static char    g_append_cache_path[128] = {0};

void kern_osal_set_inject_export_fail(bool enable) { g_inject_export_fail = enable; }
bool kern_osal_get_inject_export_fail(void)        { return g_inject_export_fail; }

#ifndef LANTERN_HOST_TEST

typedef uint16_t (*dfs_open_fn)(uint64_t vol, uint64_t *fh_out, const char *path,
                                uint16_t access_mode, uint16_t open_flags, void *opt);
typedef uint16_t (*dfs_read_fn)(uint64_t fh, void *buf, uint32_t len,
                                uint32_t *bytes_out, uint8_t flag, uint8_t *opt);
typedef uint16_t (*dfs_write_fn)(uint64_t fh, const void *buf, uint32_t len,
                                 uint32_t *bytes_out, uint8_t flag, uint8_t *opt);
typedef uint16_t (*dfs_seek_fn)(uint64_t fh, int64_t offset, uint16_t whence,
                                uint16_t flag, void *opt);
typedef uint16_t (*dfs_close_fn)(uint64_t fh, void *opt);

typedef uint32_t (*disp_set_mask_fn)(uint32_t pipe, uint32_t mask, void *arg, void (*cb)(void *));
typedef void     (*void_fn)(void);
typedef int32_t  (*crus_reg_read_fn)(uint32_t reg, uint32_t *val_out);
typedef int32_t  (*tk_slp_tsk_fn)(int32_t tmout);

static volatile uint32_t g_gr1_hidden        = 0;
static uint32_t          g_gr1_saved_mask[4] = { 0, 0, 0, 0 };
static uint8_t           g_gr1_saved_valid[4] = { 0, 0, 0, 0 };
static volatile uint32_t g_gr1_by_vote       = 0;  /* our slot-19 vote is cast */
static int8_t            g_vote_api          = -1; /* -1 unchecked, 0 missing, 1 ok */
static uint32_t          g_vote_recasts      = 0;  /* slot 19 found overwritten */
static uint32_t          g_vote_bypasses     = 0;  /* GR1/GR2 on despite the vote */

typedef enum {
    OSAL_OP_NONE           = 0,
    OSAL_OP_HIDE_GR1       = 1,
    OSAL_OP_RESTORE_GR1    = 2,
    OSAL_OP_FILE_READ      = 3,
    OSAL_OP_FILE_WRITE     = 4,
    OSAL_OP_CRUS_READ      = 5,
    OSAL_OP_FILE_OPEN      = 8,
    OSAL_OP_FILE_WRITE_FD  = 9,
    OSAL_OP_FILE_SEEK      = 10,
    OSAL_OP_FILE_SYNC      = 11,
    OSAL_OP_FILE_CLOSE     = 12,
    OSAL_OP_FILE_HAS_SIZE  = 13,
    OSAL_OP_FILE_CLOSE_ALL = 14,
    OSAL_OP_READ_AT        = 17,
} osal_op_t;

typedef struct {
    volatile uint32_t pending;
    volatile uint32_t op;
    volatile int32_t  rc;
    char              path[128];
    char              actual_path[128];
    void             *buf;
    const void       *cbuf;
    size_t            len;
    volatile size_t   out_len;
    uint32_t          reg;
    uint32_t          reg_val;
    int32_t           fd;
    uint32_t          fmode;
    uint64_t          offset;
    uint32_t          exists_ok;
} osal_req_t;

#define LANTERN_MAX_OPEN_FILES      8U
#define LANTERN_APPEND_PRESERVE_MAX 65536U

typedef struct {
    bool     in_use;
    uint8_t  mode;
    uint64_t dfs_fh;
    uint64_t pos;
    char     actual_path[128];
} osal_file_slot_t;

static osal_file_slot_t g_open_files[LANTERN_MAX_OPEN_FILES];
static uint8_t          g_append_preserve_buf[LANTERN_APPEND_PRESERVE_MAX] __attribute__((aligned(64)));
static uint8_t          g_size_probe_buf[64] __attribute__((aligned(64)));

static osal_req_t g_osal_req;
static volatile uint32_t g_osal_loop_active = 0;
static volatile uint32_t g_async_write_active = 0;
static volatile int32_t  g_async_inline_rc    = 0;
static volatile size_t   g_async_inline_wrote = 0;

static volatile uint32_t g_in_osal_poll   = 0;
static volatile uint64_t g_last_gr1_check_t = 0;

typedef uint32_t (*disp_layer_vote_fn)(uint32_t disp, uint32_t slot, uint32_t vote, void *cb);

/* The vote setter is used only when its first instructions and its table
 * literal match FW 3.7; anything else falls back to direct set_mask. */
static bool disp_vote_api_ok(void)
{
    if (g_vote_api < 0) {
        const volatile uint32_t *fn = (const volatile uint32_t *)S5II_DISP_LAYER_VOTE_VA;
        uint64_t tbl = *(const volatile uint64_t *)S5II_DISP_LAYER_VOTE_TBL_LIT;
        g_vote_api = (fn[0] == S5II_DISP_LAYER_VOTE_SIG0 && fn[3] == S5II_DISP_LAYER_VOTE_SIG3 &&
                      tbl == S5II_DISP_LAYER_VOTES_VA) ? 1 : 0;
        lantern_log_printf("DISP: layer vote API %s (fn=0x%08x tbl=0x%llx)\n",
                           g_vote_api ? "found" : "not found, using set_mask",
                           (unsigned)fn[0], (unsigned long long)tbl);
    }
    return g_vote_api == 1;
}

static inline uint8_t disp_our_vote(uint32_t disp)
{
    const volatile uint8_t *votes = (const volatile uint8_t *)S5II_DISP_LAYER_VOTES_VA;
    return votes[disp * S5II_DISP_LAYER_SLOTS + S5II_DISP_LAYER_VOTE_SLOT];
}

/* True when a pipe that is in use (not the 0x0C "both GR0/GR1-fmt" invalid
 * state) still has GR1 or GR2 requested. */
static inline bool disp_pipe_shows_hud(uint32_t pipe)
{
    volatile uint32_t *req_masks = (volatile uint32_t *)S5II_DISP_REQ_MASKS_VA;
    uint32_t m = req_masks[pipe];
    uint32_t hud = kern_disp_plane_owns(pipe) ? S5II_DISP_MASK_GR1 : S5II_DISP_MASK_HUD_OVERLAY;
    return (m & 0x0CU) != 0x0CU && (m & hud) != 0U;
}

/* Slot 19 vote while GR1/GR2 are hidden; Lightbulb's stable display turns it into
 * "GR2 on, GR0 off" on the display it owns. */
static inline uint8_t gr1_vote_want(uint32_t d)
{
    return kern_disp_plane_slot19(d, S5II_DISP_VOTE_HIDE_GR1_GR2);
}

uint8_t kern_osal_gr1_slot19_base(void)
{
    return __atomic_load_n(&g_gr1_by_vote, __ATOMIC_ACQUIRE) ? S5II_DISP_VOTE_HIDE_GR1_GR2
                                                             : S5II_DISP_VOTE_ALLOW_ALL;
}

static int osal_do_hide_gr1_impl(bool quiet)
{
    volatile uint32_t *req_masks = (volatile uint32_t *)S5II_DISP_REQ_MASKS_VA;
    disp_set_mask_fn set_mask = (disp_set_mask_fn)S5II_DISP_SET_MASK_VA;
    int any_err = 0;

    if (disp_vote_api_ok()) {
        /* Cast (or re-cast) our vote: Panasonic's own layer logic then keeps
         * GR1/GR2 off, so AF and face boxes never reach the screen. */
        disp_layer_vote_fn vote = (disp_layer_vote_fn)S5II_DISP_LAYER_VOTE_VA;
        bool recast = __atomic_load_n(&g_gr1_by_vote, __ATOMIC_ACQUIRE) != 0U;
        for (uint32_t d = 0; d < S5II_DISP_LAYER_DISPLAYS; d++) {
            uint8_t want = gr1_vote_want(d);
            if (disp_our_vote(d) == want) continue;
            uint32_t rc = vote(d, S5II_DISP_LAYER_VOTE_SLOT, want, NULL);
            if (rc != 0U) any_err = -1;
            if (recast && g_vote_recasts++ < 8U)
                lantern_log_printf("DISP: slot %u vote on disp%u was overwritten, recast rc=%u\n",
                                   (unsigned)S5II_DISP_LAYER_VOTE_SLOT, (unsigned)d, (unsigned)rc);
            else if (!quiet)
                lantern_log_printf("DISP: vote hide GR1/GR2 disp%u req=0x%x rc=%u\n",
                                   (unsigned)d, (unsigned)req_masks[d], (unsigned)rc);
        }
        __atomic_store_n(&g_gr1_by_vote, 1U, __ATOMIC_RELEASE);
        /* Safety net: a path that bypassed the vote table. Hide directly
         * without saving a mask; releasing the vote restores Panasonic's state. */
        for (uint32_t pipe = 0; pipe < 4U; pipe++) {
            if (!disp_pipe_shows_hud(pipe)) continue;
            uint32_t rc = set_mask(pipe, req_masks[pipe] & ~S5II_DISP_MASK_HUD_OVERLAY, NULL, NULL);
            if (g_vote_bypasses++ < 8U)
                lantern_log_printf("DISP: pipe%u showed GR1/GR2 despite the vote, set_mask rc=%u\n",
                                   (unsigned)pipe, (unsigned)rc);
        }
        __atomic_store_n(&g_gr1_hidden, 1U, __ATOMIC_RELEASE);
        return any_err;
    }

    /* Fallback (unknown firmware): hide GR1 + GR2 on all 4 DISP pipes directly.
     * Check req_masks ONLY (checking stale eff_masks on inactive pipes floods the
     * async DISP compositor mailbox queue and breaks layer hiding!). This races
     * Panasonic's layer updates: boxes can flash for a frame until re-hidden. */
    for (uint32_t pipe = 0; pipe < 4U; pipe++) {
        uint32_t orig = req_masks[pipe];
        if (!disp_pipe_shows_hud(pipe))
            continue;
        if (!g_gr1_saved_valid[pipe]) {
            g_gr1_saved_mask[pipe]  = orig;
            g_gr1_saved_valid[pipe] = 1U;
        }
        uint32_t new_mask = orig & ~S5II_DISP_MASK_HUD_OVERLAY;
        uint32_t rc = set_mask(pipe, new_mask, NULL, NULL);
        if (rc != 0U) any_err = -1;
        if (!quiet) {
            lantern_log_printf("DISP: hide HUD pipe%u req=0x%x -> 0x%x rc=%u\n",
                               (unsigned)pipe, (unsigned)orig,
                               (unsigned)new_mask, (unsigned)rc);
        }
    }
    __atomic_store_n(&g_gr1_hidden, 1U, __ATOMIC_RELEASE);
    return any_err;
}

static int osal_do_hide_gr1(void)
{
    return osal_do_hide_gr1_impl(false);
}

/* True when the stock overlay could be visible again: our vote was
 * overwritten, or a pipe in use requests GR1/GR2. */
static bool gr1_needs_rehide(void)
{
    if (__atomic_load_n(&g_gr1_by_vote, __ATOMIC_ACQUIRE)) {
        for (uint32_t d = 0; d < S5II_DISP_LAYER_DISPLAYS; d++)
            if (disp_our_vote(d) != gr1_vote_want(d)) return true;
    }
    for (uint32_t pipe = 0; pipe < 4U; pipe++)
        if (disp_pipe_shows_hud(pipe)) return true;
    return false;
}

/* Rate-limited lock-free OSAL-context enforcement (called inside TSK4302):
 * Checks at most every 16 ms so it NEVER floods the DISP mailbox queue, and
 * never touches g_osal_req so it cannot race with async SD writes! With the
 * vote in place this is only a few byte reads. */
void kern_osal_osal_enforce_gr1_fast(void)
{
    if (!__atomic_load_n(&g_gr1_hidden, __ATOMIC_ACQUIRE))
        return;
    uint64_t now = lantern_cntvct();
    if (now < g_last_gr1_check_t + 16ULL * S5II_TICKS_PER_MS)
        return;
    g_last_gr1_check_t = now;
    if (gr1_needs_rehide())
        (void)osal_do_hide_gr1_impl(true);
}

static int osal_do_restore_gr1(void)
{
    int any_err = 0;
    if (__atomic_exchange_n(&g_gr1_hidden, 0U, __ATOMIC_ACQ_REL) == 1U) {
        disp_set_mask_fn set_mask = (disp_set_mask_fn)S5II_DISP_SET_MASK_VA;
        for (uint32_t pipe = 0; pipe < 4U; pipe++) {
            if (!g_gr1_saved_valid[pipe]) continue;
            uint32_t rc = set_mask(pipe, g_gr1_saved_mask[pipe], NULL, NULL);
            if (rc != 0U) any_err = -1;
            lantern_log_printf("DISP: restore HUD pipe%u -> 0x%x rc=%u\n",
                               (unsigned)pipe, (unsigned)g_gr1_saved_mask[pipe], (unsigned)rc);
            g_gr1_saved_valid[pipe] = 0U;
            g_gr1_saved_mask[pipe]  = 0U;
        }
        if (__atomic_exchange_n(&g_gr1_by_vote, 0U, __ATOMIC_ACQ_REL) == 1U) {
            /* Release our vote: Panasonic recomputes and shows whatever its
             * own state wants now (never a stale saved mask). */
            disp_layer_vote_fn vote = (disp_layer_vote_fn)S5II_DISP_LAYER_VOTE_VA;
            for (uint32_t d = 0; d < S5II_DISP_LAYER_DISPLAYS; d++) {
                uint32_t rc = vote(d, S5II_DISP_LAYER_VOTE_SLOT,
                                   kern_disp_plane_slot19(d, S5II_DISP_VOTE_ALLOW_ALL), NULL);
                if (rc != 0U) any_err = -1;
                lantern_log_printf("DISP: vote release disp%u rc=%u\n", (unsigned)d, (unsigned)rc);
            }
            lantern_log_printf("DISP: vote recasts=%u bypasses=%u this session\n",
                               (unsigned)g_vote_recasts, (unsigned)g_vote_bypasses);
        }
    }
    return any_err;
}

/* Reopen each chunk so the camera can finalize or rename a growing
 * movie between polls. Never fall back to another directory or write
 * to the card. Only the OSAL task calls the native file service. */
static int osal_read_at(const char *path, uint64_t off, void *dst, size_t cap, volatile size_t *out)
{
    *out = 0;
    uint64_t vol = *(volatile uint64_t *)S5II_DFS_VOL_TBL, fh = 0;
    if (!vol) return -19;
    uint16_t rc = ((dfs_open_fn)S5II_DFS_OPEN_VA)(vol, &fh, path, 0, 2, NULL);
    if (rc) return -(int)rc;
    if (off) rc = ((dfs_seek_fn)S5II_DFS_SEEK_VA)(fh, (int64_t)off, 0, 0, NULL);
    uint32_t got = 0;
    if (!rc) {
        lantern_dc_cvac_range((uintptr_t)dst, cap);
        rc = ((dfs_read_fn)S5II_DFS_READ_VA)(fh, dst, (uint32_t)cap, &got, 0, NULL);
        lantern_dc_ivac_range((uintptr_t)dst, cap);
    }
    uint16_t close_rc = ((dfs_close_fn)S5II_DFS_CLOSE_VA)(fh, NULL);
    if (close_rc || got > cap) return -5;
    if (rc && !got) return -(int)rc;
    *out = got;
    return 0;
}

static int osal_do_file_read(const char *path, void *dst, size_t max_bytes, volatile size_t *out_bytes)
{
    if (out_bytes) *out_bytes = 0;
    if (!path || !dst || max_bytes == 0) return -1;

    dfs_open_fn  dfs_open  = (dfs_open_fn)S5II_DFS_OPEN_VA;
    dfs_read_fn  dfs_read  = (dfs_read_fn)S5II_DFS_READ_VA;
    dfs_close_fn dfs_close = (dfs_close_fn)S5II_DFS_CLOSE_VA;

    uint64_t vol_a = *(volatile uint64_t *)S5II_DFS_VOL_TBL;
    if (vol_a == 0ULL) {
        lantern_log_printf("DFS: open(R) '%s' skipped (SD unmounted)\n", path);
        return -19;
    }
    uint64_t fh = 0;
    uint16_t rc = dfs_open(vol_a, &fh, path, 0, 2, NULL);
    if (rc != 0) {
        lantern_log_printf("DFS: open(R) '%s' rc=0x%x\n", path, (unsigned)rc);
        return -(int)rc;
    }

    size_t total = 0;
    /* Proven 1 MiB DFS read chunks (matching the Stage-1 loader) */
    const uint32_t chunk = 0x00100000U;
    uint16_t last_read_rc = 0;
    while (total < max_bytes) {
        size_t rem = max_bytes - total;
        uint32_t req = (rem < chunk) ? (uint32_t)rem : chunk;
        uint32_t got = 0;
        rc = dfs_read(fh, (uint8_t *)dst + total, req, &got, 0, NULL);
        if (got > 0) {
            total += got;
            if (out_bytes) {
                *out_bytes = total;
                __asm__ volatile("dmb ishst" ::: "memory");
            }
        }
        if (rc != 0) {
            last_read_rc = rc;
            lantern_log_printf("DFS: read '%s' off=0x%x rc=0x%x (total=%u)\n",
                               path, (unsigned)total, (unsigned)rc, (unsigned)total);
            /* On S5 II DFS, EOF after a complete read can return non-zero rc:
             * break cleanly and invalidate cache if total > 0. */
            break;
        }
        if (got == 0)
            break;
    }
    dfs_close(fh, NULL);
    if (total > 0) {
        lantern_dc_ivac_range((uintptr_t)dst, total);
        if (out_bytes) {
            *out_bytes = total;
            __asm__ volatile("dmb ishst" ::: "memory");
        }
        lantern_log_printf("DFS: read '%s' ok (%u B)\n", path, (unsigned)total);
        return 0;
    }
    return last_read_rc ? -(int)last_read_rc : -1;
}

static int osal_do_file_write(const char *path, const void *src, size_t bytes,
                              char *actual_out, size_t actual_cap)
{
    if (g_inject_export_fail) {
        lantern_log_printf("DFS: write '%s' failed (injected fault)\n", path ? path : "");
        return -5;
    }
    if (!path || !src) return -1;

    dfs_open_fn  dfs_open  = (dfs_open_fn)S5II_DFS_OPEN_VA;
    dfs_write_fn dfs_write = (dfs_write_fn)S5II_DFS_WRITE_VA;
    dfs_close_fn dfs_close = (dfs_close_fn)S5II_DFS_CLOSE_VA;

    uint64_t vol_a = *(volatile uint64_t *)S5II_DFS_VOL_TBL;
    if (vol_a == 0ULL) {
        lantern_log_printf("DFS: open(W) '%s' skipped (SD unmounted)\n", path);
        return -19;
    }
    uint64_t fh = 0;
    const char *used_path = path;
    uint16_t rc = dfs_open(vol_a, &fh, used_path, 1, 3, NULL);
    /* Boot reads configuration from DATA only. A successful root fallback
     * would silently leave a different set of patches active next boot. */
    if (rc != 0 && strcmp(path, LANTERN_CFG_SD_PATH) != 0) {
        const char *slash = strrchr(path, '\\');
        if (slash && slash != path) {
            used_path = slash;
            rc = dfs_open(vol_a, &fh, used_path, 1, 3, NULL);
        }
    }
    if (rc != 0) {
        lantern_log_printf("DFS: open(W) '%s' failed rc=0x%x\n", path, (unsigned)rc);
        return -(int)rc;
    }

    lantern_dc_cvac_range((uintptr_t)src, bytes);
    size_t sent = 0;
    const uint32_t chunk = 0x00010000U;
    while (sent < bytes) {
        size_t rem = bytes - sent;
        uint32_t req = (rem < chunk) ? (uint32_t)rem : chunk;
        uint32_t wrote = 0;
        rc = dfs_write(fh, (const uint8_t *)src + sent, req, &wrote, 0, NULL);
        if (rc != 0 || wrote == 0) {
            lantern_log_printf("DFS: write '%s' failed off=%u rc=0x%x\n", used_path, (unsigned)sent, (unsigned)rc);
            dfs_close(fh, NULL);
            return rc ? -(int)rc : -6;
        }
        sent += wrote;
        g_osal_req.out_len = sent;
        __asm__ volatile("dmb ishst" ::: "memory");
    }
    dfs_close(fh, NULL);
    if (actual_out && actual_cap > 0) {
        strncpy(actual_out, used_path, actual_cap - 1);
        actual_out[actual_cap - 1] = '\0';
    }
    lantern_log_printf("DFS: write '%s' ok (%u B)\n", used_path, (unsigned)sent);
    return 0;
}

static int osal_do_file_open(const char *path, uint32_t mode,
                             char *actual_out, size_t actual_cap)
{
    if (g_inject_export_fail && mode != LANTERN_FMODE_READ) {
        lantern_log_printf("DFS: stream open '%s' failed (injected fault)\n", path ? path : "");
        return -5;
    }
    if (!path || !path[0]) return -1;

    uint32_t slot_idx = LANTERN_MAX_OPEN_FILES;
    for (uint32_t i = 0; i < LANTERN_MAX_OPEN_FILES; i++) {
        if (!g_open_files[i].in_use) {
            slot_idx = i;
            break;
        }
    }
    if (slot_idx >= LANTERN_MAX_OPEN_FILES) return -24; /* EMFILE */

    dfs_open_fn  dfs_open  = (dfs_open_fn)S5II_DFS_OPEN_VA;
    dfs_read_fn  dfs_read  = (dfs_read_fn)S5II_DFS_READ_VA;
    dfs_write_fn dfs_write = (dfs_write_fn)S5II_DFS_WRITE_VA;
    dfs_close_fn dfs_close = (dfs_close_fn)S5II_DFS_CLOSE_VA;

    uint64_t vol_a = *(volatile uint64_t *)S5II_DFS_VOL_TBL;
    if (vol_a == 0ULL) {
        lantern_log_printf("DFS: stream open '%s' skipped (SD unmounted)\n", path);
        return -19;
    }
    const char *used_path = path;
    uint64_t fh = 0;
    uint64_t pos = 0;

    if (mode == LANTERN_FMODE_READ) {
        uint16_t rc = dfs_open(vol_a, &fh, used_path, 0, 2, NULL);
        if (rc != 0) {
            const char *slash = strrchr(path, '\\');
            if (slash && slash != path) {
                used_path = slash;
                rc = dfs_open(vol_a, &fh, used_path, 0, 2, NULL);
            }
        }
        if (rc != 0) return -(int)rc;
    } else if (mode == LANTERN_FMODE_WRITE) {
        uint16_t rc = dfs_open(vol_a, &fh, used_path, 1, 3, NULL);
        if (rc != 0) {
            const char *slash = strrchr(path, '\\');
            if (slash && slash != path) {
                used_path = slash;
                rc = dfs_open(vol_a, &fh, used_path, 1, 3, NULL);
            }
        }
        if (rc != 0) return -(int)rc;
    } else if (mode == LANTERN_FMODE_APPEND) {
        /* Preserve existing bytes using ONLY live-proven DFS ops:
         * Open(0,2) + Read + Close -> Open(1,3) + Write(existing) -> keep fh open at EOF. */
        size_t existing = 0;
        uint64_t rfh = 0;
        uint16_t rrc = dfs_open(vol_a, &rfh, used_path, 0, 2, NULL);
        if (rrc != 0) {
            const char *slash = strrchr(path, '\\');
            if (slash && slash != path) {
                uint16_t rrc2 = dfs_open(vol_a, &rfh, slash, 0, 2, NULL);
                if (rrc2 == 0) {
                    used_path = slash;
                    rrc = 0;
                }
            }
        }
        if (rrc == 0) {
            while (existing < LANTERN_APPEND_PRESERVE_MAX) {
                uint32_t got = 0;
                uint32_t req = (uint32_t)(LANTERN_APPEND_PRESERVE_MAX - existing);
                if (req > 0x00010000U) req = 0x00010000U;
                uint16_t rdrc = dfs_read(rfh, g_append_preserve_buf + existing, req, &got, 0, NULL);
                if (rdrc != 0 || got == 0) break;
                existing += got;
            }
            dfs_close(rfh, NULL);
            if (existing > 0)
                lantern_dc_ivac_range((uintptr_t)g_append_preserve_buf, existing);
        }

        uint16_t wrc = dfs_open(vol_a, &fh, used_path, 1, 3, NULL);
        if (wrc != 0) {
            const char *slash = strrchr(path, '\\');
            if (slash && slash != path) {
                used_path = slash;
                wrc = dfs_open(vol_a, &fh, used_path, 1, 3, NULL);
            }
        }
        if (wrc != 0) return -(int)wrc;

        if (existing > 0) {
            lantern_dc_cvac_range((uintptr_t)g_append_preserve_buf, existing);
            size_t sent = 0;
            while (sent < existing) {
                uint32_t req = (uint32_t)(existing - sent);
                if (req > 0x00010000U) req = 0x00010000U;
                uint32_t wrote = 0;
                uint16_t wr = dfs_write(fh, g_append_preserve_buf + sent, req, &wrote, 0, NULL);
                if (wr != 0 || wrote == 0) {
                    dfs_close(fh, NULL);
                    return wr ? -(int)wr : -6;
                }
                sent += wrote;
            }
            pos = existing;
        }
    } else {
        return -22;
    }

    g_open_files[slot_idx].in_use = true;
    g_open_files[slot_idx].mode   = (uint8_t)mode;
    g_open_files[slot_idx].dfs_fh = fh;
    g_open_files[slot_idx].pos    = pos;
    strncpy(g_open_files[slot_idx].actual_path, used_path,
            sizeof(g_open_files[slot_idx].actual_path) - 1);
    g_open_files[slot_idx].actual_path[sizeof(g_open_files[slot_idx].actual_path) - 1] = '\0';

    if (actual_out && actual_cap > 0) {
        strncpy(actual_out, used_path, actual_cap - 1);
        actual_out[actual_cap - 1] = '\0';
    }
    return (int)(slot_idx + 1U);
}

static int osal_do_file_write_fd(int fd, const void *src, size_t bytes,
                                 uint32_t dfs_chunk_bytes, volatile size_t *out_written)
{
    if (out_written) *out_written = 0;
    if (g_inject_export_fail) return -5;
    if (fd < 1 || (uint32_t)fd > LANTERN_MAX_OPEN_FILES) return -9;
    osal_file_slot_t *slot = &g_open_files[(uint32_t)fd - 1U];
    if (!slot->in_use || slot->mode == LANTERN_FMODE_READ) return -9;
    if (bytes == 0) return 0;
    if (!src) return -1;

    dfs_write_fn dfs_write = (dfs_write_fn)S5II_DFS_WRITE_VA;
    lantern_dc_cvac_range((uintptr_t)src, bytes);
    size_t sent = 0;
    const uint32_t chunk = (dfs_chunk_bytes >= 0x1000U && dfs_chunk_bytes <= 0x01000000U)
                               ? dfs_chunk_bytes
                               : 0x00010000U;
    while (sent < bytes) {
        size_t rem = bytes - sent;
        uint32_t req = (rem < chunk) ? (uint32_t)rem : chunk;
        uint32_t wrote = 0;
        uint16_t rc = dfs_write(slot->dfs_fh, (const uint8_t *)src + sent, req, &wrote, 0, NULL);
        if (rc != 0 || wrote == 0) {
            lantern_log_printf("DFS: write_fd[%d] '%s' failed off=%u chunk=%u rc=0x%x\n",
                               fd, slot->actual_path, (unsigned)sent, (unsigned)chunk, (unsigned)rc);
            return rc ? -(int)rc : -6;
        }
        sent += wrote;
        slot->pos += wrote;
        if (out_written) {
            *out_written = sent;
            __asm__ volatile("dmb ishst" ::: "memory");
        }
    }
    return 0;
}

static int osal_do_file_seek(int fd, uint64_t offset)
{
    if (fd < 1 || (uint32_t)fd > LANTERN_MAX_OPEN_FILES) return -9;
    osal_file_slot_t *slot = &g_open_files[(uint32_t)fd - 1U];
    if (!slot->in_use) return -9;
    dfs_seek_fn dfs_seek = (dfs_seek_fn)S5II_DFS_SEEK_VA;
    uint16_t rc = dfs_seek(slot->dfs_fh, (int64_t)offset, 0 /* SEEK_SET */, 0, NULL);
    if (rc != 0) return -(int)rc;
    slot->pos = offset;
    return 0;
}

static int osal_do_file_sync(int fd)
{
    if (fd < 1 || (uint32_t)fd > LANTERN_MAX_OPEN_FILES) return -9;
    osal_file_slot_t *slot = &g_open_files[(uint32_t)fd - 1U];
    if (!slot->in_use) return -9;
    /* Each DFS_Write RPC completes synchronously on the Linux dfs proxy;
     * issue a full barrier without invoking any unverified flush opcode. */
    __asm__ volatile("dsb sy" ::: "memory");
    return 0;
}

static int osal_do_file_close(int fd)
{
    if (fd < 1 || (uint32_t)fd > LANTERN_MAX_OPEN_FILES) return -9;
    osal_file_slot_t *slot = &g_open_files[(uint32_t)fd - 1U];
    if (!slot->in_use) return -9;
    dfs_close_fn dfs_close = (dfs_close_fn)S5II_DFS_CLOSE_VA;
    uint16_t rc = dfs_close(slot->dfs_fh, NULL);
    slot->in_use = false;
    slot->dfs_fh = 0;
    slot->pos    = 0;
    return rc ? -(int)rc : 0;
}

static int osal_do_file_has_size(const char *path, uint64_t min_bytes, uint32_t *exists_ok_out)
{
    if (exists_ok_out) *exists_ok_out = 0U;
    if (!path || !path[0]) return -1;

    dfs_open_fn  dfs_open  = (dfs_open_fn)S5II_DFS_OPEN_VA;
    dfs_seek_fn  dfs_seek  = (dfs_seek_fn)S5II_DFS_SEEK_VA;
    dfs_read_fn  dfs_read  = (dfs_read_fn)S5II_DFS_READ_VA;
    dfs_close_fn dfs_close = (dfs_close_fn)S5II_DFS_CLOSE_VA;

    uint64_t vol_a = *(volatile uint64_t *)S5II_DFS_VOL_TBL;
    if (vol_a == 0ULL) {
        lantern_log_printf("DFS: has_size '%s' skipped (SD unmounted)\n", path);
        return -19;
    }
    uint64_t fh = 0;
    uint16_t rc = dfs_open(vol_a, &fh, path, 0, 2, NULL);
    if (rc != 0) {
        const char *slash = strrchr(path, '\\');
        if (slash && slash != path)
            rc = dfs_open(vol_a, &fh, slash, 0, 2, NULL);
    }
    if (rc != 0) return 0; /* file does not exist -> exists_ok = 0 */

    if (min_bytes == 0ULL) {
        dfs_close(fh, NULL);
        if (exists_ok_out) *exists_ok_out = 1U;
        return 0;
    }

    rc = dfs_seek(fh, (int64_t)(min_bytes - 1ULL), 0 /* SEEK_SET */, 0, NULL);
    if (rc == 0) {
        uint32_t got = 0;
        rc = dfs_read(fh, g_size_probe_buf, 1U, &got, 0, NULL);
        if (rc == 0 && got == 1U && exists_ok_out)
            *exists_ok_out = 1U;
    }
    dfs_close(fh, NULL);
    return 0;
}

static void osal_do_file_close_all(void)
{
    dfs_close_fn dfs_close = (dfs_close_fn)S5II_DFS_CLOSE_VA;
    for (uint32_t i = 0; i < LANTERN_MAX_OPEN_FILES; i++) {
        if (g_open_files[i].in_use) {
            (void)dfs_close(g_open_files[i].dfs_fh, NULL);
            g_open_files[i].in_use = false;
            g_open_files[i].dfs_fh = 0;
            g_open_files[i].pos    = 0;
        }
    }
}

static int osal_do_crus_read(uint32_t reg, uint32_t *val_out)
{
    if (!val_out) return -1;
    void_fn      lock   = (void_fn)S5II_CRUS_BUS_LOCK_VA;
    crus_reg_read_fn rread  = (crus_reg_read_fn)S5II_CRUS_REG_READ_VA;
    void_fn      unlock = (void_fn)S5II_CRUS_BUS_UNLOCK_VA;
    uint32_t val = 0;
    lock();
    int32_t rc = rread(reg, &val);
    unlock();
    if (rc == 0) *val_out = val;
    return (int)rc;
}

void kern_osal_osal_poll_once(void)
{
    /* Strict re-entrancy guard: never re-enter DFS/DISP if a callback nests */
    uint32_t re_exp = 0U;
    if (!__atomic_compare_exchange_n(&g_in_osal_poll, &re_exp, 1U, false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
        return;

    /* Stable display: start/stop, put a posted frame on screen, check the plane */
    kern_disp_plane_osal_service();

    /* Rate-limited direct AF-box/GR1 enforcement before checking g_osal_req */
    kern_osal_osal_enforce_gr1_fast();

    /* SMP-safe atomic claim (1 -> 2 -> 0) so TSK4302 (BG-OSAL) and op 0x66
     * can NEVER execute the same OSAL request concurrently. */
    uint32_t exp = 1U;
    if (!__atomic_compare_exchange_n(&g_osal_req.pending, &exp, 2U, false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
        __atomic_store_n(&g_in_osal_poll, 0U, __ATOMIC_RELEASE);
        return;
    }

    int rc = 0;
    switch ((osal_op_t)g_osal_req.op) {
        case OSAL_OP_HIDE_GR1:    rc = osal_do_hide_gr1(); break;
        case OSAL_OP_RESTORE_GR1: rc = osal_do_restore_gr1(); break;
        case OSAL_OP_FILE_READ:
            rc = osal_do_file_read(g_osal_req.path, g_osal_req.buf, g_osal_req.len, &g_osal_req.out_len);
            break;
        case OSAL_OP_FILE_WRITE:
            rc = osal_do_file_write(g_osal_req.path, g_osal_req.cbuf, g_osal_req.len,
                                    g_osal_req.actual_path, sizeof(g_osal_req.actual_path));
            break;
        case OSAL_OP_CRUS_READ:
            rc = osal_do_crus_read(g_osal_req.reg, &g_osal_req.reg_val);
            break;
        case OSAL_OP_FILE_OPEN:
            rc = osal_do_file_open(g_osal_req.path, g_osal_req.fmode,
                                   g_osal_req.actual_path, sizeof(g_osal_req.actual_path));
            break;
        case OSAL_OP_FILE_WRITE_FD:
            rc = osal_do_file_write_fd(g_osal_req.fd, g_osal_req.cbuf, g_osal_req.len,
                                       (uint32_t)g_osal_req.offset, &g_osal_req.out_len);
            break;
        case OSAL_OP_FILE_SEEK:
            rc = osal_do_file_seek(g_osal_req.fd, g_osal_req.offset);
            break;
        case OSAL_OP_FILE_SYNC:
            rc = osal_do_file_sync(g_osal_req.fd);
            break;
        case OSAL_OP_FILE_CLOSE:
            rc = osal_do_file_close(g_osal_req.fd);
            break;
        case OSAL_OP_READ_AT:
            rc = osal_read_at(g_osal_req.path, g_osal_req.offset, g_osal_req.buf,
                              g_osal_req.len, &g_osal_req.out_len);
            break;
        case OSAL_OP_FILE_HAS_SIZE:
            rc = osal_do_file_has_size(g_osal_req.path, g_osal_req.offset, &g_osal_req.exists_ok);
            break;
        case OSAL_OP_FILE_CLOSE_ALL:
            osal_do_file_close_all();
            rc = 0;
            break;
        default:
            rc = -1;
            break;
    }
    g_osal_req.rc = rc;
    __atomic_store_n(&g_osal_req.pending, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&g_in_osal_poll, 0U, __ATOMIC_RELEASE);
}

static int submit_osal_req_prog(osal_op_t op, lantern_progress_cb_t prog_cb, void *prog_ctx)
{
    if (!__atomic_load_n(&g_osal_loop_active, __ATOMIC_ACQUIRE)) {
        g_osal_req.op = (uint32_t)op;
        g_osal_req.pending = 1U;
        kern_osal_osal_poll_once();
        if (prog_cb) prog_cb(g_osal_req.out_len, g_osal_req.len, prog_ctx);
        return g_osal_req.rc;
    }
    /* Never clobber an in-flight async/sync OSAL request: wait cleanly first! */
    tk_slp_tsk_fn slp = (tk_slp_tsk_fn)S5II_TK_SLP_TSK_VA;
    uint64_t wait_dl = lantern_cntvct() + 20000UL * S5II_TICKS_PER_MS;
    while (__atomic_load_n(&g_osal_req.pending, __ATOMIC_ACQUIRE) != 0U) {
        if (lantern_cntvct() >= wait_dl) {
            lantern_log_printf("OSAL: busy timeout before op=%u\n", (unsigned)op);
            return -16;
        }
        slp(1);
    }

    g_osal_req.op = (uint32_t)op;
    g_osal_req.rc = -1;
    __atomic_store_n(&g_osal_req.pending, 1U, __ATOMIC_RELEASE);

    uint64_t start_t    = lantern_cntvct();
    uint64_t stall_dl   = start_t + 20000UL * S5II_TICKS_PER_MS;  /* 20 s without progress */
    uint64_t hard_dl    = start_t + 120000UL * S5II_TICKS_PER_MS; /* 120 s max */
    size_t   last_bytes = 0;

    uint64_t last_ac_t  = start_t;
    while (__atomic_load_n(&g_osal_req.pending, __ATOMIC_ACQUIRE)) {
        uint64_t now = lantern_cntvct();
        size_t cur_bytes = g_osal_req.out_len;
        if (cur_bytes != last_bytes) {
            last_bytes = cur_bytes;
            stall_dl   = now + 20000UL * S5II_TICKS_PER_MS;
        }
        if (prog_cb) {
            prog_cb(cur_bytes, g_osal_req.len, prog_ctx);
        }
        /* Keep Port-2 UI rock-solid & flicker-free during long blocking SD writes
         * (e.g. 64 MiB SD Card Speed Test & large loads)! */
        if (now >= last_ac_t + 6ULL * S5II_TICKS_PER_MS) {
            last_ac_t = now;
            if (kern_os_is_visible()) {
                kern_disp_anti_clear_tick();
            }
            kern_disp_plane_tick(kern_disp_get_backbuf());
        }
        if (now >= stall_dl || now >= hard_dl) {
            __atomic_store_n(&g_osal_req.pending, 0U, __ATOMIC_RELEASE);
            lantern_log_printf("OSAL: timeout op=%u bytes=%u\n", (unsigned)op, (unsigned)cur_bytes);
            return -110;
        }
        slp(prog_cb ? 8 : 2);
    }
    if (prog_cb) prog_cb(g_osal_req.out_len, g_osal_req.len, prog_ctx);
    return g_osal_req.rc;
}

static int submit_osal_req(osal_op_t op)
{
    return submit_osal_req_prog(op, NULL, NULL);
}

/* Runs the OSAL-side work now when no OSAL loop does it on its own (as submit_osal_req does). */
void kern_osal_osal_kick(void)
{
    if (!__atomic_load_n(&g_osal_loop_active, __ATOMIC_ACQUIRE))
        kern_osal_osal_poll_once();
}

void kern_osal_set_osal_loop_active(bool active)
{
    __atomic_store_n(&g_osal_loop_active, active ? 1U : 0U, __ATOMIC_RELEASE);
}

void kern_osal_init(bool bg_mode)
{
    g_bg_mode            = bg_mode;
    g_inject_export_fail = false;
    g_gr1_hidden         = 0;
    g_gr1_by_vote        = 0;
    g_vote_recasts       = 0;
    g_vote_bypasses      = 0;
    for (int p = 0; p < 4; p++) {
        g_gr1_saved_mask[p]  = 0;
        g_gr1_saved_valid[p] = 0;
    }
    memset(&g_osal_req, 0, sizeof(g_osal_req));
    memset(g_open_files, 0, sizeof(g_open_files));
    g_append_cache_fd    = -1;
    g_append_cache_path[0] = '\0';
    g_osal_loop_active   = 0;
    g_async_write_active = 0;
    g_async_inline_rc    = 0;
    g_async_inline_wrote = 0;
}

int kern_osal_disp_hide_gr1(void)    { return submit_osal_req(OSAL_OP_HIDE_GR1); }
int kern_osal_disp_restore_gr1(void) { return submit_osal_req(OSAL_OP_RESTORE_GR1); }
void kern_osal_disp_keep_gr1_hidden(void)
{
    if (!__atomic_load_n(&g_gr1_hidden, __ATOMIC_ACQUIRE))
        return;
    /* Never contend with an in-flight async SD write or active OSAL op:
     * TSK4302's 60 Hz kern_osal_osal_enforce_gr1_fast() handles it directly on Core 2! */
    if (__atomic_load_n(&g_async_write_active, __ATOMIC_ACQUIRE) == 1U ||
        __atomic_load_n(&g_osal_req.pending, __ATOMIC_ACQUIRE) != 0U)
        return;
    if (gr1_needs_rehide())
        (void)submit_osal_req(OSAL_OP_HIDE_GR1);
}
bool kern_osal_is_gr1_hidden(void)   { return __atomic_load_n(&g_gr1_hidden, __ATOMIC_ACQUIRE) != 0; }

int kern_osal_read_at(const char *path, uint64_t off, void *dst, size_t cap, size_t *got)
{
    if (!path || !got || !dst || ((uintptr_t)dst & 63) || !cap ||
        cap > 1048576 || off > INT64_MAX || strlen(path) >= sizeof(g_osal_req.path)) return -22;
    strcpy(g_osal_req.path, path);
    g_osal_req.offset = off;
    g_osal_req.buf = dst;
    g_osal_req.len = cap;
    g_osal_req.out_len = 0;
    int rc = submit_osal_req(OSAL_OP_READ_AT);
    *got = g_osal_req.out_len;
    return rc;
}

int kern_osal_file_read_prog(const char *path, void *dst, size_t max_bytes, size_t *out_bytes,
                               lantern_progress_cb_t cb, void *ctx)
{
    if (!path || !dst) return -1;
    strncpy(g_osal_req.path, path, sizeof(g_osal_req.path) - 1);
    g_osal_req.path[sizeof(g_osal_req.path) - 1] = '\0';
    g_osal_req.buf     = dst;
    g_osal_req.len     = max_bytes;
    g_osal_req.out_len = 0;
    int rc = submit_osal_req_prog(OSAL_OP_FILE_READ, cb, ctx);
    if (out_bytes) *out_bytes = g_osal_req.out_len;
    return rc;
}

int kern_osal_file_read(const char *path, void *dst, size_t max_bytes, size_t *out_bytes)
{
    return kern_osal_file_read_prog(path, dst, max_bytes, out_bytes, NULL, NULL);
}

int kern_osal_file_write(const char *path, const void *src, size_t bytes,
                           char *actual_path_out, size_t actual_path_cap)
{
    if (!path || !src) return -1;
    strncpy(g_osal_req.path, path, sizeof(g_osal_req.path) - 1);
    g_osal_req.path[sizeof(g_osal_req.path) - 1] = '\0';
    g_osal_req.actual_path[0] = '\0';
    g_osal_req.cbuf = src;
    g_osal_req.len  = bytes;
    g_osal_req.out_len = 0;
    int rc = submit_osal_req(OSAL_OP_FILE_WRITE);
    if (rc == 0 && actual_path_out && actual_path_cap > 0) {
        strncpy(actual_path_out, g_osal_req.actual_path, actual_path_cap - 1);
        actual_path_out[actual_path_cap - 1] = '\0';
    }
    return rc;
}

int kern_osal_file_open(const char *path, uint32_t mode,
                          char *actual_path_out, size_t actual_path_cap)
{
    if (!path || !path[0]) return -1;
    strncpy(g_osal_req.path, path, sizeof(g_osal_req.path) - 1);
    g_osal_req.path[sizeof(g_osal_req.path) - 1] = '\0';
    g_osal_req.actual_path[0] = '\0';
    g_osal_req.fmode = mode;
    int rc = submit_osal_req(OSAL_OP_FILE_OPEN);
    if (rc > 0 && actual_path_out && actual_path_cap > 0) {
        strncpy(actual_path_out, g_osal_req.actual_path, actual_path_cap - 1);
        actual_path_out[actual_path_cap - 1] = '\0';
    }
    return rc;
}

int kern_osal_file_write_fd_chunk(int fd, const void *src, size_t bytes,
                                    uint32_t dfs_chunk_bytes, size_t *out_written)
{
    if (out_written) *out_written = 0;
    if (fd < 1) return -9;
    g_osal_req.fd      = fd;
    g_osal_req.cbuf    = src;
    g_osal_req.len     = bytes;
    g_osal_req.offset  = (uint64_t)dfs_chunk_bytes;
    g_osal_req.out_len = 0;
    int rc = submit_osal_req(OSAL_OP_FILE_WRITE_FD);
    if (out_written) *out_written = g_osal_req.out_len;
    return rc;
}

int kern_osal_file_write_fd_async_start(int fd, const void *src, size_t bytes,
                                          uint32_t dfs_chunk_bytes)
{
    if (fd < 1 || !src || bytes == 0) return -9;
    if (g_async_write_active) return -16; /* EBUSY */
    if (__atomic_load_n(&g_osal_req.pending, __ATOMIC_ACQUIRE) != 0U) return -16;

    g_osal_req.fd      = fd;
    g_osal_req.cbuf    = src;
    g_osal_req.len     = bytes;
    g_osal_req.offset  = (uint64_t)dfs_chunk_bytes;
    g_osal_req.out_len = 0;
    g_osal_req.op      = (uint32_t)OSAL_OP_FILE_WRITE_FD;
    g_osal_req.rc      = -1;

    if (!__atomic_load_n(&g_osal_loop_active, __ATOMIC_ACQUIRE)) {
        /* Fallback when OSAL loop isn't running on a separate task */
        g_osal_req.pending = 1U;
        kern_osal_osal_poll_once();
        g_async_inline_rc    = g_osal_req.rc;
        g_async_inline_wrote = g_osal_req.out_len;
        g_async_write_active = 2U; /* completed inline */
        return 0;
    }

    g_async_write_active = 1U;
    __atomic_store_n(&g_osal_req.pending, 1U, __ATOMIC_RELEASE);
    return 0;
}

bool kern_osal_file_write_fd_async_busy(void)
{
    if (g_async_write_active != 1U) return false;
    return __atomic_load_n(&g_osal_req.pending, __ATOMIC_ACQUIRE) != 0U;
}

int kern_osal_file_write_fd_async_wait(size_t *out_written)
{
    if (out_written) *out_written = 0;
    if (g_async_write_active == 0U) return 0;
    if (g_async_write_active == 2U) {
        g_async_write_active = 0U;
        if (out_written) *out_written = g_async_inline_wrote;
        return g_async_inline_rc;
    }

    tk_slp_tsk_fn slp = (tk_slp_tsk_fn)S5II_TK_SLP_TSK_VA;
    uint64_t start_t    = lantern_cntvct();
    uint64_t stall_dl   = start_t + 20000UL * S5II_TICKS_PER_MS;
    uint64_t last_hud_t = start_t;
    size_t   last_bytes = 0;
    while (__atomic_load_n(&g_osal_req.pending, __ATOMIC_ACQUIRE) != 0U) {
        uint64_t now = lantern_cntvct();
        if (now >= last_hud_t + 6ULL * S5II_TICKS_PER_MS) {
            last_hud_t = now;
            if (kern_os_is_visible()) {
                kern_disp_anti_clear_rec_idle();
            }
        }
        size_t cur = g_osal_req.out_len;
        if (cur != last_bytes) {
            last_bytes = cur;
            stall_dl   = now + 20000UL * S5II_TICKS_PER_MS;
        }
        if (now >= stall_dl) {
            __atomic_store_n(&g_osal_req.pending, 0U, __ATOMIC_RELEASE);
            g_async_write_active = 0U;
            return -110;
        }
        slp(1);
    }
    g_async_write_active = 0U;
    if (out_written) *out_written = g_osal_req.out_len;
    return g_osal_req.rc;
}

int kern_osal_file_write_fd(int fd, const void *src, size_t bytes, size_t *out_written)
{
    return kern_osal_file_write_fd_chunk(fd, src, bytes, 0U, out_written);
}

int kern_osal_file_seek(int fd, uint64_t offset)
{
    if (fd < 1) return -9;
    g_osal_req.fd     = fd;
    g_osal_req.offset = offset;
    return submit_osal_req(OSAL_OP_FILE_SEEK);
}

int kern_osal_file_sync(int fd)
{
    if (fd < 1) return -9;
    g_osal_req.fd = fd;
    return submit_osal_req(OSAL_OP_FILE_SYNC);
}

int kern_osal_file_close(int fd)
{
    if (fd < 1) return -9;
    if (fd == g_append_cache_fd) {
        g_append_cache_fd = -1;
        g_append_cache_path[0] = '\0';
    }
    g_osal_req.fd = fd;
    return submit_osal_req(OSAL_OP_FILE_CLOSE);
}

int kern_osal_file_has_size(const char *path, uint64_t min_bytes, bool *exists_ok)
{
    if (exists_ok) *exists_ok = false;
    if (!path || !path[0]) return -1;
    strncpy(g_osal_req.path, path, sizeof(g_osal_req.path) - 1);
    g_osal_req.path[sizeof(g_osal_req.path) - 1] = '\0';
    g_osal_req.offset    = min_bytes;
    g_osal_req.exists_ok = 0U;
    int rc = submit_osal_req(OSAL_OP_FILE_HAS_SIZE);
    if (exists_ok) *exists_ok = (g_osal_req.exists_ok != 0U);
    return rc;
}

void kern_osal_file_close_all(void)
{
    g_append_cache_fd = -1;
    g_append_cache_path[0] = '\0';
    (void)submit_osal_req(OSAL_OP_FILE_CLOSE_ALL);
}

int kern_osal_crus_read(uint32_t reg, uint32_t *val_out)
{
    g_osal_req.reg     = reg;
    g_osal_req.reg_val = 0;
    int rc = submit_osal_req(OSAL_OP_CRUS_READ);
    if (rc == 0 && val_out) *val_out = g_osal_req.reg_val;
    return rc;
}

#else /* LANTERN_HOST_TEST */

static bool     g_host_gr1_hidden    = false;
static int      g_host_async_rc      = 0;
static size_t   g_host_async_wrote   = 0;
static bool     g_host_async_have    = false;

void kern_osal_init(bool bg_mode)
{
    g_bg_mode            = bg_mode;
    g_inject_export_fail = false;
    g_host_gr1_hidden    = false;
    g_host_async_rc      = 0;
    g_host_async_wrote   = 0;
    g_host_async_have    = false;
    g_append_cache_fd    = -1;
    g_append_cache_path[0] = '\0';
    host_hal_file_close_all();
}

void kern_osal_osal_poll_once(void) {}
void kern_osal_osal_enforce_gr1_fast(void) {}
int  kern_osal_disp_hide_gr1(void)    { g_host_gr1_hidden = true;  return 0; }
int  kern_osal_disp_restore_gr1(void) { g_host_gr1_hidden = false; return 0; }
void kern_osal_disp_keep_gr1_hidden(void) {}
bool kern_osal_is_gr1_hidden(void)    { return g_host_gr1_hidden; }
uint8_t kern_osal_gr1_slot19_base(void) { return g_host_gr1_hidden ? S5II_DISP_VOTE_HIDE_GR1_GR2 : S5II_DISP_VOTE_ALLOW_ALL; }
void kern_osal_osal_kick(void)        { kern_disp_plane_osal_service(); }

int kern_osal_read_at(const char *path, uint64_t off, void *dst, size_t cap, size_t *got)
{
    return host_hal_read_at(path, off, dst, cap, got);
}

int kern_osal_file_read_prog(const char *path, void *dst, size_t max_bytes, size_t *out_bytes,
                               lantern_progress_cb_t cb, void *ctx)
{
    int rc = host_hal_file_read(path, dst, max_bytes, out_bytes);
    if (cb && out_bytes) cb(*out_bytes, max_bytes, ctx);
    return rc;
}

int kern_osal_file_read(const char *path, void *dst, size_t max_bytes, size_t *out_bytes)
{
    return host_hal_file_read(path, dst, max_bytes, out_bytes);
}

int kern_osal_file_write(const char *path, const void *src, size_t bytes,
                           char *actual_path_out, size_t actual_path_cap)
{
    if (g_inject_export_fail) return -5;
    return host_hal_file_write(path, src, bytes, actual_path_out, actual_path_cap);
}

int kern_osal_file_open(const char *path, uint32_t mode,
                          char *actual_path_out, size_t actual_path_cap)
{
    if (g_inject_export_fail && mode != LANTERN_FMODE_READ) return -5;
    return host_hal_file_open(path, mode, actual_path_out, actual_path_cap);
}

int kern_osal_file_write_fd_chunk(int fd, const void *src, size_t bytes,
                                    uint32_t dfs_chunk_bytes, size_t *out_written)
{
    (void)dfs_chunk_bytes;
    if (g_inject_export_fail) return -5;
    return host_hal_file_write_fd(fd, src, bytes, out_written);
}

int kern_osal_file_write_fd_async_start(int fd, const void *src, size_t bytes,
                                          uint32_t dfs_chunk_bytes)
{
    (void)dfs_chunk_bytes;
    if (g_host_async_have) return -16;
    g_host_async_wrote = 0;
    if (g_inject_export_fail) {
        g_host_async_rc = -5;
    } else {
        g_host_async_rc = host_hal_file_write_fd(fd, src, bytes, &g_host_async_wrote);
    }
    g_host_async_have = true;
    return 0;
}

bool kern_osal_file_write_fd_async_busy(void)
{
    return false;
}

int kern_osal_file_write_fd_async_wait(size_t *out_written)
{
    if (out_written) *out_written = g_host_async_have ? g_host_async_wrote : 0;
    if (!g_host_async_have) return 0;
    g_host_async_have = false;
    return g_host_async_rc;
}

int kern_osal_file_write_fd(int fd, const void *src, size_t bytes, size_t *out_written)
{
    return kern_osal_file_write_fd_chunk(fd, src, bytes, 0U, out_written);
}

int kern_osal_file_seek(int fd, uint64_t offset)
{
    return host_hal_file_seek(fd, offset);
}

int kern_osal_file_sync(int fd)
{
    return host_hal_file_sync(fd);
}

int kern_osal_file_close(int fd)
{
    if (fd == g_append_cache_fd) {
        g_append_cache_fd = -1;
        g_append_cache_path[0] = '\0';
    }
    return host_hal_file_close(fd);
}

int kern_osal_file_has_size(const char *path, uint64_t min_bytes, bool *exists_ok)
{
    return host_hal_file_has_size(path, min_bytes, exists_ok);
}

void kern_osal_file_close_all(void)
{
    g_append_cache_fd = -1;
    g_append_cache_path[0] = '\0';
    host_hal_file_close_all();
}

int kern_osal_crus_read(uint32_t reg, uint32_t *val_out)
{
    return host_hal_crus_read(reg, val_out);
}

#endif

/* P0: Open-once streaming append helper (shared across AArch64 and host builds) */
int kern_osal_file_append(const char *path, const void *src, size_t bytes)
{
    if (!path || !path[0]) return -1;
    if (g_inject_export_fail) return -5;
    if (g_append_cache_fd < 1 || strcmp(g_append_cache_path, path) != 0) {
        if (g_append_cache_fd >= 1) {
            (void)kern_osal_file_sync(g_append_cache_fd);
            (void)kern_osal_file_close(g_append_cache_fd);
        }
        int fd = kern_osal_file_open(path, LANTERN_FMODE_APPEND, NULL, 0);
        if (fd < 1) return fd ? fd : -5;
        g_append_cache_fd = fd;
        strncpy(g_append_cache_path, path, sizeof(g_append_cache_path) - 1);
        g_append_cache_path[sizeof(g_append_cache_path) - 1] = '\0';
    }
    size_t wrote = 0;
    int rc = kern_osal_file_write_fd(g_append_cache_fd, src, bytes, &wrote);
    if (rc != 0 || wrote != bytes) return rc ? rc : -6;
    return kern_osal_file_sync(g_append_cache_fd);
}
