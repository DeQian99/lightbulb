/*
 * Lumix Lightbulb OS v0.2 — Automated Host x86_64 Integrated Release Test
 * (host_test/lantern_host_test.c)
 *
 * Tests:
 *   - 1-module data-driven Home Shell (Settings + Exit)
 *   - High-contrast theme + Settings live mutation (GR1 toggle, theme)
 *   - Register snapshots + PARTIAL missing-sample + PWCH00.TXT export
 *   - Failure isolation (induced export failure)
 *   - Ordered shutdown
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <unistd.h>
#include <errno.h>

#include "lantern_internal.h"
#include "lantern_hud_aa.h"
#include "lantern_mod.h"

extern void lantern_kernel_boot_common(uint64_t loaded_bytes, uint64_t param0);
extern void lantern_kernel_teardown_common(bool is_bg_task);
extern uint32_t kern_input_host_keep_bank(uint32_t bank, uint32_t b0, uint32_t b1, uint32_t b2);

typedef struct { uint64_t addr; uint32_t val; } mmio_entry_t;
typedef struct { uint32_t reg;  uint32_t val; int rc; } crus_entry_t;

static mmio_entry_t g_mmio[512];
static size_t       g_mmio_n = 0;
static crus_entry_t g_crus[32];
static size_t       g_crus_n = 0;
static uint64_t     g_sim_ticks = 24000000ULL;
static char         g_sd_root[256];
static uint32_t     g_file_read_calls = 0;

#define HOST_MAX_OPEN_FILES 8
static FILE        *g_host_fds[HOST_MAX_OPEN_FILES];
static uint32_t     g_host_file_opens  = 0;
static uint32_t     g_host_file_closes = 0;
static uint32_t     g_host_file_syncs  = 0;

void host_hal_init(const char *sd_root_dir)
{
    g_mmio_n = 0;
    g_crus_n = 0;
    g_sim_ticks = 24000000ULL;
    g_file_read_calls = 0;
    host_hal_file_close_all();
    host_hal_file_reset_stats();
    strncpy(g_sd_root, sd_root_dir, sizeof(g_sd_root) - 1);
    g_sd_root[sizeof(g_sd_root) - 1] = '\0';

    host_hal_set_mmio(S5II_IMPRO_SENTOP_BASE + 0x00UL, 0x00000000U);
    host_hal_set_mmio(S5II_IMPRO_SENTOP_BASE + 0x10UL, 0x00010203U);
    host_hal_set_mmio(S5II_IMPRO_P2M0_BASE   + 0x00UL, 0x00000001U);
    host_hal_set_mmio(S5II_IMPRO_P2M0_BASE   + 0x58UL, 0x00000870U);
    host_hal_set_mmio(S5II_IMPRO_P2M0_BASE   + 0x5CUL, 0x00000F00U);
    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE  + 0x00UL, 0x00000001U);
    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE  + 0x08UL, 0x00000012U);
    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE  + 0x40UL, 0xC2800000U);
    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE  + 0x44UL, 0x00000004U);
    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE  + 0x80UL, 0x00001E00U);
    host_hal_set_mmio(S5II_DISP_PIPE1_BLEND,           0x00003210U);
    host_hal_set_mmio(S5II_DISP_PIPE1_GR0_ADDR,        0x23CCE000U);
    host_hal_set_mmio(S5II_DISP_REQ_MASKS_VA,          0x00000017U);
    host_hal_set_mmio(S5II_DISP_EFF_MASKS_VA,          0x00000015U);
    host_hal_set_mmio(S5II_GPIO_MAIN_PDR,              0x0000003FU);
    host_hal_set_mmio(S5II_GPIO_PMC_PDR,               0x0000004DU);

    host_hal_set_crus(0x0000U, 0x6360U, 0);
    host_hal_set_crus(0x0400U, 0x0000U, 0);
    host_hal_set_crus(0x0429U, 0x0180U, 0);
    host_hal_set_crus(0x0507U, 0x1820U, 0);
    host_hal_set_crus(0x1700U, 0x0001U, 0);
}

void host_hal_set_mmio(uint64_t addr, uint32_t val)
{
    for (size_t i = 0; i < g_mmio_n; i++) {
        if (g_mmio[i].addr == addr) { g_mmio[i].val = val; return; }
    }
    if (g_mmio_n < sizeof(g_mmio)/sizeof(g_mmio[0])) { g_mmio[g_mmio_n].addr = addr; g_mmio[g_mmio_n].val = val; g_mmio_n++; }
}

void host_hal_set_crus(uint32_t reg, uint32_t val, int rc)
{
    for (size_t i = 0; i < g_crus_n; i++) {
        if (g_crus[i].reg == reg) { g_crus[i].val = val; g_crus[i].rc = rc; return; }
    }
    if (g_crus_n < 32) { g_crus[g_crus_n].reg = reg; g_crus[g_crus_n].val = val; g_crus[g_crus_n].rc = rc; g_crus_n++; }
}

uint64_t lantern_cntvct(void) { return g_sim_ticks; }
void host_hal_advance_ms(uint32_t ms) { g_sim_ticks += (uint64_t)ms * S5II_TICKS_PER_MS; }

/* A whole text file from the fake SD card, NUL-terminated (NULL if missing) */
static char *host_read_text(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *buf = malloc(65536);
    size_t n = buf ? fread(buf, 1, 65535, f) : 0;
    fclose(f);
    if (buf) buf[n] = '\0';
    return buf;
}

uint32_t lantern_mmio_read32(uintptr_t addr)
{
    for (size_t i = 0; i < g_mmio_n; i++) {
        if (g_mmio[i].addr == (uint64_t)addr) return g_mmio[i].val;
    }
    return 0;
}

void lantern_mmio_write32(uintptr_t addr, uint32_t val)
{
    host_hal_set_mmio((uint64_t)addr, val);
    /* Simulate hardware PWF completion when SRO0_PWCH0 TRG is armed to 1 */
    if ((uint64_t)addr == (S5II_IMPRO_SRO0_PWCH0_BASE + 0x00UL) && val == 1U) {
        host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x20UL, 1U);
    }
}

int host_hal_crus_read(uint32_t reg, uint32_t *val_out)
{
    for (size_t i = 0; i < g_crus_n; i++) {
        if (g_crus[i].reg == reg) {
            if (g_crus[i].rc == 0 && val_out) *val_out = g_crus[i].val;
            return g_crus[i].rc;
        }
    }
    return -1;
}

static void dfs_to_host_path(const char *dfs_path, char *out, size_t cap)
{
    size_t p = (size_t)snprintf(out, cap, "%s", g_sd_root);
    for (const char *s = dfs_path; *s && p + 2 < cap; s++)
        out[p++] = (*s == '\\') ? '/' : *s;
    out[p] = '\0';
}

int host_hal_read_at(const char *path, uint64_t off, void *dst, size_t cap, size_t *got)
{
    char hp[512];
    dfs_to_host_path(path, hp, sizeof(hp));
    FILE *fp = fopen(hp, "rb");
    *got = 0;
    if (!fp) return -2;
    int rc = fseek(fp, (long)off, SEEK_SET);
    if (!rc) *got = fread(dst, 1, cap, fp);
    if (ferror(fp)) rc = -5;
    fclose(fp);
    return rc;
}

int host_hal_file_read(const char *path, void *dst, size_t max_bytes, size_t *out_bytes)
{
    if (out_bytes) *out_bytes = 0;
    char hp[512];
    dfs_to_host_path(path, hp, sizeof(hp));
    FILE *fp = fopen(hp, "rb");
    if (!fp) return -2;
    size_t got = fread(dst, 1, max_bytes, fp);
    fclose(fp);
    if (out_bytes) *out_bytes = got;
    g_file_read_calls++;
    return 0;
}

int host_hal_file_write(const char *path, const void *src, size_t bytes,
                        char *actual_path_out, size_t actual_path_cap)
{
    char hp[512];
    dfs_to_host_path(path, hp, sizeof(hp));
    const char *used = path;
    FILE *fp = fopen(hp, "wb");
    /* Like kern_osal.c: the settings file never falls back to the root. */
    if (!fp && strcmp(path, LANTERN_CFG_SD_PATH) != 0) {
        const char *slash = strrchr(path, '\\');
        if (slash && slash != path) {
            used = slash;
            dfs_to_host_path(used, hp, sizeof(hp));
            fp = fopen(hp, "wb");
        }
    }
    if (!fp) return -3;
    size_t w = fwrite(src, 1, bytes, fp);
    fclose(fp);
    if (w != bytes) return -4;
    if (actual_path_out && actual_path_cap > 0) {
        strncpy(actual_path_out, used, actual_path_cap - 1);
        actual_path_out[actual_path_cap - 1] = '\0';
    }
    return 0;
}

void host_hal_file_reset_stats(void)
{
    g_host_file_opens  = 0;
    g_host_file_closes = 0;
    g_host_file_syncs  = 0;
}
uint32_t host_hal_file_open_count(void)  { return g_host_file_opens; }
uint32_t host_hal_file_close_count(void) { return g_host_file_closes; }
uint32_t host_hal_file_sync_count(void)  { return g_host_file_syncs; }

int host_hal_file_open(const char *path, uint32_t mode,
                       char *actual_path_out, size_t actual_path_cap)
{
    if (!path || !path[0]) return -1;
    int slot = -1;
    for (int i = 0; i < HOST_MAX_OPEN_FILES; i++) {
        if (!g_host_fds[i]) { slot = i; break; }
    }
    if (slot < 0) return -24;

    const char *fmode = (mode == LANTERN_FMODE_READ)   ? "rb" :
                        (mode == LANTERN_FMODE_APPEND) ? "ab" : "wb";
    char hp[512];
    const char *used = path;
    dfs_to_host_path(used, hp, sizeof(hp));
    FILE *fp = fopen(hp, fmode);
    if (!fp) {
        const char *slash = strrchr(path, '\\');
        if (slash && slash != path) {
            used = slash;
            dfs_to_host_path(used, hp, sizeof(hp));
            fp = fopen(hp, fmode);
        }
    }
    if (!fp) return -3;
    g_host_fds[slot] = fp;
    g_host_file_opens++;
    if (actual_path_out && actual_path_cap > 0) {
        strncpy(actual_path_out, used, actual_path_cap - 1);
        actual_path_out[actual_path_cap - 1] = '\0';
    }
    return slot + 1;
}

int host_hal_file_write_fd(int fd, const void *src, size_t bytes, size_t *out_written)
{
    if (out_written) *out_written = 0;
    if (fd < 1 || fd > HOST_MAX_OPEN_FILES || !g_host_fds[fd - 1]) return -9;
    if (bytes == 0) return 0;
    if (!src) return -1;
    size_t w = fwrite(src, 1, bytes, g_host_fds[fd - 1]);
    if (out_written) *out_written = w;
    return (w == bytes) ? 0 : -4;
}

int host_hal_file_seek(int fd, uint64_t offset)
{
    if (fd < 1 || fd > HOST_MAX_OPEN_FILES || !g_host_fds[fd - 1]) return -9;
    return (fseek(g_host_fds[fd - 1], (long)offset, SEEK_SET) == 0) ? 0 : -5;
}

int host_hal_file_sync(int fd)
{
    if (fd < 1 || fd > HOST_MAX_OPEN_FILES || !g_host_fds[fd - 1]) return -9;
    fflush(g_host_fds[fd - 1]);
    g_host_file_syncs++;
    return 0;
}

int host_hal_file_close(int fd)
{
    if (fd < 1 || fd > HOST_MAX_OPEN_FILES || !g_host_fds[fd - 1]) return -9;
    fclose(g_host_fds[fd - 1]);
    g_host_fds[fd - 1] = NULL;
    g_host_file_closes++;
    return 0;
}

int host_hal_file_has_size(const char *path, uint64_t min_bytes, bool *exists_ok)
{
    if (exists_ok) *exists_ok = false;
    if (!path || !path[0]) return -1;
    char hp[512];
    struct stat st;
    dfs_to_host_path(path, hp, sizeof(hp));
    if (stat(hp, &st) != 0) {
        const char *slash = strrchr(path, '\\');
        if (!slash || slash == path) return 0;
        dfs_to_host_path(slash, hp, sizeof(hp));
        if (stat(hp, &st) != 0) return 0;
    }
    if (exists_ok) *exists_ok = ((uint64_t)st.st_size >= min_bytes);
    return 0;
}

void host_hal_file_close_all(void)
{
    for (int i = 0; i < HOST_MAX_OPEN_FILES; i++) {
        if (g_host_fds[i]) {
            fclose(g_host_fds[i]);
            g_host_fds[i] = NULL;
            g_host_file_closes++;
        }
    }
}

static int g_failures = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        g_failures++; \
    } else { \
        printf("  PASS: %s\n", (msg)); \
    } \
} while (0)

static void tap_btn(lantern_btn_t btn)
{
    kern_input_inject(btn, true);
    kern_step_once();
    host_hal_advance_ms(20);
    kern_input_inject(btn, false);
    kern_step_once();
    host_hal_advance_ms(20);
}

/* With LB_FB_DUMP_DIR set, writes the 720x480 CLUT8 back buffer to DIR/name.raw (for a look). */
static void dump_fb(const char *name)
{
    const char *dir = getenv("LB_FB_DUMP_DIR");
    if (!dir || !dir[0]) return;
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.raw", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(kern_disp_get_backbuf(), 1, (size_t)S5II_PORT2_WIN_W * S5II_PORT2_WIN_H, f);
    fclose(f);
}

/* With LB_FB_DUMP_DIR set, writes a 960x640 ARGB plane buffer
 * (word = a<<24|b<<16|g<<8|r, as kern_disp_plane.c writes it). */
static void dump_argb(const char *name, const uint32_t *buf)
{
    const char *dir = getenv("LB_FB_DUMP_DIR");
    if (!dir || !dir[0] || !buf) return;
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.argb", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(buf, 4, (size_t)LANTERN_DISP_PLANE_W * LANTERN_DISP_PLANE_H, f);
    fclose(f);
}

/* With LB_FB_DUMP_DIR set, draws the dumped screens in the default look (MONOCHROME theme,
 * solid background, theme accent) instead of whatever earlier steps left, for the docs. */
static void dump_fb_default_look(void)
{
    const char *dir = getenv("LB_FB_DUMP_DIR");
    if (!dir || !dir[0]) return;
    lantern_settings_t cfg = *kern_get_settings();
    cfg.theme_id = LTHEME_SLATE_MONO;
    cfg.bg_mode = LBG_SOLID_BLACK;
    cfg.accent_override = LACCENT_DEFAULT;
    kern_apply_settings(&cfg);
}

static uint32_t count_nonblack_pixels(const uint8_t *fb)
{
    uint32_t n = 0;
    for (size_t i = 0; i < (size_t)S5II_PORT2_WIN_W * S5II_PORT2_WIN_H; i++) {
        if (fb[i] != LCOL_BLACK && fb[i] != LCOL_TRANSP) n++;
    }
    return n;
}

/* ---------- v0.4 A1/A2 Ad-Hoc Test Modules (ABI, Missing Service, Degraded) ---------- */
static uint32_t g_adhoc_starts = 0;
static uint32_t g_adhoc_abi_seen_major = 99;
static uint32_t g_adhoc_abi_seen_minor = 99;
static uint32_t g_adhoc_struct_sz_seen = 0;
static mod_status_t g_adhoc_st = MOD_IDLE;

static int adhoc_ok_start(const lantern_svc_table_t *svc)
{
    g_adhoc_starts++;
    g_adhoc_abi_seen_major = svc->abi_major;
    g_adhoc_abi_seen_minor = svc->abi_minor;
    g_adhoc_struct_sz_seen = svc->struct_size;
    g_adhoc_st = MOD_RUNNING;
    return 0;
}
static bool adhoc_ok_tick(void) { return g_adhoc_st == MOD_RUNNING; }
static int  adhoc_ok_stop(void) { g_adhoc_st = MOD_SETTLED; return 0; }
static mod_status_t adhoc_ok_status(void) { return g_adhoc_st; }
static const char  *adhoc_ok_summary(void) { return "adhoc-ok"; }
static void adhoc_ok_release(void) { g_adhoc_st = MOD_RECLAIMABLE; }

static int adhoc_stuck_start(const lantern_svc_table_t *svc)
{
    (void)svc;
    g_adhoc_st = MOD_RUNNING;
    return 0;
}
static bool adhoc_stuck_tick(void) { return true; }
static int  adhoc_stuck_stop(void) { g_adhoc_st = MOD_STOPPING; return 0; } /* Refuses to settle! */
static void adhoc_stuck_release(void) { g_adhoc_st = MOD_DEGRADED; }

static const lantern_module_t g_mod_older_v01 = {
    .id = 90, .name = "LegacyV01", .category = LANTERN_MOD_CAT_SYSTEM,
    .min_abi_major = 0, .min_abi_minor = 1,
    .svc_mask = LANTERN_SVC_DISP | LANTERN_SVC_INPUT,
    .start = adhoc_ok_start, .tick = adhoc_ok_tick, .request_stop = adhoc_ok_stop,
    .get_status = adhoc_ok_status, .get_summary = adhoc_ok_summary, .release = adhoc_ok_release,
};

static const lantern_module_t g_mod_future_v09 = {
    .id = 91, .name = "FutureV09", .category = LANTERN_MOD_CAT_SYSTEM,
    .min_abi_major = 0, .min_abi_minor = LANTERN_SVC_ABI_MINOR + 1U, /* always one newer than the runtime */
    .svc_mask = LANTERN_SVC_DISP,
    .start = adhoc_ok_start, .tick = adhoc_ok_tick, .request_stop = adhoc_ok_stop,
    .get_status = adhoc_ok_status, .get_summary = adhoc_ok_summary, .release = adhoc_ok_release,
};

static const lantern_module_t g_mod_missing_svc = {
    .id = 92, .name = "NeedsUnknownSvc", .category = LANTERN_MOD_CAT_SYSTEM,
    .min_abi_major = 0, .min_abi_minor = 4,
    .svc_mask = LANTERN_SVC_DISP | (1U << 28),
    .start = adhoc_ok_start, .tick = adhoc_ok_tick, .request_stop = adhoc_ok_stop,
    .get_status = adhoc_ok_status, .get_summary = adhoc_ok_summary, .release = adhoc_ok_release,
};

static const lantern_module_t g_mod_stuck_degrade = {
    .id = 93, .name = "StuckWorker", .category = LANTERN_MOD_CAT_SYSTEM,
    .min_abi_major = 0, .min_abi_minor = 4,
    .svc_mask = LANTERN_SVC_DISP,
    .start = adhoc_stuck_start, .tick = adhoc_stuck_tick, .request_stop = adhoc_stuck_stop,
    .get_status = adhoc_ok_status, .get_summary = adhoc_ok_summary, .release = adhoc_stuck_release,
};

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    char sd_dir[] = "/tmp/lightbulb_sd_XXXXXX";
    if (!mkdtemp(sd_dir)) { perror("mkdtemp"); return 1; }
    char data_dir[320];
    snprintf(data_dir,  sizeof(data_dir),  "%s/DATA",  sd_dir);
    mkdir(data_dir,  0755);

    printf("=== Lumix Lightbulb OS v0.4 Integrated Release Test ===\n");
    host_hal_init(sd_dir);

    /* A8: Pre-seed a STALE unacknowledged QUIT in the retained CMD page before boot! */
    lantern_cmd_page_t *stale_cmd = kern_host_cmd_page();
    memset(stale_cmd, 0, sizeof(*stale_cmd));
    stale_cmd->magic   = LANTERN_CMD_MAGIC;
    stale_cmd->seq     = 99;
    stale_cmd->ack_seq = 98;
    stale_cmd->cmd     = RIG_CMD_QUIT;

    uint64_t boot_p0 = LANTERN_PARAM_HIDE_GR1;
    lantern_kernel_boot_common(395000UL, boot_p0);
    CHECK(stale_cmd->seq == 0 && stale_cmd->ack_seq == 0 && stale_cmd->cmd == 0,
          "A8: Stale retained RIG! CMD page scrubbed unconditionally on boot");
    CHECK(kern_step_once() == true && !kern_shutdown_requested(),
          "A8: Stale QUIT from prior session does NOT trigger shutdown");
    CHECK(sizeof(lantern_status_page_t) <= LANTERN_STATUS_SIZE,
          "Status page struct fits inside 256 B LANTERN_STATUS_SIZE window");
    CHECK(kern_module_count() == 1,
          "Kernel registry has Settings only");
    CHECK(kern_osal_is_gr1_hidden(), "Boot hides Pipe-0 GR1 HUD");
    CHECK(kern_input_is_hooked(), "Boot installs TSK4302 input manager");
    CHECK(count_nonblack_pixels(kern_disp_get_backbuf()) > 20000, "Home Shell renders large high-contrast UI");

    /* Verify least-privilege masks across the modules */
    CHECK((kern_module_get(0)->svc_mask & (LANTERN_SVC_CAPTURE | LANTERN_SVC_FILE_WRITE)) == 0,
          "Settings has NO capture / file_write");

    /* Home puts Settings FIRST, Exit second */
    tap_btn(LBTN_SET);   /* Settings */
    CHECK(kern_module_status(0) == MOD_RUNNING,
          "Home launches Settings on 1 tap of SET");
    tap_btn(LBTN_Q);
    CHECK(kern_module_status(0) == MOD_IDLE, "Settings returned cleanly to Home");
    /* ======================================================================
     * STEP 1: Memory snapshot (strip batch D: regsnap/frame/sd/linux
     * probes retired, snapshot kept)
     * ====================================================================== */
    printf("\n--- Step 1: Memory snapshot ---\n");
    /* Memory snapshot (ISO probe): two regions, one starting inside a page, one unreadable page. */
    {
        const uint64_t va0 = 0x110000000ULL;
        const size_t   ilen = 0x60000U;
        uint8_t *img = (uint8_t *)malloc(ilen);
        CHECK(img != NULL, "MEM SNAP: test image allocated");
        if (img) {
            for (size_t i = 0; i < ilen; i++) img[i] = (uint8_t)((i * 2246822519U) >> 11);
            static const lantern_memsnap_region_t regs[2] = {
                { "data", 0x110000280ULL, 0x00021000U },   /* starts and ends inside pages */
                { "heap", 0x110040000ULL, 0x00010000U },
            };
            const uint64_t hole = 0x110044000ULL;          /* page 4 of "heap" reads as unmapped */
            kern_inst_memsnap_set_test(regs, 2, img, va0, ilen, hole);
            lantern_memsnap_result_t ms;
            memset(&ms, 0, sizeof(ms));
            size_t last = 0;
            int mrc = kern_inst_memsnap(640U, &ms, NULL, &last);
            CHECK(mrc == 0 && ms.index == 0U && ms.iso_label == 640U && ms.zero_pages == 1U &&
                  ms.total_bytes == 0x31000U && strstr(ms.detail, "OK MEMSN00 iso 640") != NULL,
                  "MEM SNAP: MEMSN00 written, labelled ISO 640, one unreadable page");

            char mp[512];
            snprintf(mp, sizeof(mp), "%s/DATA/MEMSN00.BIN", sd_dir);
            FILE *mf = fopen(mp, "rb");
            uint8_t *back = (uint8_t *)malloc(0x31000U);
            size_t got = (mf && back) ? fread(back, 1, 0x31000U, mf) : 0;
            if (mf) fclose(mf);
            bool same = got == 0x31000U && back &&
                        memcmp(back, img + 0x280U, 0x21000U) == 0 &&
                        memcmp(back + 0x21000U, img + 0x40000U, 0x4000U) == 0 &&
                        memcmp(back + 0x25000U + 0x1000U, img + 0x45000U, 0xB000U) == 0;
            bool zeros = got == 0x31000U && back;
            for (size_t i = 0; zeros && i < 0x1000U; i++) zeros = back[0x25000U + i] == 0;
            CHECK(same && zeros, "MEM SNAP: regions copied byte-identical, the unreadable page as zeros");
            free(back);

            snprintf(mp, sizeof(mp), "%s/DATA/MEMSN00.TXT", sd_dir);
            mf = fopen(mp, "rb");
            char man[2048];
            size_t mn = mf ? fread(man, 1, sizeof(man) - 1, mf) : 0;
            if (mf) fclose(mf);
            man[mn] = '\0';
            CHECK(strstr(man, "SCHEMA=memsnap-v1") && strstr(man, "FIELD=iso") && strstr(man, "VALUE=640") &&
                  strstr(man, "REGION data 0x110000280 0 135168 0") &&
                  strstr(man, "REGION heap 0x110040000 135168 65536 1") &&
                  strstr(man, "STATUS=OK") && strstr(man, "# END_MEMSNAP"),
                  "MEM SNAP: manifest lists each region's VA, file offset, size and zero pages");

            memset(&ms, 0, sizeof(ms));
            mrc = kern_inst_memsnap(4000U, &ms, NULL, NULL);
            CHECK(mrc == 0 && ms.index == 1U && strstr(ms.detail, "MEMSN01 iso 4000") != NULL,
                  "MEM SNAP: the next snapshot takes the next free number");
            memset(&ms, 0, sizeof(ms));
            mrc = kern_inst_memsnap_field(1U, 28U, &ms, NULL, NULL);
            snprintf(mp, sizeof(mp), "%s/DATA/MEMSN02.TXT", sd_dir);
            mf = fopen(mp, "rb");
            mn = mf ? fread(man, 1, sizeof(man) - 1, mf) : 0;
            if (mf) fclose(mf);
            man[mn] = '\0';
            CHECK(mrc == 0 && ms.index == 2U && strstr(man, "FIELD=aperture") &&
                  strstr(man, "VALUE=28"),
                  "MEM SNAP: field snapshot labelled FIELD=aperture VALUE=28");
            kern_inst_memsnap_set_test(NULL, 0, NULL, 0, 0, 0);
            free(img);
        }
    }

    /* Camera ISO from the RTOS exposure state: three copies and the 1/6-stop index must agree. */
    {
        const uint64_t cva = 0x115CA5000ULL;
        uint8_t *cimg = (uint8_t *)calloc(1, 0x7000U);
        CHECK(cimg != NULL, "CAMERA ISO: test image allocated");
        if (cimg) {
            #define CAM_PUT(va, v) do { uint32_t t_ = (v); memcpy(cimg + ((va) - cva), &t_, 4); } while (0)
            kern_inst_memsnap_set_test(NULL, 0, cimg, cva, 0x7000U, 0);
            CHECK(kern_inst_camera_iso() == 0U, "CAMERA ISO: all zero is not an ISO");
            CAM_PUT(0x115CA5EACULL, 4000U); CAM_PUT(0x115CA5EB0ULL, 4000U);
            CAM_PUT(0x115CAB704ULL, 4000U); CAM_PUT(0x115CA5EC0ULL, 40U);
            CHECK(kern_inst_camera_iso() == 4000U, "CAMERA ISO: 4000 read from the exposure state");
            CAM_PUT(0x115CA5EACULL, 640U); CAM_PUT(0x115CA5EB0ULL, 640U);
            CAM_PUT(0x115CAB704ULL, 640U); CAM_PUT(0x115CA5EC0ULL, 24U);
            CHECK(kern_inst_camera_iso() == 640U, "CAMERA ISO: 640 read from the exposure state");
            CAM_PUT(0x115CAB704ULL, 800U);
            CHECK(kern_inst_camera_iso() == 0U, "CAMERA ISO: copies that disagree are not trusted");
            CAM_PUT(0x115CAB704ULL, 640U); CAM_PUT(0x115CA5EC0ULL, 26U);
            CHECK(kern_inst_camera_iso() == 0U, "CAMERA ISO: an index that disagrees is not trusted");
            CAM_PUT(0x115CA5EACULL, 700U); CAM_PUT(0x115CA5EB0ULL, 700U);
            CAM_PUT(0x115CAB704ULL, 700U); CAM_PUT(0x115CA5EC0ULL, 24U);
            CHECK(kern_inst_camera_iso() == 0U, "CAMERA ISO: a value off the 1/3-stop series is not trusted");
            kern_inst_memsnap_set_test(NULL, 0, NULL, 0, 0, 0);
            CHECK(kern_inst_camera_iso() == 0U, "CAMERA ISO: unreadable memory gives 0");
            #undef CAM_PUT
            free(cimg);
        }
    }

    /* Photo Style built-ins resolve through the firmware ID->tag table
     * (synthetic table: id 3 -> NAT, id 10 -> VLOG, terminator 46). */
    {
        const uint64_t sva = 0x11608C000ULL;
        const size_t slen = (size_t)(0x11E749B18ULL + 0x1000ULL - sva);
        uint8_t *simg = (uint8_t *)mmap(NULL, slen, PROT_READ | PROT_WRITE,
                                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        CHECK(simg != MAP_FAILED, "PHOTO STYLE: sparse test image mapped");
        if (simg != MAP_FAILED) {
            uint8_t *ui = simg + (0x11608CBE0ULL + 0xE0CULL - sva);
            uint8_t *tab = simg + (0x11E749B18ULL - sva);
            char *nat = (char *)tab + 0x400; strcpy(nat, "NAT");
            uint64_t nat_va = 0x11E749B18ULL + 0x400ULL;
            uint16_t id3 = 3, term = 46;
            memcpy(tab, &id3, 2); memcpy(tab + 8, &nat_va, 8);
            memcpy(tab + 20 * 16, &term, 2);
            kern_inst_memsnap_set_test(NULL, 0, simg, sva, slen, 0);
            char ps[48];
            *ui = 3;
            CHECK(kern_inst_photo_style(ps, sizeof(ps)) && !strcmp(ps, "自然"),
                  "PHOTO STYLE: built-in id resolves via firmware tag table");
            *ui = 10;
            CHECK(kern_inst_photo_style(ps, sizeof(ps)) && !strcmp(ps, "V-Log"),
                  "PHOTO STYLE: V-Log id 10");
            *ui = 35;
            CHECK(kern_inst_photo_style(ps, sizeof(ps)) && !strcmp(ps, "实时LUT"),
                  "PHOTO STYLE: enum 35 direct-maps to 实时LUT (21 log anchor)");
            *ui = 99;
            CHECK(!kern_inst_photo_style(ps, sizeof(ps)),
                  "PHOTO STYLE: unknown id stays --");
            {   /* unknown-enum log is rate-limited: same enum, one line */
                int before = 0, after = 0;
                const char *lg = lantern_log_text();
                while ((lg = strstr(lg, "not in firmware table")) != NULL) { before++; lg++; }
                (void)kern_inst_photo_style(ps, sizeof(ps));
                (void)kern_inst_photo_style(ps, sizeof(ps));
                lg = lantern_log_text();
                while ((lg = strstr(lg, "not in firmware table")) != NULL) { after++; lg++; }
                CHECK(before >= 1 && after == before,
                      "PHOTO STYLE: unknown enum logged once, repeats silent");
            }
            kern_inst_memsnap_set_test(NULL, 0, NULL, 0, 0, 0);
            munmap(simg, slen);
        }
    }

    /* Shadow logs (OSD_ST all-field diff batch 3 / battery
     * state+ADC / mode candidate A+0x227): read-only, change-only,
     * fail-safe. */
    {
        const uint64_t bva = 0x10F819000ULL;
        const size_t blen = (size_t)(0x12131C000ULL - bva);
        uint8_t *bimg = (uint8_t *)mmap(NULL, blen, PROT_READ | PROT_WRITE,
                                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        CHECK(bimg != MAP_FAILED, "SHADOW LOG: sparse test image mapped");
        if (bimg != MAP_FAILED) {
            uint16_t *osd = (uint16_t *)(bimg + (0x12131B978ULL - bva));
            osd[0x36U / 2] = 11;    /* focus */
            osd[0x38U / 2] = 1;     /* AF lock */
            osd[0x3AU / 2] = 22;    /* AF mode */
            osd[0x3CU / 2] = 33;    /* focus */
            osd[0x40U / 2] = 44;    /* AF area */
            osd[0x54U / 2] = 55;    /* style */
            osd[0x90U / 2] = 66;    /* last field of the diff range */
            /* real-camera shape 2026-12-21: state byte 3 duplicated
             * in adjacent slots (0x0303), ADC u16 763 duplicated
             * (0x02FB02FB) -- reads must not widen either field */
            *(uint16_t *)(bimg + (0x115D07EAAULL - bva)) = 0x0303U;
            *(uint16_t *)(bimg + (0x10F819216ULL - bva)) = 3;
            *(uint32_t *)(bimg + (0x115D07EB0ULL - bva)) = 0x02FB02FBU;
            bimg[0x115CA5BC0ULL + 0x227U - bva] = 4;
            kern_inst_memsnap_set_test(NULL, 0, bimg, bva, blen, 0);
            uint32_t log0 = lantern_log_length();
            kern_inst_shadow_log_tick();
            const char *tail = lantern_log_text() + log0;
            CHECK(strstr(tail, "OSD baseline") && !strstr(tail, "OSD shadow +"),
                  "SHADOW LOG: OSD first read baseline line, no dump");
            CHECK(strstr(tail, "BATT shadow state=3 state2=3 adc=763"),
                  "SHADOW LOG: battery state byte=3 + ADC u16, no percentage");
            CHECK(strstr(tail, "MODE shadow cand=4"),
                  "SHADOW LOG: mode candidate A+0x227 line");
            log0 = lantern_log_length();
            kern_inst_shadow_log_tick();
            kern_inst_shadow_log_tick();
            CHECK(lantern_log_length() == log0,
                  "SHADOW LOG: unchanged values stay silent (rate limit)");
            host_hal_advance_ms(250);
            osd[0x02U / 2] = 7;         /* outside the old +0x30.. range */
            osd[0x3AU / 2] = 23;
            osd[0x90U / 2] = 67;
            bimg[0x115CA5BC0ULL + 0x227U - bva] = 3;
            log0 = lantern_log_length();
            kern_inst_shadow_log_tick();
            tail = lantern_log_text() + log0;
            CHECK(strstr(tail, "OSD shadow +0x02=0->7 +0x3a=22->23 +0x90=66->67 t=") &&
                  !strstr(tail, "+0x36=") && !strstr(tail, "+0x54=") &&
                  strstr(tail, "MODE shadow cand=3") &&
                  !strstr(tail, "BATT shadow"),
                  "SHADOW LOG: OSD diff lists only changed fields off=old->new");
            /* BATT anti-spam: ADC jitter alone stays silent, one
             * sample at 60 s, state change logs at once */
            *(uint16_t *)(bimg + (0x115D07EB0ULL - bva)) = 764U;
            host_hal_advance_ms(250);
            log0 = lantern_log_length();
            kern_inst_shadow_log_tick();
            CHECK(!strstr(lantern_log_text() + log0, "BATT shadow"),
                  "SHADOW LOG: BATT ADC jitter alone does not spam");
            host_hal_advance_ms(59500U);   /* 60 s since the first line */
            log0 = lantern_log_length();
            kern_inst_shadow_log_tick();
            CHECK(strstr(lantern_log_text() + log0,
                         "BATT shadow state=3 state2=3 adc=764"),
                  "SHADOW LOG: BATT 60 s ADC sample line");
            *(uint16_t *)(bimg + (0x115D07EAAULL - bva)) = 0x0404U;
            *(uint16_t *)(bimg + (0x10F819216ULL - bva)) = 4;
            host_hal_advance_ms(250);
            log0 = lantern_log_length();
            kern_inst_shadow_log_tick();
            CHECK(strstr(lantern_log_text() + log0,
                         "BATT shadow state=4 state2=4 adc=764"),
                  "SHADOW LOG: BATT state change logs immediately");
            /* 候选对号只进影子日志：+0x54 调整态、+0x60 ISO 重复 */
            osd[0x54U / 2] = 1;
            osd[0x60U / 2] = 800;
            host_hal_advance_ms(250);
            log0 = lantern_log_length();
            kern_inst_shadow_log_tick();
            tail = lantern_log_text() + log0;
            CHECK(strstr(tail, "OSD_CAND adj54=55->1") &&
                  strstr(tail, "OSD_CAND iso60=0->800"),
                  "CAND: adj54/iso60 explicit shadow lines, log only");
            {
                uint16_t o[73], n[73];
                char diff[256];
                memset(o, 0, sizeof(o)); memset(n, 0, sizeof(n));
                n[0] = 1; n[0x3AU / 2] = 23; o[0x3AU / 2] = 22; n[72] = 9;
                CHECK(kern_inst_osd_shadow_diff(o, n, diff, sizeof(diff)) == 3 &&
                      !strcmp(diff, "+0x00=0->1 +0x3a=22->23 +0x90=0->9") &&
                      kern_inst_osd_shadow_diff(n, n, diff, sizeof(diff)) == 0 &&
                      diff[0] == '\0',
                      "SHADOW LOG: diff format pinned, +0x00..+0x90, none = empty");
            }
            kern_inst_memsnap_set_test(NULL, 0, NULL, 0, 0, 0);
            host_hal_advance_ms(250);
            log0 = lantern_log_length();
            kern_inst_shadow_log_tick();
            host_hal_advance_ms(250);
            kern_inst_shadow_log_tick();
            tail = lantern_log_text() + log0;
            int fails = 0;
            const char *fp = tail;
            while ((fp = strstr(fp, "shadow fail")) != NULL) { fails++; fp++; }
            CHECK(fails == 3 && strstr(tail, "OSD shadow fail") &&
                  strstr(tail, "BATT shadow fail") &&
                  strstr(tail, "MODE shadow fail"),
                  "SHADOW LOG: unreadable addresses log fail once, no crash");
            munmap(bimg, blen);
        }
    }

    /* WB kelvin: state object +0x1F4 u16, range-checked. */
    {
        const uint64_t kva = 0x115CA5000ULL;
        const size_t klen = 0x1000U;
        uint8_t *kimg = (uint8_t *)mmap(NULL, klen, PROT_READ | PROT_WRITE,
                                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        CHECK(kimg != MAP_FAILED, "WBK: sparse test image mapped");
        if (kimg != MAP_FAILED) {
            uint16_t *kp = (uint16_t *)(kimg + (0x115CA5DB4ULL - kva));
            kern_inst_memsnap_set_test(NULL, 0, kimg, kva, klen, 0);
            *kp = 5200U;
            CHECK(kern_inst_wb_kelvin() == 5200U, "WBK: 5200K read");
            *kp = 500U;
            CHECK(kern_inst_wb_kelvin() == 0U, "WBK: out of range stays --");
            kern_inst_memsnap_set_test(NULL, 0, NULL, 0, 0, 0);
            munmap(kimg, klen);
        }
    }

    /* Aperture shadow candidate (unverified, read-only): x10 in f/0.7..f/64
     * shows as f/x.y with the shadow flag; anything else stays --. */
    {
        const uint64_t ava = 0x1172B6000ULL;
        uint8_t *aimg = (uint8_t *)calloc(1, 0x1000U);
        CHECK(aimg != NULL, "APERTURE SHADOW: test image allocated");
        if (aimg) {
            #define AP_PUT(v) do { uint32_t t_ = (v); memcpy(aimg + 0xF94U, &t_, 4); } while (0)
            lantern_live_hud_state_t ast;
            kern_inst_memsnap_set_test(NULL, 0, aimg, ava, 0x1000U, 0);
            kern_live_hud_set_state(NULL);
            AP_PUT(28U);
            CHECK(kern_inst_camera_aperture_x10_shadow() == 28U,
                  "APERTURE SHADOW: 28 read as f/2.8 candidate");
            kern_live_hud_get_state(&ast);
            CHECK(!strcmp(ast.lens, "F2.8") && ast.aperture_shadow == 1U,
                  "APERTURE SHADOW: HUD shows f/2.8 flagged as shadow");
            AP_PUT(7U);
            CHECK(kern_inst_camera_aperture_x10_shadow() == 7U,
                  "APERTURE SHADOW: lower bound f/0.7 accepted");
            AP_PUT(640U);
            CHECK(kern_inst_camera_aperture_x10_shadow() == 640U,
                  "APERTURE SHADOW: upper bound f/64 accepted");
            AP_PUT(6U);
            CHECK(kern_inst_camera_aperture_x10_shadow() == 0U,
                  "APERTURE SHADOW: below range rejected");
            AP_PUT(641U);
            CHECK(kern_inst_camera_aperture_x10_shadow() == 0U,
                  "APERTURE SHADOW: above range rejected");
            CHECK(kern_inst_camera_aperture_x10_shadow_raw() == 641U,
                  "APERTURE RAW: out-of-range word kept raw for the log");
            AP_PUT(0xFFFFFFFFU);
            CHECK(kern_inst_camera_aperture_x10_shadow() == 0U &&
                  kern_inst_camera_aperture_x10_shadow_raw() == 0xFFFFFFFFU,
                  "APERTURE RAW: sentinel word logged raw, display stays --");
            AP_PUT(28U);
            kern_live_hud_get_state(&ast);
            CHECK(!strcmp(ast.lens, "F2.8"),
                  "APERTURE SHADOW: valid value again recovers display");
            AP_PUT(0U);
            kern_live_hud_get_state(&ast);
            CHECK(!strcmp(ast.lens, "--") && ast.aperture_shadow == 0U,
                  "APERTURE SHADOW: zero stays -- without the shadow flag");
            kern_inst_memsnap_set_test(NULL, 0, NULL, 0, 0, 0);
            CHECK(kern_inst_camera_aperture_x10_shadow() == 0U,
                  "APERTURE SHADOW: unreadable memory gives 0");
            CHECK(kern_live_hud_aperture_redraw_due("f/2.8", "f/4.0", 50U),
                  "APERTURE FAST: change at throttle bound redraws immediately");
            CHECK(!kern_live_hud_aperture_redraw_due("f/2.8", "f/4.0", 49U),
                  "APERTURE FAST: change inside 50 ms coalesces, not floods");
            CHECK(!kern_live_hud_aperture_redraw_due("f/2.8", "f/2.8", 1000U),
                  "APERTURE FAST: unchanged value never redraws");
            /* 降耗签名：不变永不提交，五项直读任一变化节流后提交。 */
            {
                lantern_live_hud_state_t sst; memset(&sst, 0, sizeof(sst));
                snprintf(sst.lens, sizeof(sst.lens), "F2.8");
                snprintf(sst.shutter, sizeof(sst.shutter), "1/200");
                snprintf(sst.iso, sizeof(sst.iso), "400");
                snprintf(sst.style, sizeof(sst.style), "STD");
                snprintf(sst.wb, sizeof(sst.wb), "5200");
                lantern_hud_signature_t sa, sb;
                kern_live_hud_signature_build(&sa, &sst, false);
                kern_live_hud_signature_build(&sb, &sst, false);
                CHECK(!kern_live_hud_signature_due(&sa, &sb, true, 60000U),
                      "SIG: unchanged state never redraws (no 1s periodic)");
                CHECK(kern_live_hud_signature_due(&sa, &sb, false, 50U),
                      "SIG: first frame after enter redraws");
                const char *fields[5] = { "F4.0", "1/100", "800", "V-Log", "6000" };
                char *dsts[5] = { sst.lens, sst.shutter, sst.iso, sst.style, sst.wb };
                size_t caps[5] = { sizeof(sst.lens), sizeof(sst.shutter),
                                   sizeof(sst.iso), sizeof(sst.style), sizeof(sst.wb) };
                for (int i = 0; i < 5; i++) {
                    char keep[32]; snprintf(keep, sizeof(keep), "%s", dsts[i]);
                    snprintf(dsts[i], caps[i], "%s", fields[i]);
                    kern_live_hud_signature_build(&sb, &sst, false);
                    CHECK(kern_live_hud_signature_due(&sa, &sb, true, 50U),
                          "SIG: each of five readouts change redraws");
                    CHECK(!kern_live_hud_signature_due(&sa, &sb, true, 49U),
                          "SIG: change inside 50 ms throttled");
                    snprintf(dsts[i], caps[i], "%s", keep);
                }
                sst.recording = 1U; sst.rec_ms = 1500U;
                kern_live_hud_signature_build(&sa, &sst, false);
                sst.rec_ms = 1999U;
                kern_live_hud_signature_build(&sb, &sst, false);
                CHECK(!kern_live_hud_signature_due(&sa, &sb, true, 60000U),
                      "SIG: rec sub-second does not redraw");
                sst.rec_ms = 2000U;
                kern_live_hud_signature_build(&sb, &sst, false);
                CHECK(kern_live_hud_signature_due(&sa, &sb, true, 50U),
                      "SIG: rec second tick redraws");
                sst.battery_blink_on ^= 1U;
                kern_live_hud_signature_build(&sb, &sst, false);
                CHECK(kern_live_hud_signature_due(&sa, &sb, true, 50U),
                      "SIG: battery blink phase redraws");
                kern_live_hud_signature_build(&sb, &sst, true);
                CHECK(kern_live_hud_signature_due(&sa, &sb, true, 50U),
                      "SIG: pulse edge redraws");
            }
            #undef AP_PUT
            free(aimg);
        }
    }

    /* Shutter/ISO shadow candidates (unverified, read-only): shutter
     * denominator x10 snaps to nominal steps, ISO votes against the known
     * copy, disagreement is Auto (-- + AUTO tag), anything else stays --. */
    {
        const uint64_t eva = 0x115CA5000ULL;
        uint8_t *eimg = (uint8_t *)calloc(1, 0x1000U);
        CHECK(eimg != NULL, "EXPOSURE SHADOW: test image allocated");
        if (eimg) {
            #define EX_PUT(off, v) do { uint32_t t_ = (v); memcpy(eimg + (off), &t_, 4); } while (0)
            lantern_live_hud_state_t est;
            uint8_t iso_auto = 0xFFU;
            kern_inst_memsnap_set_test(NULL, 0, eimg, eva, 0x1000U, 0);
            kern_live_hud_set_state(NULL);
            EX_PUT(0xD00U, 600U); EX_PUT(0xD4CU, 400U); EX_PUT(0xEACU, 400U);
            CHECK(kern_inst_camera_shutter_x10_shadow() == 600U,
                  "SHUTTER SHADOW: 600 read as 1/60 candidate");
            kern_live_hud_get_state(&est);
            CHECK(!strcmp(est.shutter, "1/60") && est.shutter_shadow == 1U,
                  "SHUTTER SHADOW: HUD shows 1/60 flagged as shadow");
            CHECK(kern_inst_camera_iso_shadow(&iso_auto) == 400U && iso_auto == 0U,
                  "ISO SHADOW: candidate and known copy agree on 400");
            CHECK(!strcmp(est.iso, "400") && est.iso_shadow == 1U && est.iso_auto == 0U,
                  "ISO SHADOW: HUD shows 400 flagged as shadow");
            EX_PUT(0xD00U, 1280U);
            kern_live_hud_get_state(&est);
            CHECK(!strcmp(est.shutter, "1/125"),
                  "SHUTTER SHADOW: raw 1280 snaps to nominal 1/125");
            EX_PUT(0xD00U, 1000U);
            kern_live_hud_get_state(&est);
            CHECK(!strcmp(est.shutter, "1/100"),
                  "SHUTTER SHADOW: uncollected step 1/100 reads");
            EX_PUT(0xD00U, 3200U);
            kern_live_hud_get_state(&est);
            CHECK(!strcmp(est.shutter, "1/320"),
                  "SHUTTER SHADOW: uncollected step 1/320 reads");
            EX_PUT(0xD00U, 10U);
            kern_live_hud_get_state(&est);
            CHECK(!strcmp(est.shutter, "1\"") && est.shutter_shadow == 1U,
                  "SHUTTER LONG: raw 10 provisional 1 inch (unverified encoding)");
            {
                /* 长曝暂定表（分母x10取整，碰撞组取第一档）+ 范围外 -- */
                static const struct { uint32_t raw; const char *want; } lt[] = {
                    { 1U, "8\"" }, { 2U, "5\"" }, { 3U, "3.2\"" },
                    { 4U, "2.5\"" }, { 5U, "2\"" }, { 6U, "1.6\"" },
                    { 8U, "1.3\"" }, { 10U, "1\"" },
                    { 13U, "1/1.3" }, { 16U, "1/1.6" }, { 20U, "1/2" },
                    { 600U, "1/60" }, { 1280U, "1/125" },
                    { 0U, "--" }, { 7U, "--" }, { 9U, "--" },
                    { 11U, "--" }, { 12U, "--" }, { 700U, "--" },
                };
                bool lok = true;
                for (size_t i = 0; i < sizeof(lt) / sizeof(lt[0]); i++) {
                    char out[12];
                    bool ok = kern_inst_shutter_format(lt[i].raw, out,
                                                       sizeof(out));
                    if (strcmp(out, lt[i].want) ||
                        ok != (strcmp(lt[i].want, "--") != 0))
                        lok = false;
                }
                CHECK(lok, "SHUTTER LONG: format table long/fraction/unknown");
                EX_PUT(0xD00U, 4U);
                kern_live_hud_get_state(&est);
                CHECK(!strcmp(est.shutter, "2.5\""),
                      "SHUTTER LONG: HUD shows 2.5 inch provisional");
                EX_PUT(0xD00U, 7U);
                kern_live_hud_get_state(&est);
                CHECK(!strcmp(est.shutter, "--") &&
                      kern_inst_camera_shutter_x10_shadow_raw() == 7U,
                      "SHUTTER LONG: raw 7 unknown stays --, raw kept for log");
            }
            EX_PUT(0xD00U, 700U);
            CHECK(kern_inst_camera_shutter_x10_shadow() == 0U,
                  "SHUTTER SHADOW: between-steps value rejected");
            EX_PUT(0xD00U, 0U);
            CHECK(kern_inst_camera_shutter_x10_shadow() == 0U,
                  "SHUTTER SHADOW: zero (BULB/25s+ guess) rejected stays --");
            EX_PUT(0xD4CU, 800U); EX_PUT(0xEACU, 800U);
            kern_live_hud_get_state(&est);
            CHECK(!strcmp(est.iso, "800"),
                  "ISO SHADOW: uncollected step 800 reads");
            EX_PUT(0xEACU, 640U);
            CHECK(kern_inst_camera_iso_shadow(&iso_auto) == 0U && iso_auto == 1U,
                  "ISO SHADOW: set/actual disagreement reads as Auto");
            kern_live_hud_get_state(&est);
            CHECK(!strcmp(est.iso, "800") && est.iso_auto == 0U,
                  "ISO HOLD: transient disagreement keeps last valid, no -- flicker");
            host_hal_advance_ms(600U);
            kern_live_hud_get_state(&est);
            CHECK(!strcmp(est.iso, "--") && est.iso_auto == 1U,
                  "ISO SHADOW: disagreement over 500 ms shows -- with AUTO tag");
            EX_PUT(0xD4CU, 700U); EX_PUT(0xEACU, 700U);
            CHECK(kern_inst_camera_iso_shadow(&iso_auto) == 0U && iso_auto == 0U,
                  "ISO SHADOW: off-series value rejected, not Auto");
            EX_PUT(0xD4CU, 0U); EX_PUT(0xEACU, 0U);
            kern_live_hud_get_state(&est);
            CHECK(!strcmp(est.iso, "--") && est.iso_shadow == 0U,
                  "ISO SHADOW: zero stays -- without the shadow flag");
            kern_inst_memsnap_set_test(NULL, 0, NULL, 0, 0, 0);
            CHECK(kern_inst_camera_shutter_x10_shadow() == 0U &&
                  kern_inst_camera_iso_shadow(&iso_auto) == 0U,
                  "EXPOSURE SHADOW: unreadable memory gives 0");
            #undef EX_PUT
            free(eimg);
        }
    }

    /* ======================================================================
     * STEP 1C: Settings Module — Live Theme, GR1
     * ====================================================================== */
    printf("\n--- Step 1C: Settings Page ---\n");
    CHECK(kern_launch_module(0) == 0, "Settings launched cleanly");
    /* Camera rows first, look rows next (position 0 = Camera OSD,
     * position 6 = Theme, position 14 = Config File, last). */
    tap_btn(LBTN_SET);  /* row 0: Camera OSD -> shown */
    CHECK(!kern_osal_is_gr1_hidden(), "Settings restored GR1 HUD live");
    tap_btn(LBTN_SET);  /* toggle GR1 hidden back */
    CHECK(kern_osal_is_gr1_hidden(), "Settings re-hid GR1 HUD live");
    for (int i = 0; i < 6; i++) tap_btn(LBTN_DOWN); /* row 6: Theme */
    CHECK(kern_get_settings()->theme_id == LTHEME_SLATE_MONO, "Default theme is MONOCHROME (SLATE_MONO)");
    tap_btn(LBTN_RIGHT);/* MONOCHROME -> CRIMSON_DARK */
    CHECK(kern_get_settings()->theme_id == LTHEME_CRIMSON_DARK, "Settings switched theme MONOCHROME -> CRIMSON_DARK");
    /* End-of-list render: scroll to the last rows incl. Background
     * Test; label table must cover every id (15 rows, batch D). */
    for (int i = 0; i < 8; i++) tap_btn(LBTN_DOWN); /* position 6 -> 14 (last) */
    kern_step_once();
    CHECK(count_nonblack_pixels(kern_disp_get_backbuf()) > 500,
          "Settings end-of-list rows render (Background Test label in bounds)");
    tap_btn(LBTN_DOWN); /* wraps to first row */
    kern_step_once();
    CHECK(count_nonblack_pixels(kern_disp_get_backbuf()) > 500,
          "Settings wraps from last row back to first");
    tap_btn(LBTN_Q);    /* Q exits Settings back to Home */
    CHECK(kern_module_status(0) == MOD_IDLE, "Settings returned cleanly to Home");

    /* 2026-12-19 real-camera reload: Home -> Settings (toggle key cycled
     * 1->2, Q hold) -> Q back to Home -> UP warm-reloaded the camera.
     * Replay the shape: selection on Settings, toggle row cycled a full
     * turn back to AF-ON hold, Q exit, then UP must just move the
     * selection up one (Settings -> Exit, wrapping), stay in Home, keep
     * keys suppressed from stock, and log the nav/render signature. */
    {
        home_ui_init();
        kern_step_once();
        CHECK(home_ui_selection() == 0U, "Home UP reload repro: selection on Settings");
        tap_btn(LBTN_SET);              /* launch Settings from Home */
        CHECK(kern_module_status(0) == MOD_RUNNING, "Home UP reload repro: Settings launched");
        tap_btn(LBTN_DOWN);             /* row 1: Toggle Key */
        for (int i = 0; i < LTOGGLE_COUNT; i++) tap_btn(LBTN_SET);
        CHECK(kern_get_settings()->toggle_hotkey == LTOGGLE_AFON_HOLD,
              "Home UP reload repro: toggle key cycled full turn");
        tap_btn(LBTN_Q);                /* back to Home, selection stays 0 */
        CHECK(kern_module_status(0) == MOD_IDLE && home_ui_selection() == 0U &&
              kern_input_get_suppress(),
              "Home UP reload repro: Q returns to Home, keys suppressed");
        uint32_t log_before = lantern_log_length();
        tap_btn(LBTN_UP);
        const char *log_tail = lantern_log_text() + log_before;
        CHECK(home_ui_selection() == 1U && kern_os_is_visible() &&
              !kern_shutdown_requested() &&
              count_nonblack_pixels(kern_disp_get_backbuf()) > 500,
              "Home UP reload repro: UP moves selection 0->1, no reload/shutdown");
        CHECK(strstr(log_tail, "HOME nav") && strstr(log_tail, "sel=0->1") &&
              strstr(log_tail, "HOME render-in") && strstr(log_tail, "HOME render-out"),
              "Home UP reload repro: nav + render in/out logged");
        CHECK((kern_input_host_keep_bank(0, 0x04U, 0, 0) & 0x04U) == 0U,
              "Home UP reload repro: UP consumed, never reaches stock");
        (void)kern_input_host_keep_bank(0, 0, 0, 0);
    }

    /* ======================================================================
     * STEP 1C2: Live HUD shooting overlay (default camera screen)
     * ====================================================================== */
    printf("\n--- Step 1C2: Live HUD ---\n");
    {
        static uint32_t lcd_hud[LANTERN_DISP_PLANE_W * LANTERN_DISP_PLANE_H];
        kern_disp_plane_host_buffer(lcd_hud);
        lantern_settings_t hs = *kern_get_settings();
        hs.stable_display = 1U;
        hs.live_hud = 1U;
        CHECK(kern_apply_settings(&hs) == 0 && kern_disp_plane_requested() && kern_disp_plane_active(),
              "Live HUD: plane 0x15 active before switching to the camera screen");
        {   /* Batch 2 degrade: no LBUI.BIN on the card yet, so hiding
             * must stay on the stock UI (GR1 restored, keys released,
             * degrade logged), never the old CLUT route/black screen. */
            uint32_t log0 = lantern_log_length();
            kern_os_set_visible(false);
            const char *tail = lantern_log_text() + log0;
            (void)kern_input_host_keep_bank(0, 0, 0, 0);   /* clear route latch */
            CHECK(!kern_os_is_visible() && !kern_live_hud_active() &&
                  !kern_osal_is_gr1_hidden() &&
                  (kern_input_host_keep_bank(0, 0, 0, 0) & 0x04U) != 0U &&
                  strstr(tail, "LBUI degrade") && strstr(tail, "stock UI"),
                  "LBUI degrade: missing assets -> stock UI, GR1 restored, logged");
            kern_os_set_visible(true);
            kern_hud_lbui_host_set_loaded(1);   /* seam: assets validated */
        }
        uint32_t commits0 = kern_disp_commit_count();
        kern_os_set_visible(false);
        CHECK(!kern_os_is_visible() && kern_live_hud_active() && kern_disp_plane_active(),
              "Live HUD: hiding Lightbulb enters the custom camera screen on plane 0x15");
        CHECK(kern_disp_commit_count() > commits0, "Live HUD: first frame committed");
        CHECK(!kern_live_hud_stock_shown() && kern_hud_lbui_applies(),
              "DISP two-state: entry goes straight to new UI, no 3 s boot peek");
        tap_btn(LBTN_Q);      /* Q opens the control centre */
        CHECK(!kern_live_hud_stock_shown() && kern_live_hud_control_open(),
              "Q: opens control centre from new UI");
        tap_btn(LBTN_Q);      /* Q closes it again */
        CHECK(!kern_live_hud_control_open() && !kern_live_hud_stock_shown(),
              "Q: closes control centre back to shooting new UI");
        tap_btn(LBTN_DISP);   /* pure stock, persistent */
        CHECK(kern_live_hud_stock_shown() && !kern_disp_plane_active() &&
              !kern_disp_plane_requested() && !kern_osal_is_gr1_hidden() &&
              !kern_hud_lbui_applies(),
              "DISP two-state: pure stock常显, plane released (GR0 back), GR1 on");
        host_hal_advance_ms(6000);
        kern_step_once();
        CHECK(kern_live_hud_stock_shown(),
              "DISP two-state: stock survives past 5 s, no peek expiry");
        tap_btn(LBTN_DISP);   /* back to new UI */
        CHECK(!kern_live_hud_stock_shown() && kern_disp_plane_active() &&
              kern_hud_lbui_applies() &&
              kern_disp_plane_slot19(0, S5II_DISP_VOTE_ALLOW_ALL) == 0xFCU,
              "DISP two-state: DISP again returns new UI, GR0 off GR1/GR2 on");
        kern_live_hud_render();
        tap_btn(LBTN_Q);
        CHECK(kern_live_hud_control_open(), "Live HUD: menu opens for shutter test");
        tap_btn(LBTN_SHUTTER);
        CHECK(!kern_live_hud_control_open(),
              "Live HUD: shutter closes menu back to shooting screen");
        tap_btn(LBTN_Q);
        tap_btn(LBTN_REC);
        CHECK(!kern_live_hud_control_open(),
              "Live HUD: REC closes menu back to shooting screen");
        tap_btn(LBTN_DISP);
        CHECK(kern_live_hud_stock_shown(), "DISP two-state: stock before shutter");
        tap_btn(LBTN_SHUTTER);
        CHECK(kern_live_hud_stock_shown(),
              "DISP two-state: shutter shoots stock, stock常显不结束");
        tap_btn(LBTN_Q);
        CHECK(kern_live_hud_stock_shown() && !kern_live_hud_control_open(),
              "DISP two-state: Q in pure stock belongs to stock, no centre");
        tap_btn(LBTN_DISP);
        CHECK(!kern_live_hud_stock_shown(), "DISP two-state: back to new UI");
        kern_input_inject(LBTN_SHUTTER, true);   /* half-press held */
        kern_step_once();
        tap_btn(LBTN_Q);
        CHECK(!kern_live_hud_control_open(),
              "Q: ignored while shutter held");
        kern_input_inject(LBTN_SHUTTER, false);
        kern_step_once();
        tap_btn(LBTN_Q);
        CHECK(kern_live_hud_control_open(),
              "Q: opens again after shutter release");
        tap_btn(LBTN_Q);
        const uint8_t *fb = kern_disp_get_backbuf();
        CHECK(fb[240 * S5II_PORT2_WIN_W + 360] == LCOL_TRANSP,
              "Live HUD: live view centre is transparent (live view untouched)");
        CHECK(count_nonblack_pixels(fb) == 0,
              "Live HUD: CLUT buffer stays transparent (LBUI plane draws, batch 2)");
        CHECK(kern_get_settings()->hud_lang == LHUD_LANG_AUTO, "Live HUD: default language is Auto");
        {
            static uint8_t en_fb[S5II_PORT2_WIN_W * S5II_PORT2_WIN_H];
            tap_btn(LBTN_Q);   /* open the control centre: its labels are localized */
            memcpy(en_fb, fb, sizeof(en_fb));
            lantern_settings_t zc = *kern_get_settings();
            zc.hud_lang = LHUD_LANG_ZH;
            CHECK(kern_apply_settings(&zc) == 0, "Live HUD: Chinese language setting accepted");
            kern_live_hud_render();
            CHECK(memcmp(en_fb, fb, sizeof(en_fb)) == 0 &&
                  kern_live_hud_lang_zh() &&
                  kern_disp_ui_measure("快捷控制", LUI_FONT_HUD_MID) > 60 &&
                  kern_disp_ui_measure("ISO 自动", LUI_FONT_HUD_SM) > 50,
                  "Live HUD: Chinese language selected, UTF-8 measures (LBUI words)");
            zc.hud_lang = LHUD_LANG_AUTO;
            (void)kern_apply_settings(&zc);
            kern_live_hud_render();
            tap_btn(LBTN_Q);    /* close again before the key tests below */
        }
        {   /* 临时快照卡（yun 2026-12-21）：对焦框卡 SET 直达快照页 */
            tap_btn(LBTN_Q);
            tap_btn(LBTN_RIGHT);  /* 网格左右±1: sel 0 -> 1 快照卡 */
            CHECK(kern_live_hud_selection() == 1U && kern_live_hud_page() == 0U,
                  "临时快照卡: 选中第2卡");
            tap_btn(LBTN_SET);
            CHECK(kern_live_hud_control_open() && kern_live_hud_page() == 1U,
                  "临时快照卡: SET直达快照页");
            tap_btn(LBTN_PLAY);
            CHECK(kern_live_hud_page() == 0U, "临时快照卡: PLAY翻页回控制中心");
            tap_btn(LBTN_Q);
        }
        {   /* 退出原厂条（yun 2026-12-21）：下键两段到达 sel6，上键回底行；
             * SET 触发 kern_request_shutdown 与主页退出同一逻辑（Step5 已验
             * shutdown 本身，此处不按 SET 免得提前停机打断后续用例）。 */
            tap_btn(LBTN_Q);
            tap_btn(LBTN_DOWN);
            CHECK(kern_live_hud_selection() == 3U, "退出条: 下键到底行");
            tap_btn(LBTN_DOWN);
            CHECK(kern_live_hud_selection() == 6U, "退出条: 再下键到退出原厂");
            tap_btn(LBTN_UP);
            CHECK(kern_live_hud_selection() == 4U, "退出条: 上键回底行中央");
            tap_btn(LBTN_LEFT); tap_btn(LBTN_LEFT); tap_btn(LBTN_LEFT);
            tap_btn(LBTN_LEFT); tap_btn(LBTN_LEFT);
            CHECK(kern_live_hud_selection() == 6U, "退出条: 左键循环可达");
            tap_btn(LBTN_RIGHT);
            CHECK(kern_live_hud_selection() == 0U, "退出条: 右键循环回首卡");
            tap_btn(LBTN_Q);
        }
        CHECK(kern_disp_ui_measure("设置", LUI_FONT_LG) >= 40 &&
              kern_disp_ui_measure("工作台", LUI_FONT_SM) >= 60 &&
              kern_disp_ui_measure("内存快照", LUI_FONT_SM) >= 80 &&
              kern_disp_ui_measure("构图网格", LUI_FONT_HUD_SM) >= 80,
              "ZH batch: module pages measure Chinese via UI text path");
        CHECK(kern_disp_ui_measure("Q", LUI_FONT_HUD_SM) > 0,
              "ZH batch: Q glyph present (tail box checked in tour render)");
        CHECK(kern_input_get_suppress() == false, "Live HUD: camera receives shutter/AF/other keys");
        CHECK((kern_input_host_keep_bank(0, 0, 0, 0) & 0x2040U) == 0U &&
              (kern_input_host_keep_bank(0, 0, 0, 0) & 0x0FU) == 0x0FU,
              "Q/DISP: closed consumes only Q+DISP, all directions pass");
        tap_btn(LBTN_Q);
        CHECK(kern_live_hud_control_open() && kern_live_hud_page() == 0,
              "Q: opens the control centre");
        CHECK((kern_input_host_keep_bank(0, 0, 0, 0) & 0x0FU) == 0U &&
              (kern_input_host_keep_bank(0, 0, 0, 0) & 0x100U) != 0U,
              "Live HUD: nav keys are consumed while open, shutter still passes");
        tap_btn(LBTN_RIGHT);
        CHECK(kern_live_hud_page() == 0 && kern_live_hud_selection() == 1U,
              "Grid: RIGHT moves selection +1, no page flip");
        tap_btn(LBTN_DOWN);
        CHECK(kern_live_hud_selection() == 4U, "Grid: DOWN moves selection +3 (row)");
        tap_btn(LBTN_UP);
        CHECK(kern_live_hud_selection() == 1U, "Grid: UP moves selection -3 (row)");
        tap_btn(LBTN_LEFT);
        CHECK(kern_live_hud_selection() == 0U, "Grid: LEFT moves selection -1");
        tap_btn(LBTN_PLAY);
        CHECK(kern_live_hud_page() == 1, "PLAY: flips to Snapshot page");
        tap_btn(LBTN_PLAY);
        CHECK(kern_live_hud_page() == 0, "PLAY: flips back to Control Centre");
        CHECK(kern_live_hud_grid_on(), "Live HUD: overlay grid is on by default");
        tap_btn(LBTN_SET);
        CHECK(!kern_live_hud_grid_on(), "Live HUD: SET toggles the overlay grid");
        tap_btn(LBTN_SET);
        CHECK(kern_live_hud_grid_on(), "Live HUD: SET toggles the overlay grid back on");
        tap_btn(LBTN_Q);
        CHECK(kern_live_hud_active() && !kern_live_hud_control_open(),
              "Live HUD: Q closes the control centre, camera screen stays");
        {   /* LBUI is the only HUD draw route (batch 3 deleted the
             * embedded-atlas route): the gate is loaded + active +
             * new-UI state + page 0/1; missing assets never apply. */
            kern_hud_lbui_host_set_loaded(0);
            CHECK(!kern_hud_lbui_applies(),
                  "LBUI gate: assets not loaded -> does not apply (degrade to stock)");
            kern_hud_lbui_host_set_loaded(1);
            CHECK(kern_hud_lbui_applies() && kern_live_hud_page() < 2U,
                  "LBUI gate: loaded + active + page 0/1 -> applies");
        }
        {   /* GPT D baked assets on card: missing file degrades to stock,
             * valid LBUI.BIN loads whole into RAM and blits. */
            const char *src = getenv("LB_LBUI_BIN");
            kern_hud_lbui_host_set_loaded(-1);   /* real card result */
            kern_hud_lbui_try_load();
            CHECK(!kern_hud_lbui_loaded(),
                  "LBUI: missing card asset degrades to stock, no crash");
            if (src) {
                char dst[512];
                snprintf(dst, sizeof(dst), "%s/DATA/LBUI.BIN", g_sd_root);
                FILE *in = fopen(src, "rb"), *out = fopen(dst, "wb");
                CHECK(in && out, "LBUI: test asset staged on fake card");
                if (in && out) {
                    static uint8_t buf[65536]; size_t n;
                    while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
                        (void)fwrite(buf, 1, n, out);
                }
                if (in) fclose(in);
                if (out) fclose(out);
                kern_hud_lbui_try_load();
                CHECK(kern_hud_lbui_loaded(),
                      "LBUI: card asset validated and loaded into RAM");
                lantern_live_hud_state_t d1;
                memset(&d1, 0, sizeof(d1));
                strcpy(d1.mode, "A"); strcpy(d1.lens, "f/2.8");
                strcpy(d1.shutter, "1/1000"); strcpy(d1.iso, "400");
                strcpy(d1.wb, "5200"); strcpy(d1.focus, "AFC");
                strcpy(d1.style, "L.\xe6\x96\xb0\xe7\xbb\x8f\xe5\x85\xb8");
                strcpy(d1.shots, "1286"); strcpy(d1.detect, "--");
                d1.battery_bars = LHUD_BATT_4; d1.card_present = 1U;
                d1.ev_kind = LHUD_EV_COMP; d1.ev_thirds = 1; d1.ev_valid = 1U;
                d1.ev_comp_medium = LHUD_EV_MEDIUM_STILLS;
                d1.details = 1U;
                d1.shutter_shadow = d1.aperture_shadow = d1.iso_shadow = 1U;
                kern_live_hud_set_state(&d1);
                CHECK(kern_hud_lbui_applies(),
                      "LBUI: baked-asset draw applies without manual enable");
                kern_hud_lbui_draw(lcd_hud, LANTERN_DISP_PLANE_W);
                uint32_t nz = 0;
                for (size_t i = 0; i < (size_t)LANTERN_DISP_PLANE_W *
                                        LANTERN_DISP_PLANE_H; i++)
                    if (lcd_hud[i] >> 24) nz++;
                CHECK(nz > 20000 && nz < 400000,
                      "LBUI: sprites+glyphs draw, live view stays clear");
                CHECK(lcd_hud[320 * LANTERN_DISP_PLANE_W + 480] == 0,
                      "LBUI: frame centre transparent");
                dump_argb("argb_lbui_photo", lcd_hud);
                lantern_live_hud_state_t unk;
                memset(&unk, 0, sizeof(unk));
                unk.card_present = 2U; unk.details = 1U;
                kern_live_hud_set_state(&unk);
                kern_hud_lbui_draw(lcd_hud, LANTERN_DISP_PLANE_W);
                dump_argb("argb_lbui_unknown", lcd_hud);
                /* 21版: 平时短弧±3, EV展开长弧±5淡入, 未知无指针 */
                kern_live_hud_set_state(&d1);
                CHECK(!kern_hud_lbui_ev_expanded(),
                      "LBUI21: short arc by default");
                kern_hud_lbui_ev_expand();
                CHECK(kern_hud_lbui_ev_expanded(),
                      "LBUI21: EV expand long arc");
                CHECK(kern_inst_aperture_decode(0x001C001CU) == 28U &&
                      kern_inst_aperture_decode(0x00200020U) == 32U &&
                      kern_inst_aperture_decode(10U) == 0U &&
                      kern_inst_aperture_decode(28U) == 28U,
                      "LBUI21: aperture low16, sentinel 10 blocked");
                for (int f = 0; f < 4; f++)
                    kern_hud_lbui_draw(lcd_hud, LANTERN_DISP_PLANE_W);
                dump_argb("argb_lbui_ev_fade", lcd_hud);
                for (int f = 0; f < 8; f++)
                    kern_hud_lbui_draw(lcd_hud, LANTERN_DISP_PLANE_W);
                dump_argb("argb_lbui_ev_long", lcd_hud);
                strcpy(d1.style, "V-Log");
                kern_live_hud_set_state(&d1);
                kern_hud_lbui_draw(lcd_hud, LANTERN_DISP_PLANE_W);
                dump_argb("argb_lbui_vlog", lcd_hud);
                d1.recording = 1U; d1.rec_ms = 13000U;
                d1.ev_comp_medium = LHUD_EV_MEDIUM_VIDEO;
                strcpy(d1.remaining, "1h 24m");
                kern_live_hud_set_state(&d1);
                kern_hud_lbui_draw(lcd_hud, LANTERN_DISP_PLANE_W);
                dump_argb("argb_lbui_recording", lcd_hud);
                /* 快捷菜单 GPT 定版：Q 开控制中心六卡，无快捷工具页 */
                d1.recording = 0U;
                d1.ev_comp_medium = LHUD_EV_MEDIUM_STILLS;
                strcpy(d1.style, "V-Log"); strcpy(d1.wb, "AWB");
                strcpy(d1.detect, "\xe4\xba\xba");
                kern_live_hud_set_state(&d1);
                tap_btn(LBTN_Q);
                CHECK(kern_live_hud_control_open() &&
                      kern_live_hud_page() == 0U && kern_hud_lbui_applies(),
                      "LBUI CC: Q opens GPT control centre (baked)");
                kern_hud_lbui_draw(lcd_hud, LANTERN_DISP_PLANE_W);
                nz = 0;
                for (size_t i = 0; i < (size_t)LANTERN_DISP_PLANE_W *
                                        LANTERN_DISP_PLANE_H; i++)
                    if (lcd_hud[i] >> 24) nz++;
                CHECK(nz > 300000, "LBUI CC: centre page backdrop+tiles draw");
                dump_argb("argb_lbui_center", lcd_hud);
                tap_btn(LBTN_PLAY);
                CHECK(kern_live_hud_page() == 1U && kern_hud_lbui_applies(),
                      "LBUI CC: PLAY flips to snapshot page (LBUI)");
                kern_hud_lbui_draw(lcd_hud, LANTERN_DISP_PLANE_W);
                nz = 0;
                for (size_t i = 0; i < (size_t)LANTERN_DISP_PLANE_W *
                                        LANTERN_DISP_PLANE_H; i++)
                    if (lcd_hud[i] >> 24) nz++;
                CHECK(nz > 300000,
                      "LBUI snapshot: backdrop + glyph numbers draw");
                dump_argb("argb_lbui_snapshot", lcd_hud);
                tap_btn(LBTN_PLAY);
                CHECK(kern_live_hud_page() == 0U && kern_hud_lbui_applies(),
                      "LBUI CC: PLAY flips back to centre six tiles");
                tap_btn(LBTN_Q);
                CHECK(!kern_live_hud_control_open(),
                      "LBUI CC: Q closes back to shooting HUD");
                kern_live_hud_set_state(NULL);
                kern_live_hud_render();
            }
        }

        {   /* 降耗第二步贴图快路径帧对比：合成素材覆盖 tag0/1/2、
             * 不透明整行段/半透明/透明/跨行 run/四边裁剪/alpha
             * 缩放，与旧逐像素算法参考实现整帧 memcmp 逐字节一致。 */
            static uint8_t pack[8192];
            static uint32_t fa[960 * 640], fb[960 * 640];
            memset(pack, 0, sizeof(pack));
            const int EW = 37, EH = 11, ETOT = EW * EH;
            uint8_t *ep = pack + 4096;
            size_t en = 0;
            int filled = 0;
            #define RUN0(cnt) do { ep[en++] = 0; \
                ep[en++] = (uint8_t)((cnt) & 0xFF); \
                ep[en++] = (uint8_t)((cnt) >> 8); filled += (cnt); } while (0)
            #define RUN1(cnt, r, g, b, a) do { ep[en++] = 1; \
                ep[en++] = (uint8_t)((cnt) & 0xFF); \
                ep[en++] = (uint8_t)((cnt) >> 8); \
                ep[en++] = (r); ep[en++] = (g); ep[en++] = (b); \
                ep[en++] = (a); filled += (cnt); } while (0)
            #define RUN2(cnt) do { ep[en++] = 2; \
                ep[en++] = (uint8_t)((cnt) & 0xFF); \
                ep[en++] = (uint8_t)((cnt) >> 8); \
                for (int i_ = 0; i_ < (cnt); i_++) { \
                    static const uint8_t alphas_[5] = { 255, 255, 128, 0, 255 }; \
                    ep[en++] = (uint8_t)(i_ * 37 + 11); \
                    ep[en++] = (uint8_t)(i_ * 91 + 7); \
                    ep[en++] = (uint8_t)(i_ * 53 + 3); \
                    ep[en++] = alphas_[i_ % 5]; \
                } filled += (cnt); } while (0)
            RUN2(50); RUN0(13); RUN1(80, 10, 200, 30, 255);
            RUN1(40, 250, 20, 90, 100); RUN2(100); RUN1(30, 1, 2, 3, 0);
            RUN1(ETOT - filled, 200, 210, 220, 255);
            #undef RUN0
            #undef RUN1
            #undef RUN2
            /* 索引项 0：id,w,h,rsv,x,y,off,len（小端） */
            pack[0] = 0; pack[1] = 0;
            pack[2] = (uint8_t)EW; pack[3] = 0;
            pack[4] = (uint8_t)EH; pack[5] = 0;
            pack[8] = (uint8_t)(-5); pack[9] = 0xFF;   /* x=-5 左裁剪 */
            pack[10] = 3; pack[11] = 0;                 /* y=3 */
            pack[12] = 0x00; pack[13] = 0x10;           /* off=4096 */
            pack[16] = (uint8_t)(en & 0xFF);
            pack[17] = (uint8_t)((en >> 8) & 0xFF);
            kern_hud_lbui_host_install_pack(pack, sizeof(pack));
            bool frame_ok = true;
            static const struct { int ox, oy, alpha; } cases[4] = {
                { 0, 0, 255 }, { 0, 0, 90 },
                { 940, -6, 255 }, { 100, 635, 200 },
            };
            for (int ci = 0; ci < 4; ci++) {
                for (size_t i = 0; i < 960U * 640U; i++) {
                    uint32_t v = 0x80102030U + (uint32_t)(i * 2654435761U >> 24);
                    fa[i] = v; fb[i] = v;
                }
                if (!kern_hud_lbui_host_blit(fa, 960, 0, cases[ci].ox,
                                             cases[ci].oy, cases[ci].alpha))
                    frame_ok = false;
                /* 旧逐像素参考实现（改快路径前算法原样） */
                {
                    const uint8_t *q = pack + 4096, *qend = q + en;
                    int idx = 0;
                    int bx = -5 + cases[ci].ox, by = 3 + cases[ci].oy;
                    while (q < qend && idx < ETOT) {
                        uint8_t tag = *q++;
                        int count = q[0] | (q[1] << 8); q += 2;
                        if (tag == 0) { idx += count; continue; }
                        for (int i = 0; i < count && idx < ETOT; i++, idx++) {
                            const uint8_t *px = tag == 1 ? q : q + (size_t)i * 4U;
                            int a = px[3] * cases[ci].alpha / 255;
                            int x = bx + idx % EW, y = by + idx / EW;
                            if (a && x >= 0 && x < 960 && y >= 0 && y < 640) {
                                uint32_t *pp = fb + (size_t)y * 960U + x;
                                if (a == 255) {
                                    *pp = 0xFF000000U |
                                          ((uint32_t)px[2] << 16) |
                                          ((uint32_t)px[1] << 8) | px[0];
                                } else {
                                    uint32_t d = *pp;
                                    int da = (int)(d >> 24);
                                    int oa = a + da * (255 - a) / 255;
                                    if (oa <= 0) *pp = 0;
                                    else {
                                        int r = (px[0] * a + (int)(d & 0xFFU) * da * (255 - a) / 255) / oa;
                                        int g = (px[1] * a + (int)((d >> 8) & 0xFFU) * da * (255 - a) / 255) / oa;
                                        int b = (px[2] * a + (int)((d >> 16) & 0xFFU) * da * (255 - a) / 255) / oa;
                                        *pp = ((uint32_t)oa << 24) |
                                              ((uint32_t)b << 16) |
                                              ((uint32_t)g << 8) | (uint32_t)r;
                                    }
                                }
                            }
                        }
                        q += tag == 1 ? 4U : (size_t)count * 4U;
                    }
                }
                if (memcmp(fa, fb, sizeof(fa)) != 0) frame_ok = false;
            }
            CHECK(frame_ok,
                  "POWER2 BLIT: fast path frame byte-identical to per-pixel reference");
            kern_hud_lbui_host_uninstall_pack();
            kern_hud_lbui_try_load();  /* env 素材在则重装真包，无则保持降级 */
        }

        /* Memory snapshot page: PLAY flips pages, LEFT/RIGHT cycle FIELD,
         * UP/DOWN adjust VALUE, SET saves and reports number + FIELD +
         * VALUE. Small test regions. */
        {
            static uint8_t snap_img[0x20000];
            static const lantern_memsnap_region_t snap_regs[1] = {
                { "data", 0x110000000ULL, 0x00010000U },
            };
            kern_inst_memsnap_set_test(snap_regs, 1, snap_img,
                                       0x110000000ULL, sizeof(snap_img), 0);
            lantern_settings_t zc = *kern_get_settings();
            zc.hud_lang = LHUD_LANG_ZH;
            (void)kern_apply_settings(&zc);
            if (!kern_hud_lbui_loaded()) kern_hud_lbui_host_set_loaded(1);
            tap_btn(LBTN_Q);
            tap_btn(LBTN_PLAY);
            CHECK(kern_live_hud_page() == 1U && kern_live_hud_snap_field() == 0U &&
                  kern_live_hud_snap_value() == 640U,
                  "HUD snapshot: PLAY to page 1, FIELD=iso VALUE=640 default");
            tap_btn(LBTN_RIGHT);
            CHECK(kern_live_hud_snap_field() == 1U && kern_live_hud_snap_value() == 28U,
                  "HUD snapshot: RIGHT cycles FIELD to aperture VALUE=28");
            tap_btn(LBTN_LEFT);
            bool field_back = kern_live_hud_snap_field() == 0U;
            tap_btn(LBTN_RIGHT);
            CHECK(field_back && kern_live_hud_snap_field() == 1U,
                  "HUD snapshot: LEFT/RIGHT cycle FIELD both ways");
            tap_btn(LBTN_UP);
            bool val_up = kern_live_hud_snap_value() == 32U;
            tap_btn(LBTN_DOWN);
            CHECK(val_up && kern_live_hud_snap_value() == 28U,
                  "HUD snapshot: UP/DOWN adjust VALUE 28->32->28");
            tap_btn(LBTN_SET);
            CHECK(strstr(kern_live_hud_snap_msg(), "已保存 MEMSN") &&
                  strstr(kern_live_hud_snap_msg(), "FIELD=aperture") &&
                  strstr(kern_live_hud_snap_msg(), "VALUE=28"),
                  "HUD snapshot: saved prompt carries number/FIELD/VALUE");
            kern_live_hud_render();
            CHECK(kern_hud_lbui_applies() &&
                  count_nonblack_pixels(kern_disp_get_backbuf()) == 0 &&
                  kern_live_hud_snap_saved() >= 1U,
                  "HUD snapshot: LBUI page route, CLUT transparent, saved count");
            tap_btn(LBTN_Q);
            zc.hud_lang = LHUD_LANG_AUTO;
            (void)kern_apply_settings(&zc);
            kern_inst_memsnap_set_test(NULL, 0, NULL, 0, 0, 0);
        }

        /* Input routing latch + Q pre-arm (release-edge / double-owner fixes).
         * LEFT pressed while closed belongs to the stock side; Q then opens
         * the centre and pre-arms the open mask in the packet path, so RIGHT
         * in the same packet is already consumed, while LEFT keeps passing
         * through its release. */
        CHECK((kern_input_host_keep_bank(0, 0x01U, 0, 0) & 0x01U) != 0U,
              "Input latch: LEFT pressed while HUD closed passes to camera");
        {
            uint32_t keep = kern_input_host_keep_bank(0, 0x01U | 0x2000U | 0x02U, 0, 0);
            CHECK((keep & 0x01U) != 0U && (keep & 0x2000U) == 0U && (keep & 0x02U) == 0U,
                  "Input latch: Q pre-arms open mask, held LEFT still passes");
        }
        kern_step_once();
        CHECK(kern_live_hud_control_open(),
              "Input latch: Q packet opens the control centre on the tick");
        {
            uint32_t keep = kern_input_host_keep_bank(0, 0, 0, 0);
            CHECK((keep & 0x01U) != 0U && (keep & 0x2000U) == 0U && (keep & 0x02U) == 0U,
                  "Input latch: stock side sees the LEFT release, menu keys stay consumed");
        }
        kern_step_once();

        /* Q closes the centre; holding Q a beat longer must not leak the
         * held tail to the stock side (phantom stock Q menu). */
        CHECK((kern_input_host_keep_bank(0, 0x2000U, 0, 0) & 0x2000U) == 0U,
              "Input latch: Q pressed while open is consumed");
        kern_step_once();
        CHECK(!kern_live_hud_control_open(), "Input latch: Q closes the centre");
        CHECK((kern_input_host_keep_bank(0, 0x2000U, 0, 0) & 0x2000U) == 0U,
              "Input latch: Q held after close stays consumed");
        CHECK((kern_input_host_keep_bank(0, 0, 0, 0) & 0x2000U) == 0U,
              "Input latch: Q release stays consumed");
        (void)kern_input_host_keep_bank(0, 0, 0, 0);   /* idle packet clears the latch */
        {
            uint32_t keep = kern_input_host_keep_bank(0, 0, 0, 0);
            CHECK((keep & 0x2000U) == 0U && (keep & 0x0FU) == 0x0FU,
                  "Input latch: latch clears, closed mask Q consumed directions pass");
        }
        kern_step_once();

        /* Dpad + joystick in the same direction are one logical press. */
        tap_btn(LBTN_Q);
        CHECK(kern_live_hud_control_open() && kern_live_hud_page() == 0,
              "Joystick: centre reopened for direction tests");
        kern_input_host_banks(0x02U, 0, 0x02U);   /* dpad RIGHT + joystick RIGHT */
        kern_step_once();
        CHECK(kern_live_hud_selection() == 1U,
              "Joystick: dpad+joystick RIGHT moves selection one tile, not two");
        kern_input_host_banks(0, 0, 0);
        kern_step_once();
        kern_input_host_banks(0x02U, 0, 0x02U);
        kern_step_once();
        CHECK(kern_live_hud_selection() == 2U,
              "Joystick: second combined RIGHT moves one more tile");
        kern_input_host_banks(0, 0, 0x02U);       /* release dpad, joystick still right */
        kern_step_once();
        CHECK(kern_live_hud_selection() == 2U,
              "Joystick: releasing one source while the other holds is no edge");
        kern_input_host_banks(0, 0, 0);
        kern_step_once();
        tap_btn(LBTN_LEFT);
        tap_btn(LBTN_LEFT);
        CHECK(kern_live_hud_selection() == 0U && kern_live_hud_grid_on(),
              "Joystick: selection back to tile 0, grid on");
        /* 降耗第二步：拍摄态睡眠 50 ms，OS 可见仍 2 ms；钩子快照
         * 入环后，同一睡眠窗内按下又松开（无 step 间隔）不丢键。 */
        CHECK(kern_shell_sleep_ms(false) == 50U &&
              kern_shell_sleep_ms(true) == 2U,
              "POWER2: shell sleep shooting 50ms, OS visible 2ms");
        kern_input_host_banks(0x02U, 0, 0);   /* RIGHT down */
        kern_input_host_banks(0, 0, 0);       /* RIGHT up, same window */
        kern_input_host_banks(0x02U, 0, 0);   /* RIGHT down again */
        kern_input_host_banks(0, 0, 0);       /* RIGHT up again */
        kern_step_once();
        CHECK(kern_live_hud_selection() == 2U,
              "POWER2: two short RIGHT presses in one sleep window both land");
        kern_input_host_banks(0x01U, 0, 0);
        kern_input_host_banks(0, 0, 0);
        kern_input_host_banks(0x01U, 0, 0);
        kern_input_host_banks(0, 0, 0);
        kern_step_once();
        CHECK(kern_live_hud_selection() == 0U &&
              kern_input_held_mask() == 0U,
              "POWER2: two short LEFT presses return, held mask clear");
        /* 路由锁存须空闲包清除（释放尾巴归菜单），清后方向放行 */
        (void)kern_input_host_keep_bank(0, 0, 0, 0);
        (void)kern_input_host_keep_bank(0, 0, 0, 0);
        kern_step_once();

        /* SET + joystick-press reporting together toggle once. */
        kern_input_inject(LBTN_SET, true);
        kern_input_inject(LBTN_JOY_PRESS, true);
        kern_step_once();
        kern_input_inject(LBTN_SET, false);
        kern_input_inject(LBTN_JOY_PRESS, false);
        kern_step_once();
        CHECK(!kern_live_hud_grid_on(),
              "Joystick: SET+joystick-press together toggle the grid once");
        host_hal_advance_ms(200);
        kern_input_inject(LBTN_JOY_PRESS, true);
        kern_step_once();
        kern_input_inject(LBTN_JOY_PRESS, false);
        kern_step_once();
        CHECK(kern_live_hud_grid_on(),
              "Joystick: later joystick-press alone toggles back");
        tap_btn(LBTN_Q);
        /* ---- QA boundary block (feat/hud-qa-boundary) ---- */
        {
            lantern_live_hud_state_t qs;
            kern_live_hud_set_state(NULL);
            kern_live_hud_get_state(&qs);
            kern_live_hud_get_state(NULL);   /* must be a no-op, not a crash */
            CHECK(qs.battery_pct == 0xFFU && qs.card_present == 2U && qs.ev_valid == 0U &&
                  !strcmp(qs.mode, "--") && !strcmp(qs.lens, "--") &&
                  !strcmp(qs.shutter, "--") && !strcmp(qs.wb, "--") &&
                  !strcmp(qs.focus, "--") && !strcmp(qs.shots, "--") &&
                  !strcmp(qs.detect, "--") &&
                  !strcmp(qs.remaining, "--"),
                  "Live HUD QA: unmapped provider fields are unknown (--), never sample values");

            /* Basic-info skeleton: unified provider + formatters shared by
             * shooting HUD and playback info layer. Unknown/out-of-range
             * is "--", known values format exactly. */
            {
                lantern_hud_info_t info;
                char b[64];
                kern_hud_info_provider(&info);
                kern_hud_info_provider(NULL);   /* no-op, not a crash */
                CHECK(info.mode == LHUD_MODE_UNKNOWN && info.af == LHUD_AF_UNKNOWN &&
                      info.battery_pct == LHUD_BATTERY_UNKNOWN &&
                      info.battery_bars == LHUD_BATT_UNKNOWN &&
                      info.shots == LHUD_SHOTS_UNKNOWN &&
                      info.detect == LHUD_DETECT_UNKNOWN,
                      "HUD info: unlocated provider fields are all unknown");
                kern_hud_info_format_mode(LHUD_MODE_M, b, sizeof(b));
                bool fmt = !strcmp(b, "M");
                kern_hud_info_format_mode(LHUD_MODE_AUTO, b, sizeof(b));
                fmt = fmt && !strcmp(b, "iA");   /* stock wording, not AUTO */
                kern_hud_info_format_mode(99U, b, sizeof(b));
                fmt = fmt && !strcmp(b, "--");
                kern_hud_info_format_af(LHUD_AF_C, b, sizeof(b));
                fmt = fmt && !strcmp(b, "AFC");   /* stock wording, no hyphen */
                kern_hud_info_format_af(LHUD_AF_S, b, sizeof(b));
                fmt = fmt && !strcmp(b, "AFS");
                kern_hud_info_format_af(LHUD_AF_A, b, sizeof(b));
                fmt = fmt && !strcmp(b, "AFA");
                kern_hud_info_format_af(LHUD_AF_MF, b, sizeof(b));
                fmt = fmt && !strcmp(b, "MF");
                kern_hud_info_format_af(99U, b, sizeof(b));
                fmt = fmt && !strcmp(b, "--");
                kern_hud_info_format_battery(80U, b, sizeof(b));
                fmt = fmt && !strcmp(b, "80%");
                kern_hud_info_format_battery(101U, b, sizeof(b));
                fmt = fmt && !strcmp(b, "--%");
                kern_hud_info_format_shots(3999U, b, sizeof(b));
                fmt = fmt && !strcmp(b, "3999");
                kern_hud_info_format_shots(LHUD_SHOTS_UNKNOWN, b, sizeof(b));
                fmt = fmt && !strcmp(b, "--");
                kern_hud_info_format_detect(LHUD_DETECT_HUMAN, b, sizeof(b));
                fmt = fmt && !strcmp(b, "HUMAN");
                kern_hud_info_format_detect(99U, b, sizeof(b));
                fmt = fmt && !strcmp(b, "--");
                CHECK(fmt, "HUD info: known values format, unknown/out-of-range is --");
                info.mode = LHUD_MODE_A; info.af = LHUD_AF_S;
                info.battery_pct = 55U; info.shots = 123U;
                info.detect = LHUD_DETECT_ANIMAL;
                kern_live_hud_playback_info_line(&info, b, sizeof(b));
                bool pb = !strcmp(b, "A  AFS  55%  [123]  ANIMAL");
                kern_live_hud_playback_info_line(NULL, b, sizeof(b));
                pb = pb && !strcmp(b, "--  --  --%  [--]  --");
                CHECK(pb, "HUD info: playback line shares the shooting model");

                /* Battery bars reserved states: manual 5 bars + red blink,
                 * unknown empty gray and never blinks, 1 bar amber, red
                 * only for red blink; no percentage reversed from bars. */
                bool batt = kern_live_hud_battery_segments(LHUD_BATT_UNKNOWN) == 0U &&
                            kern_live_hud_battery_segments(LHUD_BATT_1) == 1U &&
                            kern_live_hud_battery_segments(LHUD_BATT_5) == 5U &&
                            kern_live_hud_battery_segments(LHUD_BATT_RED_BLINK) == 1U &&
                            kern_live_hud_battery_segments(99U) == 0U &&
                            kern_live_hud_battery_color(LHUD_BATT_UNKNOWN, 1U) == LCOL_LTGRAY &&
                            kern_live_hud_battery_color(LHUD_BATT_1, 0U) == LCOL_YELLOW &&
                            kern_live_hud_battery_color(LHUD_BATT_3, 0U) == LCOL_WHITE &&
                            kern_live_hud_battery_color(LHUD_BATT_RED_BLINK, 1U) == LCOL_RED &&
                            kern_live_hud_battery_color(LHUD_BATT_RED_BLINK, 0U) == LCOL_DIM_GRAY &&
                            kern_live_hud_battery_blink_on(0U) &&
                            !kern_live_hud_battery_blink_on(500U) &&
                            kern_live_hud_battery_blink_on(1000U) &&
                            LHUD_DETECT_SLOT_W == 63;
                CHECK(batt, "HUD battery: 5-bar/red-blink reserved states, unknown gray");
            }

            /* Page FSM: eight states, manual event caliber (control dial
             * zoom/thumbnail, front/rear dial flip, DISP 3-step cycle
             * unknown until calibrated), inferred items yield. */
            {
                kern_page_fsm_reset();
                kern_page_fsm_set_disp_cycle(3);
                bool fsm = kern_page_fsm_state() == LPAGE_SHOOTING &&
                           kern_page_fsm_self_draw();
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_PULLDOWN_OPEN) == LPAGE_DROPDOWN;
                fsm = fsm && kern_page_fsm_event(99U) == LPAGE_DROPDOWN;
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_SHUTTER_HALF) == LPAGE_SHOOTING;
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_MENU) == LPAGE_STOCK_MENU &&
                      !kern_page_fsm_self_draw();
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_MENU_CLOSE) == LPAGE_SHOOTING;
                /* Playback entry: DISP level unknown, default yield; DISP
                 * presses counted but phase unknown, never claims no-info. */
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_PLAY) == LPAGE_PB_STOCK_INFO &&
                      !kern_page_fsm_self_draw() &&
                      kern_page_fsm_disp_level() == LPAGE_DISP_UNKNOWN;
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_DISP) == LPAGE_PB_STOCK_INFO &&
                      kern_page_fsm_event(LPAGE_EV_DISP) == LPAGE_PB_STOCK_INFO &&
                      !kern_page_fsm_self_draw();
                /* Calibrated at info: DISP cycles info->detail->no-info->info. */
                kern_page_fsm_calibrate_disp(LPAGE_DISP_INFO);
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_DISP) == LPAGE_PB_STOCK_INFO &&
                      kern_page_fsm_disp_level() == LPAGE_DISP_DETAIL;
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_DISP) == LPAGE_PB_NOINFO &&
                      kern_page_fsm_self_draw() &&
                      kern_page_fsm_disp_level() == LPAGE_DISP_NOINFO;
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_DISP) == LPAGE_PB_STOCK_INFO &&
                      kern_page_fsm_disp_level() == LPAGE_DISP_INFO;
                /* Highlight enabled: 4-step cycle inserts highlight level. */
                kern_page_fsm_set_disp_cycle(4);
                kern_page_fsm_calibrate_disp(LPAGE_DISP_NOINFO);
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_DISP) == LPAGE_PB_STOCK_INFO &&
                      kern_page_fsm_disp_level() == LPAGE_DISP_HIGHLIGHT;
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_DISP) == LPAGE_PB_STOCK_INFO &&
                      kern_page_fsm_disp_level() == LPAGE_DISP_INFO;
                kern_page_fsm_set_disp_cycle(3);
                kern_page_fsm_calibrate_disp(LPAGE_DISP_NOINFO);
                /* Control dial right: zoom 2x..16x capped; front/rear dial
                 * flips while zoomed, never exits zoom. */
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_RIGHT) == LPAGE_PB_ZOOM &&
                      kern_page_fsm_zoom_level() == 1 && !kern_page_fsm_self_draw();
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_FLIP_NEXT) == LPAGE_PB_ZOOM &&
                      kern_page_fsm_event(LPAGE_EV_FLIP_PREV) == LPAGE_PB_ZOOM &&
                      kern_page_fsm_zoom_level() == 1;
                kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_RIGHT);
                kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_RIGHT);
                kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_RIGHT);
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_RIGHT) == LPAGE_PB_ZOOM &&
                      kern_page_fsm_zoom_level() == 4;
                /* Left steps back down, out to calibrated no-info base,
                 * on into thumbnails 12/30/calendar capped. */
                kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_LEFT);
                kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_LEFT);
                kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_LEFT);
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_LEFT) == LPAGE_PB_NOINFO &&
                      kern_page_fsm_zoom_level() == 0 && kern_page_fsm_self_draw();
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_LEFT) == LPAGE_PB_THUMB &&
                      kern_page_fsm_thumb_level() == 1;
                kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_LEFT);
                kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_LEFT);
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_LEFT) == LPAGE_PB_THUMB &&
                      kern_page_fsm_thumb_level() == 3;
                /* Right steps thumbnails back out to base. */
                kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_RIGHT);
                kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_RIGHT);
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_CTRL_DIAL_RIGHT) == LPAGE_PB_NOINFO &&
                      kern_page_fsm_thumb_level() == 0;
                /* Delete: DISP executes multi-select delete, yields after. */
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_DELETE) == LPAGE_PB_DELETE;
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_DISP) == LPAGE_PB_STOCK_INFO &&
                      !kern_page_fsm_self_draw();
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_DELETE) == LPAGE_PB_DELETE &&
                      kern_page_fsm_event(LPAGE_EV_CANCEL) == LPAGE_PB_STOCK_INFO;
                /* Inferred: PLAY may switch card, REC unknown: yield, stay. */
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_PLAY) == LPAGE_PB_STOCK_INFO;
                kern_page_fsm_calibrate_disp(LPAGE_DISP_NOINFO);
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_REC) == LPAGE_PB_STOCK_INFO &&
                      !kern_page_fsm_self_draw();
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_UNCERTAIN) == LPAGE_PB_STOCK_INFO;
                fsm = fsm && kern_page_fsm_event(LPAGE_EV_SHUTTER_HALF) == LPAGE_SHOOTING &&
                      kern_page_fsm_disp_level() == LPAGE_DISP_UNKNOWN;
                fsm = fsm && !strcmp(kern_page_fsm_state_name(LPAGE_PB_NOINFO), "pb-noinfo") &&
                      !strcmp(kern_page_fsm_event_name(LPAGE_EV_CTRL_DIAL_RIGHT),
                              "ctrl-dial-right") &&
                      !strcmp(kern_page_fsm_event_name(99U), "?");
                kern_page_fsm_reset();
                CHECK(fsm, "Page FSM: manual dial/DISP caliber, inferred yields");
            }

            /* Shadow label P2 (spec 2026-12-19): dynamic per-field text,
             * amber shadow values / white formal / gray --, label band
             * y=70..93 clear of the REC capsule (bottom edge 62). */
            {
                lantern_live_hud_state_t ss;
                char lb[64];
                memset(&ss, 0, sizeof(ss));
                kern_live_hud_set_lang(1);
                kern_live_hud_shadow_label(&ss, lb, sizeof(lb));
                bool lab = lb[0] == '\0';
                ss.aperture_shadow = 1U;
                kern_live_hud_shadow_label(&ss, lb, sizeof(lb));
                lab = lab && !strcmp(lb, "光圈影子·未验证");
                ss.aperture_shadow = 0U; ss.shutter_shadow = 1U; ss.iso_shadow = 1U;
                kern_live_hud_shadow_label(&ss, lb, sizeof(lb));
                lab = lab && !strcmp(lb, "快门/ISO影子·未验证");
                ss.aperture_shadow = 1U;
                kern_live_hud_shadow_label(&ss, lb, sizeof(lb));
                lab = lab && !strcmp(lb, "快门/光圈/ISO影子·未验证");
                kern_live_hud_set_lang(0);
                kern_live_hud_shadow_label(&ss, lb, sizeof(lb));
                lab = lab && !strcmp(lb, "Shutter/Aperture/ISO shadow - unverified");
                CHECK(lab, "Shadow label: dynamic text names only present fields");
                CHECK(kern_live_hud_shadow_value_color(1U, "f/2.8") == LCOL_YELLOW &&
                      kern_live_hud_shadow_value_color(0U, "f/2.8") == LCOL_WHITE &&
                      kern_live_hud_shadow_value_color(1U, "--") == LCOL_LTGRAY &&
                      kern_live_hud_shadow_value_color(0U, "---") == LCOL_LTGRAY,
                      "Shadow label: amber shadow, white formal, gray --");
                /* Detect kind labels localise with the expanded subset. */
                kern_live_hud_set_lang(1);
                char db[16];
                kern_hud_info_format_detect(LHUD_DETECT_HUMAN, db, sizeof(db));
                bool det = !strcmp(db, "人");
                kern_hud_info_format_detect(LHUD_DETECT_ANIMAL, db, sizeof(db));
                det = det && !strcmp(db, "动物");
                kern_hud_info_format_detect(LHUD_DETECT_CAR, db, sizeof(db));
                det = det && !strcmp(db, "汽车");
                kern_hud_info_format_detect(LHUD_DETECT_MOTORCYCLE, db, sizeof(db));
                det = det && !strcmp(db, "摩托车");
                kern_hud_info_format_detect(LHUD_DETECT_TRAIN, db, sizeof(db));
                det = det && !strcmp(db, "火车");
                kern_hud_info_format_detect(LHUD_DETECT_PLANE, db, sizeof(db));
                det = det && !strcmp(db, "飞机");
                kern_hud_info_format_detect(LHUD_DETECT_NONE, db, sizeof(db));
                det = det && !strcmp(db, "无");
                kern_hud_info_format_detect(LHUD_DETECT_UNKNOWN, db, sizeof(db));
                det = det && !strcmp(db, "--");
                kern_hud_info_format_detect(LHUD_DETECT_COUNT, db, sizeof(db));
                det = det && !strcmp(db, "--");
                CHECK(det, "HUD info: manual six detect kinds in Chinese, unknown stays --");
                kern_live_hud_set_lang(0);
                kern_hud_info_format_detect(LHUD_DETECT_HUMAN, db, sizeof(db));
                bool det_en = !strcmp(db, "HUMAN");
                kern_hud_info_format_detect(LHUD_DETECT_ANIMAL, db, sizeof(db));
                det_en = det_en && !strcmp(db, "ANIMAL");
                kern_hud_info_format_detect(LHUD_DETECT_CAR, db, sizeof(db));
                det_en = det_en && !strcmp(db, "CAR");
                kern_hud_info_format_detect(LHUD_DETECT_MOTORCYCLE, db, sizeof(db));
                det_en = det_en && !strcmp(db, "MOTORCYCLE");
                kern_hud_info_format_detect(LHUD_DETECT_TRAIN, db, sizeof(db));
                det_en = det_en && !strcmp(db, "TRAIN");
                kern_hud_info_format_detect(LHUD_DETECT_PLANE, db, sizeof(db));
                det_en = det_en && !strcmp(db, "PLANE");
                kern_hud_info_format_detect(LHUD_DETECT_NONE, db, sizeof(db));
                det_en = det_en && !strcmp(db, "NONE");
                kern_hud_info_format_detect(LHUD_DETECT_UNKNOWN, db, sizeof(db));
                det_en = det_en && !strcmp(db, "--");
                kern_live_hud_set_lang(-1);
                CHECK(det_en, "HUD info: manual six detect kinds in English, unknown stays --");
                /* Batch 2: no CLUT label pixels; rendering any legacy
                 * theme value leaves the CLUT buffer transparent and
                 * the LBUI plane owns the frame. */
                memset(&ss, 0, sizeof(ss));
                strcpy(ss.mode, "M"); strcpy(ss.lens, "f/2.8");
                strcpy(ss.shutter, "1/60"); strcpy(ss.iso, "400");
                strcpy(ss.wb, "AWB"); strcpy(ss.focus, "AFC");
                strcpy(ss.style, "STD"); strcpy(ss.shots, "3999");
                strcpy(ss.remaining, "4m43s"); strcpy(ss.detect, "--");
                ss.battery_pct = 80U; ss.card_present = 1U;
                ss.recording = 1U; ss.rec_ms = 61000U;
                ss.shutter_shadow = ss.aperture_shadow = ss.iso_shadow = 1U;
                bool band = true;
                for (int t = 0; t < 3; t++) {
                    kern_live_hud_set_theme(t);
                    kern_live_hud_set_state(&ss);
                    kern_live_hud_render();
                    band = band && kern_live_hud_theme() == LHUD_THEME_REF &&
                           count_nonblack_pixels(kern_disp_get_backbuf()) == 0;
                }
                kern_live_hud_set_state(NULL);
                kern_live_hud_set_theme(0);
                CHECK(band, "Shadow label: CLUT route gone, buffer transparent (batch 2)");

                /* Legacy theme values are placeholders: theme stays
                 * reference; battery red-blink state model unchanged
                 * (pixels are LBUI sprites now). */
                strcpy(ss.detect, "--");
                ss.battery_pct = 0xFFU;
                ss.battery_bars = LHUD_BATT_RED_BLINK;
                ss.battery_blink_on = 1U;
                ss.recording = 0U;
                ss.shutter_shadow = ss.aperture_shadow = ss.iso_shadow = 0U;
                bool slot = true;
                for (int t = 1; t < 3; t++) {
                    kern_live_hud_set_theme(t);
                    slot = slot && kern_live_hud_theme() == LHUD_THEME_REF;
                }
                kern_live_hud_set_theme(0);
                kern_live_hud_set_state(&ss);
                kern_live_hud_render();
                slot = slot && kern_live_hud_battery_color(LHUD_BATT_RED_BLINK, 1U) == LCOL_RED &&
                       kern_live_hud_battery_color(LHUD_BATT_RED_BLINK, 0U) == LCOL_DIM_GRAY &&
                       count_nonblack_pixels(kern_disp_get_backbuf()) == 0;
                kern_live_hud_set_state(NULL);
                kern_live_hud_set_theme(0);
                CHECK(slot, "Legacy theme placeholder + battery red-blink model (LBUI pixels)");

                /* Exposure scale: comp/MM mutual exclusion, 1/3 formatting,
                 * +/-3 overflow cap, unknown frame with gray -- and no
                 * marker (never a fake 0). */
                {
                    lantern_hud_info_t ei;
                    char eb[16];
                    int16_t th = 99;
                    kern_hud_info_provider(&ei);
                    bool evm = kern_hud_info_ev_scale_kind(&ei) == LHUD_EV_UNKNOWN &&
                               !kern_hud_info_ev_scale_value(&ei, &th);
                    kern_hud_info_format_ev_scale(&ei, eb, sizeof(eb));
                    evm = evm && !strcmp(eb, "--");
                    ei.mode = LHUD_MODE_A;
                    ei.ev_comp_valid = 1U; ei.ev_comp_thirds = 2;
                    ei.mm_valid = 1U; ei.mm_thirds = -7;
                    evm = evm && kern_hud_info_ev_scale_kind(&ei) == LHUD_EV_COMP &&
                          kern_hud_info_ev_scale_value(&ei, &th) && th == 2;
                    kern_hud_info_format_ev_scale(&ei, eb, sizeof(eb));
                    evm = evm && !strcmp(eb, "+0.7");
                    ei.ev_comp_thirds = -4;
                    kern_hud_info_format_ev_scale(&ei, eb, sizeof(eb));
                    evm = evm && !strcmp(eb, "-1.3");
                    ei.ev_comp_thirds = 0;
                    kern_hud_info_format_ev_scale(&ei, eb, sizeof(eb));
                    evm = evm && !strcmp(eb, "0.0");
                    ei.ev_comp_thirds = 15;   /* +5 EV stills limit */
                    kern_hud_info_format_ev_scale(&ei, eb, sizeof(eb));
                    evm = evm && !strcmp(eb, "+5.0");
                    ei.ev_comp_thirds = 16;   /* beyond manual range: invalid */
                    evm = evm && !kern_hud_info_ev_scale_value(&ei, &th);
                    ei.ev_comp_medium = LHUD_EV_MEDIUM_VIDEO;
                    ei.ev_comp_thirds = 12;   /* +4 EV: video cap is +/-3 */
                    evm = evm && !kern_hud_info_ev_scale_value(&ei, &th);
                    ei.ev_comp_thirds = 9;
                    evm = evm && kern_hud_info_ev_scale_value(&ei, &th) && th == 9;
                    ei.ev_comp_medium = LHUD_EV_MEDIUM_STILLS;
                    ei.ev_comp_thirds = 12;   /* stills cap +/-5: valid */
                    evm = evm && kern_hud_info_ev_scale_value(&ei, &th) && th == 12;
                    ei.ev_comp_thirds = 15;   /* stills +5.0 boundary: valid */
                    evm = evm && kern_hud_info_ev_scale_value(&ei, &th) && th == 15;
                    kern_hud_info_format_ev_scale(&ei, eb, sizeof(eb));
                    evm = evm && !strcmp(eb, "+5.0");
                    ei.ev_comp_thirds = -15;  /* stills -5.0 boundary: valid */
                    evm = evm && kern_hud_info_ev_scale_value(&ei, &th) && th == -15;
                    kern_hud_info_format_ev_scale(&ei, eb, sizeof(eb));
                    evm = evm && !strcmp(eb, "-5.0");
                    ei.ev_comp_thirds = -16;  /* beyond stills -5: invalid */
                    evm = evm && !kern_hud_info_ev_scale_value(&ei, &th);
                    kern_hud_info_format_ev_scale(&ei, eb, sizeof(eb));
                    evm = evm && !strcmp(eb, "--");
                    ei.ev_comp_medium = LHUD_EV_MEDIUM_VIDEO;
                    ei.ev_comp_thirds = -9;   /* video -3.0 boundary: valid */
                    evm = evm && kern_hud_info_ev_scale_value(&ei, &th) && th == -9;
                    ei.ev_comp_thirds = -10;  /* one step past video cap */
                    evm = evm && !kern_hud_info_ev_scale_value(&ei, &th);
                    ei.ev_comp_medium = LHUD_EV_MEDIUM_UNKNOWN;
                    ei.ev_comp_thirds = 16;
                    kern_hud_info_format_ev_scale(&ei, eb, sizeof(eb));
                    evm = evm && !strcmp(eb, "--");
                    ei.mode = LHUD_MODE_M;
                    ei.iso_auto_state = LHUD_ISO_MANUAL;
                    evm = evm && kern_hud_info_ev_scale_kind(&ei) == LHUD_EV_MM &&
                          kern_hud_info_ev_scale_value(&ei, &th) && th == -7;
                    kern_hud_info_format_ev_scale(&ei, eb, sizeof(eb));
                    evm = evm && !strcmp(eb, "MM-2.3");
                    ei.iso_auto_state = LHUD_ISO_AUTO;   /* M+auto: comp, not MM */
                    ei.ev_comp_thirds = 1;
                    evm = evm && kern_hud_info_ev_scale_kind(&ei) == LHUD_EV_COMP;
                    kern_hud_info_format_ev_scale(&ei, eb, sizeof(eb));
                    evm = evm && !strcmp(eb, "+0.3");
                    ei.iso_auto_state = LHUD_ISO_AUTO_UNKNOWN;
                    evm = evm && kern_hud_info_ev_scale_kind(&ei) == LHUD_EV_UNKNOWN;
                    kern_hud_info_format_ev_scale(&ei, eb, sizeof(eb));
                    evm = evm && !strcmp(eb, "--");
                    ei.mode = LHUD_MODE_P;
                    ei.iso_auto_state = LHUD_ISO_MANUAL;
                    evm = evm && kern_hud_info_ev_scale_kind(&ei) == LHUD_EV_COMP;
                    ei.mode = LHUD_MODE_AUTO;
                    evm = evm && kern_hud_info_ev_scale_kind(&ei) == LHUD_EV_UNKNOWN;
                    bool ovf = false;
                    evm = evm && kern_live_hud_ev_scale_clamp_thirds(12, &ovf) == 9 && ovf;
                    evm = evm && kern_live_hud_ev_scale_clamp_thirds(-12, &ovf) == -9 && ovf;
                    evm = evm && kern_live_hud_ev_scale_clamp_thirds(9, &ovf) == 9 && !ovf;
                    evm = evm && kern_live_hud_ev_scale_clamp_thirds(-9, &ovf) == -9 && !ovf;
                    evm = evm && kern_live_hud_ev_scale_clamp_thirds(10, &ovf) == 9 && ovf;
                    evm = evm && kern_live_hud_ev_scale_clamp_thirds(-10, &ovf) == -9 && ovf;
                    evm = evm && kern_live_hud_ev_scale_color(false, 0) == LCOL_LTGRAY &&
                          kern_live_hud_ev_scale_color(true, 0) == LCOL_WHITE &&
                          kern_live_hud_ev_scale_color(true, 2) == LCOL_YELLOW;
                    CHECK(evm, "EV scale: comp/MM exclusive, 1/3 format, overflow cap, unknown --");

                    /* Batch 2: arc pixels are LBUI sprites (unknown =
                     * no pointer, covered by LBUI dumps); here the
                     * text/clamp model at the endpoints. */
                    memset(&ss, 0, sizeof(ss));
                    ss.ev_kind = LHUD_EV_COMP;
                    ss.ev_valid = 1U;
                    ss.ev_comp_medium = LHUD_EV_MEDIUM_STILLS;
                    ss.ev_thirds = 15;
                    kern_live_hud_ev_scale_text(&ss, eb, sizeof(eb));
                    bool evp = !strcmp(eb, "+5.0");
                    ss.ev_thirds = -15;
                    kern_live_hud_ev_scale_text(&ss, eb, sizeof(eb));
                    evp = evp && !strcmp(eb, "-5.0");
                    ss.ev_thirds = 15;
                    ss.ev_comp_medium = LHUD_EV_MEDIUM_VIDEO;
                    kern_live_hud_ev_scale_text(&ss, eb, sizeof(eb));
                    evp = evp && !strcmp(eb, "--");   /* +5 beyond video cap */
                    ss.ev_comp_medium = LHUD_EV_MEDIUM_STILLS;
                    ss.ev_kind = LHUD_EV_MM;
                    ss.ev_thirds = 2;
                    kern_live_hud_ev_scale_text(&ss, eb, sizeof(eb));
                    evp = evp && !strcmp(eb, "MM+0.7");
                    kern_live_hud_set_state(NULL);
                    CHECK(evp, "EV scale endpoints: +5/-5 stills, video cap --, MM text");
                }
            }

            bool bad_theme_ref = true;
            for (int t = -1; t < 100; t += (t < 2 ? 1 : 97)) {
                kern_live_hud_set_theme(t);   /* -1, 0, 1, 2, 99 */
                bad_theme_ref = bad_theme_ref &&
                                kern_live_hud_theme() == LHUD_THEME_REF;
            }
            CHECK(bad_theme_ref,
                  "Live HUD QA: legacy/invalid theme ids stay reference (placeholder)");

            /* Closed-state consume matrix: only Q/DISP (bank 0) are eaten;
             * every direction, SET, PLAY, shutter, joystick and AF-ON
             * still reach the camera. */
            uint32_t keep0 = kern_input_host_keep_bank(0, 0, 0, 0);
            uint32_t keep2 = kern_input_host_keep_bank(2, 0, 0, 0);
            CHECK((keep0 & 0x2040U) == 0U && (keep0 & 0x033FU) == 0x033FU &&
                  (keep2 & 0x40001FU) == 0x40001FU,
                  "Live HUD QA: closed consume matrix eats only Q/DISP, directions pass");
            tap_btn(LBTN_Q);
            keep0 = kern_input_host_keep_bank(0, 0, 0, 0);
            keep2 = kern_input_host_keep_bank(2, 0, 0, 0);
            CHECK((keep0 & 0x207FU) == 0U && (keep0 & 0x0300U) == 0x0300U &&
                  (keep2 & 0x1FU) == 0U && (keep2 & 0x400000U) != 0U,
                  "Live HUD QA: open consume matrix eats nav/SET/PLAY/DISP/Q/joy, shutter+AF-ON pass");
            tap_btn(LBTN_DISP);   /* DISP while open: pure stock, persistent */
            CHECK(!kern_live_hud_control_open() && kern_live_hud_stock_shown() &&
                  !kern_disp_plane_active(),
                  "DISP two-state: DISP while open goes pure stock, centre closed");
            keep0 = kern_input_host_keep_bank(0, 0, 0, 0);
            keep2 = kern_input_host_keep_bank(2, 0, 0, 0);
            CHECK((keep0 & 0x40U) == 0U && (keep0 & 0x203FU) == 0x203FU &&
                  (keep2 & 0x40001FU) == 0x40001FU,
                  "DISP two-state: pure stock consumes only DISP, Q/directions pass");

            /* Stock常显 survives well past the old 5 s peek and rapid toggling. */
            host_hal_advance_ms(6000);
            kern_step_once();
            CHECK(kern_live_hud_stock_shown() && !kern_disp_plane_active(),
                  "DISP two-state: stock still shown after 6 s, no expiry");
            tap_btn(LBTN_DISP);
            CHECK(!kern_live_hud_stock_shown() && kern_disp_plane_active(),
                  "DISP two-state: DISP returns to new UI with plane");
            for (int i = 0; i < 20; i++) tap_btn(LBTN_DISP);
            CHECK(kern_live_hud_active() && !kern_live_hud_stock_shown() &&
                  !kern_live_hud_control_open() && kern_disp_plane_active(),
                  "DISP two-state: 20 rapid DISP toggles end on new UI, HUD active");

            /* Legacy theme values must not strand selection in a deleted
             * menu: opening still lands on the reference control centre
             * and navigation follows reference rules. */
            kern_live_hud_set_theme(1);
            tap_btn(LBTN_Q);                  /* reference CC, page 0, sel 0 */
            bool legacy_nav = kern_live_hud_theme() == LHUD_THEME_REF &&
                              kern_live_hud_control_open() &&
                              kern_live_hud_page() == 0U &&
                              kern_live_hud_selection() == 0U;
            tap_btn(LBTN_DOWN);
            legacy_nav = legacy_nav && kern_live_hud_selection() == 3U;
            kern_live_hud_set_theme(2);       /* placeholder mid-menu */
            tap_btn(LBTN_PLAY);               /* PLAY flips page */
            legacy_nav = legacy_nav && kern_live_hud_theme() == LHUD_THEME_REF &&
                         kern_live_hud_page() == 1U &&
                         kern_live_hud_selection() == 0U;
            tap_btn(LBTN_PLAY);
            tap_btn(LBTN_Q);
            CHECK(legacy_nav && !kern_live_hud_control_open(),
                  "Live HUD QA: legacy theme values open reference CC, selection not stranded");
            kern_live_hud_set_theme(0);

            /* Empty and extreme injected states render for every legacy
             * theme value (placeholder reference) without
             * crashing or drawing outside the frame (pixel count stays sane). */
            lantern_live_hud_state_t xs;
            memset(&xs, 0, sizeof(xs));
            xs.battery_pct = 0xFFU;
            xs.card_present = 2U;
            kern_live_hud_set_state(&xs);
            bool empty_ok = true;
            for (int t = 0; t < 3; t++) {
                kern_live_hud_set_theme(t);
                kern_live_hud_render();
                int n = count_nonblack_pixels(kern_disp_get_backbuf());
                empty_ok = empty_ok && n == 0;
                tap_btn(LBTN_Q);
                kern_live_hud_render();
                n = count_nonblack_pixels(kern_disp_get_backbuf());
                empty_ok = empty_ok && n == 0;
                tap_btn(LBTN_Q);
            }
            CHECK(empty_ok, "Live HUD QA: empty/unknown state renders for legacy theme values");

            memset(&xs, 'W', sizeof(xs));
            xs.mode[sizeof(xs.mode) - 1] = '\0';
            xs.lens[sizeof(xs.lens) - 1] = '\0';
            xs.shutter[sizeof(xs.shutter) - 1] = '\0';
            xs.iso[sizeof(xs.iso) - 1] = '\0';
            xs.wb[sizeof(xs.wb) - 1] = '\0';
            xs.focus[sizeof(xs.focus) - 1] = '\0';
            xs.detect[sizeof(xs.detect) - 1] = '\0';
            xs.style[sizeof(xs.style) - 1] = '\0';
            xs.shots[sizeof(xs.shots) - 1] = '\0';
            xs.remaining[sizeof(xs.remaining) - 1] = '\0';
            xs.ev_x10 = 32767;
            xs.ev_valid = 1U;
            xs.iso_auto = 1U;
            xs.battery_pct = 101U;      /* out of range: treated as unknown */
            xs.card_present = 7U;       /* out of range: must not read as ready */
            xs.recording = 1U;
            xs.rec_ms = 0xFFFFFFFFU;
            kern_live_hud_set_state(&xs);
            bool extreme_ok = true;
            for (int t = 0; t < 3; t++) {
                kern_live_hud_set_theme(t);
                kern_live_hud_render();
                int n = count_nonblack_pixels(kern_disp_get_backbuf());
                extreme_ok = extreme_ok && n == 0;
                tap_btn(LBTN_Q);
                if (t == 0) { tap_btn(LBTN_PLAY); tap_btn(LBTN_PLAY); } /* page flip, wrap */
                kern_live_hud_render();
                tap_btn(LBTN_Q);
            }
            xs.ev_x10 = -32768;
            xs.battery_pct = 0U;
            xs.card_present = 0U;
            kern_live_hud_set_theme(0);
            kern_live_hud_render();
            CHECK(extreme_ok, "Live HUD QA: extreme state values render for legacy theme values");
            kern_live_hud_set_state(NULL);
            kern_live_hud_set_theme(0);

            /* Shutter/REC matrix (yun 2026-12-18: stock logic). Half and
             * full press share one OR-ed edge (bank0 0x300), so the menu
             * must already be closed at half-press; release never reopens;
             * the keys themselves are never consumed. */
            tap_btn(LBTN_Q);
            kern_input_inject(LBTN_SHUTTER, true);    /* half-press */
            kern_step_once();
            bool half_closes = !kern_live_hud_control_open();
            kern_input_inject(LBTN_SHUTTER, true);    /* full press, no new edge */
            kern_step_once();
            half_closes = half_closes && !kern_live_hud_control_open() &&
                          (kern_input_host_keep_bank(0, 0x300U, 0, 0) & 0x300U) == 0x300U;
            kern_input_inject(LBTN_SHUTTER, false);   /* release edge */
            kern_step_once();
            CHECK(half_closes && !kern_live_hud_control_open(),
                  "Live HUD QA: half-press closes menu, full press passes, release does not reopen");

            /* Half held -> Q -> full: Q ignored, no blind shot behind menu. */
            kern_input_inject(LBTN_SHUTTER, true);
            kern_step_once();
            tap_btn(LBTN_Q);
            bool no_blind = !kern_live_hud_control_open();
            kern_input_inject(LBTN_SHUTTER, false);
            kern_step_once();
            tap_btn(LBTN_Q);
            CHECK(no_blind && kern_live_hud_control_open(),
                  "Live HUD QA: half-held Q ignored (no blind shot), opens after release");
            tap_btn(LBTN_Q);

            /* REC start closes, REC stop (second press) closes again,
             * rapid shutter presses never reopen or kill the HUD. */
            tap_btn(LBTN_Q);
            tap_btn(LBTN_REC);
            bool rec_ok = !kern_live_hud_control_open();
            tap_btn(LBTN_Q);
            tap_btn(LBTN_REC);
            rec_ok = rec_ok && !kern_live_hud_control_open();
            for (int i = 0; i < 5; i++) tap_btn(LBTN_SHUTTER);
            CHECK(rec_ok && !kern_live_hud_control_open() && kern_live_hud_active(),
                  "Live HUD QA: REC start/stop close menu, rapid shutter stays on shooting screen");

            /* Stock + REC: recording on stock, stock常显不结束. */
            tap_btn(LBTN_DISP);
            bool stock_rec = kern_live_hud_stock_shown();
            tap_btn(LBTN_REC);
            CHECK(stock_rec && kern_live_hud_stock_shown() &&
                  !kern_live_hud_control_open(),
                  "DISP two-state: REC on pure stock keeps stock常显");
            tap_btn(LBTN_DISP);
            CHECK(!kern_live_hud_stock_shown() && kern_disp_plane_active(),
                  "DISP two-state: DISP after REC returns new UI");
        }
        /* P0 2026-12-18 (LBLOG0): stock menu votes slot 0 = 0x00. The plane
         * must yield at once (no vote repair, no flips), the HUD hands GR1
         * and every key back, and closing the menu restores the HUD. */
        {
            lantern_disp_plane_status_t ps0, ps1;
            kern_disp_plane_status(&ps0);
            kern_disp_plane_host_stock_block(true);
            kern_osal_osal_kick();
            kern_step_once();
            kern_disp_plane_status(&ps1);
            CHECK(!kern_live_hud_active() && !kern_os_is_visible() &&
                  !kern_disp_plane_requested() && !kern_disp_plane_active() &&
                  ps1.stop_reason == LPLANE_WHY_STOCK_MENU &&
                  ps1.flips == ps0.flips && ps1.recasts == ps0.recasts,
                  "P0 slot0: stock menu block yields plane, no repair, no flips");
            CHECK(!kern_osal_is_gr1_hidden() &&
                  (kern_input_host_keep_bank(0, 0, 0, 0) & 0x2044U) == 0x2044U &&
                  fb[240 * S5II_PORT2_WIN_W + 360] == LCOL_TRANSP,
                  "P0 slot0: GR1 restored, consume released, transparent handoff");
            kern_osal_osal_kick();
            kern_step_once();
            kern_disp_plane_status(&ps1);
            CHECK(ps1.flips == ps0.flips && ps1.recasts == ps0.recasts &&
                  !kern_live_hud_active(),
                  "P0 slot0: still yielded while menu stays open, no fighting");
            kern_disp_plane_host_stock_block(false);
            kern_step_once();            /* debounce starts */
            host_hal_advance_ms(350);
            kern_step_once();            /* menu closed -> HUD returns */
            CHECK(kern_live_hud_active() && kern_disp_plane_active() &&
                  !kern_osal_is_gr1_hidden() &&
                  kern_disp_plane_slot19(0, S5II_DISP_VOTE_ALLOW_ALL) == 0xFCU,
                  "GR1 pass: HUD back, AF/detect GR1 on, GR0 off, GR2 HUD on (slot19=0xFC)");
        }

        /* P0 AF-ON release guard: the 500 ms hold fires the toggle, but the
         * mode switch waits for the release edge. */
        {
            lantern_settings_t tg = *kern_get_settings();
            tg.toggle_hotkey = LTOGGLE_AFON_HOLD;
            (void)kern_apply_settings(&tg);
            kern_input_flush();
            (void)kern_input_take_toggle();
            kern_input_host_banks(0, 0, 0x00400000U);   /* AF-ON down */
            host_hal_advance_ms(600);
            kern_step_once();
            CHECK(!kern_os_is_visible() && kern_live_hud_active() &&
                  kern_input_toggle_triggered(),
                  "P0 AF-ON: hold fired but no switch while still held");
            kern_input_host_banks(0, 0, 0);             /* release edge */
            kern_step_once();
            CHECK(kern_os_is_visible() && !kern_live_hud_active() &&
                  kern_input_get_suppress(),
                  "P0 AF-ON: release edge switches back to Lightbulb OS");
            kern_os_set_visible(false);                 /* back to HUD for below */
            CHECK(kern_live_hud_active() && kern_disp_plane_active(),
                  "P0 AF-ON: HUD re-enters cleanly after guarded toggle");
        }
        /* Enhanced in-camera log (yun 2026-12-18): KEY edges with hold/long,
         * PAGE transitions, PLANE vote/yield lines, all in LBLOG. */
        {
            /* Host bank packets timestamp edges at poll time, so drive the
             * long-press through inject + clock advance for a true hold. */
            kern_input_inject(LBTN_AFON, true);
            host_hal_advance_ms(600);
            kern_input_inject(LBTN_AFON, false);
            kern_input_log_drain();
            const char *lg = lantern_log_text();
            CHECK(strstr(lg, "KEY AFON down t=") && strstr(lg, "KEY AFON up t=") &&
                  strstr(lg, "long=1"),
                  "LOG: KEY AFON down/up with hold and long flag");
            CHECK(strstr(lg, "PAGE hud-enter") && strstr(lg, "PAGE menu-open"),
                  "LOG: PAGE hud-enter and menu-open transitions");
            CHECK(strstr(lg, "PLANE slot0=00 yield"),
                  "LOG: PLANE slot0 yield line");
            /* Throttle: draining again with no new edges adds no KEY lines. */
            uint32_t before = lantern_log_length();
            kern_input_log_drain();
            CHECK(lantern_log_length() == before,
                  "LOG: drain with no new edges is silent (throttled)");
            /* Touch/EV shadow log: default off, short-test on, read-only. */
            kern_input_host_shadow_msg(0x42U, 0x1234U, 0xAABBCCDD11223344ULL);
            kern_input_log_drain();
            CHECK(!strstr(lantern_log_text(), "SHADOW src=") &&
                  !kern_input_shadow_pulse_active(),
                  "SHADOW: silent while off (default), no pulse");
            kern_input_set_shadow(true);
            kern_input_host_shadow_msg(0x42U, 0x1234U, 0xAABBCCDD11223344ULL);
            kern_input_host_shadow_msg(0x42U, 0x1234U, 0xAABBCCDD11223344ULL);
            kern_input_host_shadow_msg(0x42U, 0x1234U, 0xAABBCCDD11223344ULL);
            kern_input_host_shadow_msg(0x42U, 0x1234U, 0xAABBCCDD11223344ULL); /* 4th: aggregated */
            kern_input_log_drain();
            CHECK(strstr(lantern_log_text(),
                         "SHADOW_NEW src=00000042 event=00001234 param=aabbccdd11223344"),
                  "SHADOW: non-k19 src/event/param recorded verbatim");
            CHECK(!strstr(lantern_log_text(), "SHADOW dropped="),
                  "SHADOW: merged summary not spammed per drain");
            /* 临时触摸脉冲（影子门控，定位后移除）：非按键事件记录后
             * 边框亮约 400 ms，只证明事件到达。 */
            CHECK(kern_input_shadow_pulse_active(),
                  "PULSE: non-key shadow event lights pulse (temporary)");
            kern_hud_lbui_draw(lcd_hud, LANTERN_DISP_PLANE_W);
            CHECK(lcd_hud[320 * LANTERN_DISP_PLANE_W + 8] == 0xFF42B6FFU &&
                  lcd_hud[72 * LANTERN_DISP_PLANE_W + 480] == 0xFF42B6FFU,
                  "PULSE: amber border + dot drawn over new UI");
            host_hal_advance_ms(401);
            kern_step_once();
            kern_hud_lbui_draw(lcd_hud, LANTERN_DISP_PLANE_W);
            CHECK(!kern_input_shadow_pulse_active() &&
                  lcd_hud[320 * LANTERN_DISP_PLANE_W + 8] == 0U,
                  "PULSE: expires after about 400 ms, border gone");
            host_hal_advance_ms(150);
            kern_input_host_shadow_msg(0x42U, 0x1234U, 0x55667788ULL);
            /* Unmapped bank0 bit (EV-key candidate): logged, never consumed. */
            uint32_t keep0 = kern_input_host_keep_bank(0, 0x00004000U, 0, 0);
            kern_input_poll_hw();
            kern_input_log_drain();
            CHECK(strstr(lantern_log_text(), "RAWKEY bank=0 bits=00004000"),
                  "SHADOW: unmapped bank bit logged for EV-key location");
            CHECK((keep0 & 0x00004000U) != 0U,
                  "SHADOW: unmapped bit passes through unconsumed");
            kern_input_host_banks(0, 0, 0);
            kern_input_poll_hw();
            kern_input_set_shadow(false);
            kern_input_log_drain();
            /* 影子过滤 7 用例：心跳聚合/param变化/新src/限频/
             * RAWKEY/指针采样/关闭零记录。 */
            {
                uint32_t log0 = lantern_log_length();
                kern_input_set_shadow(true);
                for (int i = 0; i < 1000; i++)
                    kern_input_host_shadow_msg(0x29U,
                        (i & 1) ? 0x0011f10bU : 0x0011f003U, 7U);
                host_hal_advance_ms(5000);
                kern_input_log_drain(); kern_input_log_drain();
                CHECK(!strstr(lantern_log_text() + log0, "SHADOW_SUM"),
                      "SHADOW FILTER 1a: no periodic summary while running");
                CHECK(!kern_input_shadow_pulse_active(),
                      "PULSE: heartbeat src idle does not light pulse");
                kern_input_set_shadow(false); kern_input_log_drain();
                const char *tail = lantern_log_text() + log0;
                int full = 0; const char *q = tail;
                while ((q = strstr(q, "SHADOW src=00000029")) != NULL) { full++; q++; }
                CHECK(full <= 6 &&
                      strstr(tail, "SHADOW_SUM src=00000029 event=0011f003 param=0000000000000007 count=500") &&
                      strstr(tail, "SHADOW_SUM src=00000029 event=0011f10b param=0000000000000007 count=500"),
                      "SHADOW FILTER 1: heartbeat aggregated, summary on close");

                log0 = lantern_log_length();
                kern_input_set_shadow(true);
                for (int i = 0; i < 50; i++)
                    kern_input_host_shadow_msg(0x51U, 0x99U, (uint64_t)i);
                kern_input_log_drain(); kern_input_log_drain(); kern_input_log_drain();
                tail = lantern_log_text() + log0; full = 0; q = tail;
                while ((q = strstr(q, "SHADOW src=00000051")) != NULL) { full++; q++; }
                q = tail;
                while ((q = strstr(q, "SHADOW_NEW src=00000051")) != NULL) { full++; q++; }
                CHECK(full == 50,
                      "SHADOW FILTER 2: param change never merged, 50 full");
                CHECK(strstr(tail, "SHADOW_NEW src=00000051"),
                      "SHADOW FILTER 3: new src/event marked SHADOW_NEW");
                kern_input_set_shadow(false); kern_input_log_drain();

                log0 = lantern_log_length();
                kern_input_set_shadow(true);
                for (int i = 0; i < 100; i++)
                    kern_input_host_shadow_msg(0x52U, 1U, 3U);
                host_hal_advance_ms(5000);
                kern_input_log_drain(); kern_input_log_drain();
                kern_input_set_shadow(false); kern_input_log_drain();
                tail = lantern_log_text() + log0; full = 0; q = tail;
                while ((q = strstr(q, "SHADOW src=00000052")) != NULL) { full++; q++; }
                q = tail;
                while ((q = strstr(q, "SHADOW_NEW src=00000052")) != NULL) { full++; q++; }
                CHECK(full == 3, "SHADOW FILTER 4a: same triple only 3 full");
                CHECK(strstr(tail, "SHADOW_SUM src=00000052 event=00000001 param=0000000000000003 count=100"),
                      "SHADOW FILTER 4b: summary count=100");
                CHECK(strstr(tail, "capped=1"),
                      "SHADOW FILTER 4c: summary capped flag");

                log0 = lantern_log_length();
                kern_input_set_shadow(true);
                kern_input_host_keep_bank(0, 0x00004000U, 0, 0);
                kern_input_poll_hw();
                kern_input_host_banks(0, 0, 0); kern_input_poll_hw();
                kern_input_host_keep_bank(0, 0x00004000U, 0, 0);
                kern_input_poll_hw();
                kern_input_host_banks(0, 0, 0); kern_input_poll_hw();
                kern_input_host_keep_bank(0, 0x00008000U, 0, 0);
                kern_input_poll_hw();
                kern_input_host_banks(0, 0, 0); kern_input_poll_hw();
                kern_input_set_shadow(false); kern_input_log_drain();
                tail = lantern_log_text() + log0;
                CHECK(strstr(tail, "RAWKEY bank=0 bits=00004000") &&
                      strstr(tail, "RAWKEY bank=0 bits=00008000") &&
                      strstr(tail, "RAWKEY_SUM bank=0 bits=00004000 count=4"),
                      "SHADOW FILTER 5: RAWKEY change full, repeat aggregated");

                log0 = lantern_log_length();
                uint8_t *pimg = (uint8_t *)mmap(NULL, 0x1000U,
                    PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                CHECK(pimg != MAP_FAILED, "SHADOW FILTER 6: ptr image mapped");
                if (pimg != MAP_FAILED) {
                    for (int i = 0; i < 32; i++) pimg[0x800 + i] = (uint8_t)i;
                    kern_inst_memsnap_set_test(NULL, 0, pimg,
                                               0x117D34000ULL, 0x1000U, 0);
                    kern_input_set_shadow(true);
                    kern_input_host_shadow_msg(0x53U, 1U, 0x117D34800ULL);
                    kern_input_host_shadow_msg(0x54U, 1U, 0x1234ULL);
                    kern_input_set_shadow(false); kern_input_log_drain();
                    tail = lantern_log_text() + log0;
                    CHECK(strstr(tail, "SHADOW_PTR src=00000053 event=00000001 at=0000000117d34800 bytes=000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f") &&
                          !strstr(tail, "SHADOW_PTR src=00000054"),
                          "SHADOW FILTER 6: RAM param 32B sampled, outside unread");
                    kern_inst_memsnap_set_test(NULL, 0, NULL, 0, 0, 0);
                    munmap(pimg, 0x1000U);
                }

                log0 = lantern_log_length();
                kern_input_host_shadow_msg(0x55U, 1U, 1U);
                uint32_t keep = kern_input_host_keep_bank(0, 0x00004000U, 0, 0);
                kern_input_poll_hw(); kern_input_log_drain();
                tail = lantern_log_text() + log0;
                CHECK(!strstr(tail, "00000055") &&
                      (keep & 0x00004000U) != 0U,
                      "SHADOW FILTER 7: off means zero record, keep unchanged");
                kern_input_host_banks(0, 0, 0); kern_input_poll_hw();
                kern_input_log_drain();
            }
        }
        kern_live_hud_set_state(NULL);
        kern_os_set_visible(true);
        CHECK(kern_os_is_visible() && !kern_live_hud_active(), "Live HUD: toggle returns to Lightbulb OS");
        hs = *kern_get_settings();
        hs.live_hud = 0U;
        hs.stable_display = 0U;
        (void)kern_apply_settings(&hs);
        kern_disp_plane_host_buffer(NULL);
        CHECK(!kern_disp_plane_requested(), "Live HUD: test restores plane-off defaults");
    }

    /* ======================================================================
     * STEP 1E: ABI, Missing-Service, Degraded & Late-Completion Gates
     * ====================================================================== */
    printf("\n--- Step 1E: ABI, Missing-Service, Degraded & Late-Completion ---\n");
    g_adhoc_starts = 0;
    CHECK(kern_launch_module_adhoc(&g_mod_older_v01, LANTERN_SVC_ALL_KNOWN) == 0 &&
          g_adhoc_starts == 1 &&
          g_adhoc_abi_seen_major == LANTERN_SVC_ABI_MAJOR &&
          g_adhoc_abi_seen_minor == LANTERN_SVC_ABI_MINOR &&
          g_adhoc_struct_sz_seen == (uint32_t)sizeof(lantern_svc_table_t),
          "A1: Older v0.1 module launches cleanly on v0.5 runtime with valid ABI header");

    uint32_t commits_before_reject = kern_disp_commit_count();
    uint32_t starts_before_reject  = g_adhoc_starts;
    CHECK(kern_launch_module_adhoc(&g_mod_future_v09, LANTERN_SVC_ALL_KNOWN) == -38 &&
          g_adhoc_starts == starts_before_reject &&
          kern_disp_commit_count() == commits_before_reject,
          "A1: Future ABI module rejected BEFORE start() or display/focus grab");

    CHECK(kern_launch_module_adhoc(&g_mod_missing_svc, LANTERN_SVC_ALL_KNOWN) == -95 &&
          g_adhoc_starts == starts_before_reject &&
          kern_disp_commit_count() == commits_before_reject,
          "A1: Missing required service rejected BEFORE start() or display/focus grab");

    /* A3/A4: Late completion after view exit MUST NOT touch departed-view buffer! */
    uint32_t departed_view_buf = 0xA5A5A5A5U;
    uint32_t gen_before_exit = kern_view_generation();
    uint32_t job_gen_id = 0;
    uint32_t async_jid = kern_inst_submit_async_job(LANTERN_JOB_KIND_MEMSNAP, true,
                                                    gen_before_exit, &departed_view_buf, &job_gen_id);
    CHECK(async_jid > 0 && job_gen_id > 0, "A3: Async job allocated with owner_view_gen & generation_id");
    /* Exit a view (increments kern_view_generation without cancelling the job) */
    CHECK(kern_launch_module_adhoc(&g_mod_older_v01, LANTERN_SVC_ALL_KNOWN) == 0 &&
          kern_view_generation() > gen_before_exit,
          "A3: View exit advanced view_generation without cancelling live job");
    /* Now complete the async job AFTER the originating view departed */
    bool delivered = kern_inst_complete_async_job(async_jid, job_gen_id, kern_view_generation(),
                                                  0, LANTERN_RES_OK, "late-capture-done");
    lantern_job_t late_job;
    CHECK(!delivered && departed_view_buf == 0xA5A5A5A5U &&
          kern_inst_job_find(async_jid, &late_job) && late_job.late_completed == 1 &&
          late_job.state == LANTERN_JOB_DONE,
          "A3/A4: Late completion dropped departed-view callback; sentinel 0xA5A5A5A5 untouched");

    /* A2: Module that ignores stop deadline transitions runtime to DEGRADED */
    CHECK(kern_launch_module_adhoc(&g_mod_stuck_degrade, LANTERN_SVC_ALL_KNOWN) == -110 &&
          kern_runtime_is_degraded(),
          "A2: Non-settling module marks runtime DEGRADED");
    CHECK(kern_launch_module(0) == -11,
          "A2: Subsequent module launches refused while runtime DEGRADED");
    kern_runtime_clear_degraded();
    CHECK(!kern_runtime_is_degraded(),
          "A2: Explicit recovery clears DEGRADED state cleanly");

    /* ======================================================================
     * STEP 1F: Streaming/Append File Service
     * ====================================================================== */
    printf("\n--- Step 1F: Streaming File Service ---\n");
    {
        /* Session log: the boot opened \DATA\LBLOGn.TXT (n from LBLOG.SEQ) and new
         * lines reach it on a flush, alongside module appends to other files. */
        lantern_log_printf("HOSTTEST: session log marker\n");
        kern_log_flush_sd(true);
        char seq_txt[8] = { 0 }, lpath[32];
        size_t sgot = 0;
        static char logf[65536];
        size_t lgot = 0;
        bool seq_ok = kern_osal_file_read("\\DATA\\LBLOG.SEQ", seq_txt, sizeof(seq_txt) - 1, &sgot) == 0 && sgot > 0;
        snprintf(lpath, sizeof(lpath), "\\DATA\\LBLOG%c.TXT", seq_ok ? seq_txt[0] : '0');
        bool log_ok = seq_ok && kern_osal_file_read(lpath, logf, sizeof(logf) - 1, &lgot) == 0;
        logf[lgot] = '\0';
        CHECK(log_ok && strstr(logf, "session log") && strstr(logf, "HOSTTEST: session log marker") &&
              strstr(logf, "LOG: this session is saved to"),
              "Session log: boot opened \\DATA\\LBLOGn.TXT and flushed new lines to it");
    }
    {
        /* 1) Open-once file_append: 10 appends -> exactly 1 open! */
        host_hal_file_reset_stats();
        for (int i = 0; i < 10; i++) {
            char line[32];
            int n = snprintf(line, sizeof(line), "line=%d\n", i);
            CHECK(kern_osal_file_append("\\DATA\\APPEND.LOG", line, (size_t)n) == 0,
                  i == 0 ? "P0: file_append initial write succeeded" : "P0: file_append subsequent write");
        }
        uint32_t app_opens = host_hal_file_open_count();
        uint32_t app_syncs = host_hal_file_sync_count();
        kern_osal_file_close_all();
        char app_read[512];
        size_t app_got = 0;
        CHECK(app_opens == 1 && app_syncs == 10 &&
              kern_osal_file_read("\\DATA\\APPEND.LOG", app_read, sizeof(app_read) - 1, &app_got) == 0 &&
              app_got > 50 && strstr(app_read, "line=0\n") && strstr(app_read, "line=9\n"),
              "P0: file_append performed 10 synced appends through 1 open-once handle");

    }

    /* ======================================================================
     * STEP 1G: v0.5 Opaque CLUT8, Anti-Clear Sentinel, OS Toggle & Config
     * ====================================================================== */
    printf("\n--- Step 1G: v0.5 Opaque CLUT8, OS Toggle & SD Config ---\n");
    {
        /* 1) Hardware-verified 100%-opaque CLUT8 background & UI indices */
        CHECK(LCOL_BLACK == 0x01U && LCOL_PANEL == 0x0EU && LCOL_WHITE == 0x02U &&
              LCOL_SHADE70 == 0xFCU && LCOL_SHADE50 == 0xE6U && LCOL_SHADE35 == 0x8FU,
              "v0.5: Opaque CLUT8 indices match live 0x1_1E8A_0640 palette (A=0xFF)");

        /* 2) Background opacity modes + accent override + 6 themes */
        lantern_settings_t cfg = *kern_get_settings();
        cfg.theme_id = LTHEME_AMBER_NIGHT;
        cfg.bg_mode = LBG_SOLID_BLACK;
        cfg.accent_override = LACCENT_GREEN;
        kern_apply_settings(&cfg);
        CHECK(kern_get_theme()->bg == LCOL_BLACK &&
              kern_get_theme()->header_bg == LCOL_PANEL &&
              kern_get_theme()->accent == LCOL_GREEN &&
              kern_get_theme()->sel_border == LCOL_GREEN,
              "v0.5: Dynamic theme builder applies opaque black + accent override");

        cfg.bg_mode = LBG_TINT_70;
        kern_apply_settings(&cfg);
        CHECK(kern_get_theme()->bg == LCOL_SHADE70, "v0.5: Background mode DARK TINT 70% maps to 0xFC");
        cfg.bg_mode = LBG_TINT_50;
        kern_apply_settings(&cfg);
        CHECK(kern_get_theme()->bg == LCOL_SHADE50, "v0.5: Background mode SEMI-TRANS 50% maps to 0xE6");
        cfg.bg_mode = LBG_CLEAR;
        kern_apply_settings(&cfg);
        CHECK(kern_get_theme()->bg == LCOL_TRANSP, "v0.5: Background mode CLEAR OVERLAY maps to 0xFA");

        cfg.theme_id = LTHEME_MIDNIGHT;
        cfg.bg_mode = LBG_SOLID_BLACK;
        cfg.accent_override = LACCENT_DEFAULT;
        kern_apply_settings(&cfg);

        /* 3) Reliable OS Toggle (VISIBLE <-> HIDDEN passthrough mode) */
        CHECK(kern_os_is_visible() && kern_input_get_suppress() && kern_osal_is_gr1_hidden(),
              "v0.5: OS starts visible with input suppression and GR1+GR2 hidden");
        kern_input_inject(LBTN_TOGGLE_OS, true);
        kern_step_once();
        CHECK(!kern_os_is_visible() && !kern_input_get_suppress() &&
              !kern_osal_is_gr1_hidden() && kern_disp_get_backbuf()[0] == LCOL_TRANSP,
              "v0.5: Toggle OS -> HIDDEN restores GR1/GR2, clears Port-2 to 0xFA & disables button suppression");

        /* While hidden, normal buttons (e.g., SET) must NOT launch modules */
        tap_btn(LBTN_SET);
        CHECK(!kern_os_is_visible() && kern_module_status(0) != MOD_RUNNING,
              "v0.5: Normal camera buttons pass through while Lightbulb OS is hidden");

        /* Toggle back to VISIBLE */
        kern_input_inject(LBTN_TOGGLE_OS, true);
        kern_step_once();
        CHECK(kern_os_is_visible() && kern_input_get_suppress() &&
              kern_osal_is_gr1_hidden() && kern_disp_get_backbuf()[0] != LCOL_TRANSP,
              "v0.5: Toggle OS -> VISIBLE re-hides GR1/GR2, re-enables suppression & redraws Home");

        /* 5) SD Card Config Persistence (\DATA\BULBCFG.TXT) */
        cfg.theme_id = LTHEME_SLATE_MONO;
        cfg.bg_mode = LBG_TINT_70;
        cfg.accent_override = LACCENT_ORANGE;
        cfg.toggle_hotkey = LTOGGLE_DISP_Q;
        kern_apply_settings(&cfg);
        CHECK(kern_settings_save_sd() == 0, "v0.5: Settings saved cleanly to \\DATA\\BULBCFG.TXT");

        /* Reset settings in RAM, then reload from SD and verify all persisted fields */
        lantern_settings_t reset_cfg = cfg;
        reset_cfg.theme_id = LTHEME_MIDNIGHT;
        reset_cfg.bg_mode = LBG_SOLID_BLACK;
        reset_cfg.accent_override = LACCENT_DEFAULT;
        reset_cfg.toggle_hotkey = LTOGGLE_PLAY_HOLD;
        kern_apply_settings(&reset_cfg);
        CHECK(kern_settings_load_sd() == 0 &&
              kern_get_settings()->theme_id == LTHEME_SLATE_MONO &&
              kern_get_settings()->bg_mode == LBG_TINT_70 &&
              kern_get_settings()->accent_override == LACCENT_ORANGE &&
              kern_get_settings()->toggle_hotkey == LTOGGLE_DISP_Q,
              "v0.5: \\DATA\\BULBCFG.TXT reloaded all theme/bg/accent/hotkey settings cleanly");
        /* QA: out-of-range HUD config values must not wrap through the uint8
         * cast (hud_theme=257 used to become theme 1, hud_lang=258 Chinese),
         * and a v13 file without the new keys loads with safe defaults. */
        {
            char actual[128];
            const char *bad_cfg = "version=14\nhud_theme=257\nhud_lang=258\n";
            CHECK(kern_osal_file_write(LANTERN_CFG_SD_PATH, bad_cfg,
                                         strlen(bad_cfg), actual, sizeof(actual)) == 0 &&
                  kern_settings_load_sd() == 0 &&
                  kern_get_settings()->hud_theme == LHUD_THEME_REF &&
                  kern_get_settings()->hud_lang == LHUD_LANG_AUTO &&
                  kern_live_hud_theme() == LHUD_THEME_REF,
                  "Live HUD QA: hud_theme=257/hud_lang=258 rejected, not wrapped");
            const char *old_cfg = "version=13\nlive_hud=1\n";
            CHECK(kern_osal_file_write(LANTERN_CFG_SD_PATH, old_cfg,
                                         strlen(old_cfg), actual, sizeof(actual)) == 0 &&
                  kern_settings_load_sd() == 0 &&
                  kern_get_settings()->hud_theme == LHUD_THEME_REF,
                  "Live HUD QA: v13 config without hud_theme loads with reference theme");

            /* keep_boot_hook 止血迁移：旧版 v14 的 =1 忽略并强制 0，
             * 不被旧配置顶回；v15（本版保存）手动开启的值才生效；
             * 保存写 version=15 + keep_boot_hook=0。 */
            {
                lantern_settings_t kc = *kern_get_settings();
                kc.keep_boot_hook = 1U;
                (void)kern_apply_settings(&kc);
                const char *legacy_keep = "version=14\nkeep_boot_hook=1\n";
                bool legacy_off = kern_osal_file_write(
                        LANTERN_CFG_SD_PATH, legacy_keep, strlen(legacy_keep),
                        actual, sizeof(actual)) == 0 &&
                    kern_settings_load_sd() == 0 &&
                    kern_get_settings()->keep_boot_hook == 0U;
                const char *v15_keep = "version=15\nkeep_boot_hook=1\n";
                bool v15_on = kern_osal_file_write(
                        LANTERN_CFG_SD_PATH, v15_keep, strlen(v15_keep),
                        actual, sizeof(actual)) == 0 &&
                    kern_settings_load_sd() == 0 &&
                    kern_get_settings()->keep_boot_hook == 1U;
                kc = *kern_get_settings();
                kc.keep_boot_hook = 0U;
                (void)kern_apply_settings(&kc);
                static char cfg_text[8192];
                size_t cfg_got = 0;
                bool saved_v15 = kern_settings_save_sd() == 0 &&
                    kern_osal_file_read(LANTERN_CFG_SD_PATH, cfg_text,
                                          sizeof(cfg_text) - 1U, &cfg_got) == 0;
                if (saved_v15) cfg_text[cfg_got] = '\0';
                CHECK(legacy_off && v15_on && saved_v15 &&
                      strstr(cfg_text, "version=15\n") == cfg_text &&
                      strstr(cfg_text, "keep_boot_hook=0\n") != NULL,
                      "CFG migration: v14 keep_boot_hook=1 ignored, v15 opt-in kept, save v15/0");
            }

            /* Config round-trip: unknown keys ignored (also what lets a
             * v14 file fall back to upstream, whose parser only gates on
             * version lower bounds and skips unknown keys). */
            const char *unk_cfg = "version=14\nfuture_key=99\nhud_theme=1\nanother_new=7\n";
            CHECK(kern_osal_file_write(LANTERN_CFG_SD_PATH, unk_cfg,
                                         strlen(unk_cfg), actual, sizeof(actual)) == 0 &&
                  kern_settings_load_sd() == 0 &&
                  kern_get_settings()->hud_theme == 1U &&
                  kern_live_hud_theme() == LHUD_THEME_REF,
                  "Live HUD QA: unknown keys ignored, legacy hud_theme stored, placeholder reference");

            /* Theme persists across a save/reset/load cycle (restart). */
            {
                lantern_settings_t tc = *kern_get_settings();
                tc.hud_theme = 2U;   /* legacy stored value */
                kern_apply_settings(&tc);
                bool saved = kern_settings_save_sd() == 0;
                tc.hud_theme = LHUD_THEME_REF;
                kern_apply_settings(&tc);
                CHECK(saved && kern_settings_load_sd() == 0 &&
                      kern_get_settings()->hud_theme == 2U &&
                      kern_live_hud_theme() == LHUD_THEME_REF,
                      "Live HUD QA: legacy hud_theme survives save/reset/load, placeholder reference");
            }

            /* Deleted config: load fails cleanly, defaults stay, save
             * recreates the file. */
            {
                char del_path[512];
                const char *one = "version=14\n";
                (void)kern_osal_file_write(LANTERN_CFG_SD_PATH, one, strlen(one),
                                             NULL, 0);
                snprintf(del_path, sizeof(del_path), "%s/DATA/BULBCFG.TXT", sd_dir);
                remove(del_path);
                CHECK(kern_settings_load_sd() != 0 && kern_settings_save_sd() == 0 &&
                      kern_settings_load_sd() == 0,
                      "Live HUD QA: deleted BULBCFG.TXT loads as defaults, save recreates it");
            }
            (void)kern_settings_save_sd();   /* restore a full v15 config */
        }
        {
            char mixed[2048];
            size_t used = 0;
            for (unsigned j = 0; j < 66; ++j)
                used += snprintf(mixed + used, sizeof(mixed) - used, "patch.old%u=1\n", j);
            used += snprintf(mixed + used, sizeof(mixed) - used,
                "audio_enabled=1\nspeaker_vol=3\ntdnr_preset=3\nbackground_diag=3\n");
            CHECK(!kern_osal_file_write(LANTERN_CFG_SD_PATH, mixed, used, NULL, 0) &&
                  !kern_settings_load_sd() &&
                  kern_get_settings()->background_diag == 3 && !kern_settings_save_sd(),
                  "Settings: retired patch/audio/tdnr keys are ignored, live keys still load");
        }
        {
            /* A card without a DATA folder (the camera cannot create one):
             * save and load use the root file. Once DATA exists it wins
             * and the root copy is left alone. */
            char saved_root[sizeof(g_sd_root)], tmpl[] = "/tmp/lb_nodata_XXXXXX", rootf[300], dataf[300];
            memcpy(saved_root, g_sd_root, sizeof(saved_root));
            bool ok = mkdtemp(tmpl) != NULL;
            if (ok) snprintf(g_sd_root, sizeof(g_sd_root), "%s", tmpl);
            snprintf(rootf, sizeof(rootf), "%s/BULBCFG.TXT", tmpl);
            snprintf(dataf, sizeof(dataf), "%s/DATA/BULBCFG.TXT", tmpl);
            lantern_settings_t c = *kern_get_settings();
            c.background_diag = 1;
            kern_apply_settings(&c);
            struct stat st;
            ok = ok && kern_settings_save_sd() == 0 && stat(rootf, &st) == 0 && stat(dataf, &st) != 0;
            c.background_diag = 0;
            kern_apply_settings(&c);
            ok = ok && kern_settings_load_sd() == 0 && kern_get_settings()->background_diag == 1;
            CHECK(ok, "Settings: a card without DATA saves to and loads from the root");

            char datad[300];
            snprintf(datad, sizeof(datad), "%s/DATA", tmpl);
            off_t root_size = stat(rootf, &st) == 0 ? st.st_size : -1;
            c = *kern_get_settings();
            c.background_diag = 2;
            kern_apply_settings(&c);
            ok = mkdir(datad, 0755) == 0 && kern_settings_save_sd() == 0 && stat(dataf, &st) == 0;
            bool root_kept = stat(rootf, &st) == 0 && st.st_size == root_size;
            c.background_diag = 0;
            kern_apply_settings(&c);
            ok = ok && root_kept && kern_settings_load_sd() == 0 && kern_get_settings()->background_diag == 2;
            CHECK(ok, "Settings: once DATA exists it is used first and the root copy is not rewritten");
            c.background_diag = 0;
            kern_apply_settings(&c);
            memcpy(g_sd_root, saved_root, sizeof(g_sd_root));
        }
    }

    /* ======================================================================
     * STEP 3 & 4: Retired dataset store stays retired (strip batch D)
     * ====================================================================== */
    printf("\n--- Step 3 & 4: Retired dataset store ---\n");
    {
        lantern_health_t hh;
        kern_get_health(&hh);
        CHECK(hh.reserved_dataset_count == 0 && kern_inst_job_count() > 0,
              "Batch D: dataset store retired, snapshot jobs still recorded");
    }

    /* ======================================================================
     * STEP 4B: A9 Home Idle / Thermal Budget Measurement
     * ====================================================================== */
    printf("\n--- Step 4B: A9 Home Idle / Thermal Budget ---\n");
    for (int s = 0; s < 16; s++) {
        host_hal_advance_ms(250);
        kern_step_once();
    }
    lantern_status_page_t *st_page = kern_host_status_page();
    CHECK(home_ui_is_idle() && kern_home_active_ms() > 0 && kern_home_idle_ms() > 0,
          "A9: Home transitions to idle (>3 s) and records active/idle budget counters");
    CHECK(st_page->home_active_ms == kern_home_active_ms() &&
          st_page->home_idle_ms == kern_home_idle_ms(),
          "A9: Status page exports home_active_ms, home_idle_ms");
    printf("  INFO: Home budget measured active=%u ms, idle=%u ms\n",
           (unsigned)st_page->home_active_ms, (unsigned)st_page->home_idle_ms);

    printf("\n--- Step 4T: AF-ON hold toggles the OS, REC button learning ---\n");
    {
        const uint32_t AFON = 0x00400000U;
        const uint8_t *fb = kern_disp_get_backbuf();
        const size_t top = 10U * S5II_PORT2_WIN_W + 300U;
        lantern_settings_t ts = *kern_get_settings();
        ts.toggle_hotkey = LTOGGLE_AFON_HOLD;
        (void)kern_apply_settings(&ts);
        kern_input_flush();
        (void)kern_input_take_toggle();
        CHECK(kern_os_is_visible() && kern_launch_module(0) == 0, "Toggle: Settings open before the hold");
        kern_step_once();

        kern_input_host_banks(0, 0, AFON);
        host_hal_advance_ms(300);
        kern_step_once();
        CHECK(kern_os_is_visible(), "Toggle: a 300 ms AF-ON press does not hide the OS");
        host_hal_advance_ms(250);
        kern_step_once();
        CHECK(kern_os_is_visible() && kern_input_toggle_triggered(),
              "Toggle: AF-ON held 0.5 s fires but waits for release (P0 guard)");
        kern_input_host_banks(0, 0, 0);
        kern_step_once();
        CHECK(!kern_os_is_visible() && !kern_input_get_suppress() && kern_module_status(0) != MOD_RUNNING,
              "Toggle: AF-ON release hides the OS and hands the buttons to the camera");
        kern_step_once();
        CHECK(!kern_os_is_visible(), "Toggle: releasing AF-ON keeps the camera menus up");

        /* Main loop busy for the whole hold: the hook's own timestamps still count it. */
        kern_input_host_banks(0, 0, AFON);
        host_hal_advance_ms(700);
        kern_input_host_banks(0, 0, 0);
        kern_step_once();
        CHECK(kern_os_is_visible() && kern_module_status(0) == MOD_RUNNING && fb[top] != LCOL_TRANSP,
              "Toggle: a hold that ended while the loop was busy shows the OS and reopens Settings");

        kern_input_host_banks(0, 0, AFON);
        host_hal_advance_ms(200);
        kern_input_host_banks(0, 0, 0);
        host_hal_advance_ms(600);
        kern_step_once();
        CHECK(kern_os_is_visible(), "Toggle: a short AF-ON tap does nothing");

        /* The packet mask must follow the original press, even if suppression
         * changes several times during a long hold. */
        kern_stop_active_module();
        CHECK(!(kern_input_host_banks(0, 0, AFON) & AFON), "Toggle: UI owns the first AF-ON press");
        host_hal_advance_ms(499);
        kern_step_once();
        ts = *kern_get_settings();
        kern_apply_settings(&ts);
        host_hal_advance_ms(1);
        kern_step_once();
        CHECK(kern_os_is_visible() && kern_input_toggle_triggered(),
              "Toggle: unrelated settings preserve the exact 500 ms threshold");
        for (int n = 0; n < 8; n++) {
            kern_apply_settings(&ts);
            kern_input_host_banks(0, 0, AFON);
            host_hal_advance_ms(200);
            kern_step_once();
        }
        CHECK(kern_os_is_visible(), "Toggle: holding through repeat packets never toggles twice");
        kern_input_host_banks(0, 0, 0);
        kern_step_once();
        CHECK(!kern_os_is_visible() && !kern_input_toggle_triggered(),
              "Toggle: one release after the long hold toggles exactly once");
        const size_t dot = 240U * S5II_PORT2_WIN_W + 18U;
        CHECK(fb[dot] == 5 && fb[dot - 8] == 0xF8 && fb[dot - 9] == LCOL_TRANSP,
              "Toggle: 16 pixel yellow circle with a translucent edge");
        kern_disp_clear(LCOL_TRANSP);
        kern_disp_fill_rect(18, 240, 1, 1, LCOL_WHITE);
        kern_step_once();
        CHECK(fb[dot] == LCOL_WHITE && fb[dot+1] == 5 && fb[dot+8] == LCOL_TRANSP,
              "Toggle: dot returns after a clear and respects camera pixels");
        uint32_t gr[5] = {0, 0, S5II_PORT2_PITCH, S5II_PORT2_WIN_W, S5II_PORT2_WIN_H};
        const uint64_t base = S5II_PORT2_BASE_A + LANTERN_UNCACHED_DELTA;
        kern_disp_clear(LCOL_TRANSP);
        kern_disp_ready_frame(base + 64, gr);
        kern_disp_ready_frame(base + 3 * S5II_PORT2_BUF_STRIDE, gr);
        gr[2]++;
        kern_disp_ready_frame(base, gr);
        gr[2]--;
        CHECK(fb[dot] == LCOL_TRANSP, "Toggle: skip offset, foreign and wrong-pitch frame submissions");
        bool continuous = true;
        for (unsigned i = 0; i < 180; i++) {
            kern_disp_clear(LCOL_TRANSP);
            kern_disp_ready_frame(base + (i % 3) * S5II_PORT2_BUF_STRIDE, gr);
            continuous &= fb[dot] == 5 && fb[dot - 8] == 0xF8 && fb[dot + 8] == LCOL_TRANSP;
        }
        CHECK(continuous, "Toggle: 180 cleared LCD frames get a dot before submission without polling");
        CHECK(kern_input_host_banks(0, 0, 0) == ~AFON, "Toggle: UI release stays masked while camera buttons pass");
        CHECK(kern_input_host_banks(0, 0, AFON) & AFON, "Toggle: camera owns the return press");
        host_hal_advance_ms(500);
        kern_step_once();
        CHECK(!kern_os_is_visible() && kern_input_toggle_triggered(),
              "Toggle: return hold waits for AF-ON release (P0 guard)");
        CHECK(kern_input_host_banks(0, 0, 0) & AFON,
              "Toggle: camera gets its AF-ON release before the menu returns");
        kern_step_once();
        CHECK(kern_os_is_visible(), "Toggle: menu returns on the release edge");
        kern_disp_clear(LCOL_TRANSP);
        kern_disp_ready_dot();
        kern_disp_ready_frame(base, gr);
        CHECK(fb[dot] == LCOL_TRANSP, "Toggle: no ready dot over the visible UI");
        lantern_settings_t diag = *kern_get_settings();
        diag.background_diag = LBG_NO_DOT | LBG_DEFER_LOG;
        kern_apply_settings(&diag);
        kern_os_set_visible(false);
        kern_disp_clear(LCOL_TRANSP);
        kern_disp_ready_frame(base, gr);
        kern_disp_ready_dot();
        CHECK(fb[dot] == LCOL_TRANSP && kern_input_is_hooked(), "Background Test suppresses the dot while keeping native input");
        kern_os_set_visible(true);
        diag.background_diag = 0;
        kern_apply_settings(&diag);
        home_ui_render();
        kern_input_host_banks(0, 0, AFON);
        host_hal_advance_ms(499);
        kern_input_host_banks(0, 0, 0);
        host_hal_advance_ms(200);
        kern_step_once();
        CHECK(kern_os_is_visible(), "Toggle: late poll cannot turn 499 ms into a hold");

        /* REC: default guess, then learn a bit in bank 1 with a press and release. */
        lantern_input_ev_t ev;
        kern_input_flush();
        kern_input_host_banks(0x800U, 0, 0);
        kern_input_poll_hw();
        bool got_rec = false;
        while (kern_input_pop(&ev)) if (ev.btn == LBTN_REC && ev.pressed) got_rec = true;
        CHECK(got_rec, "REC: bank 0 bit 0x800 is REC until learned");
        kern_input_host_banks(0, 0, 0);
        kern_input_poll_hw();
        kern_input_flush();

        uint8_t lb = 9; uint32_t lm = 0;
        kern_input_host_banks(0, 0x00000100U, 0);          /* a dial already in a position */
        kern_input_learn_rec_start();
        kern_input_host_banks(0x10U, 0x00000100U, 0);      /* SET (known) is ignored */
        kern_input_host_banks(0, 0x00000100U, 0);
        CHECK(kern_input_learn_rec_state(&lb, &lm) == 1, "REC learn: known buttons are ignored");
        kern_input_host_banks(0, 0x00080100U, 0);
        CHECK(kern_input_learn_rec_state(&lb, &lm) == 1, "REC learn: waits for the release");
        kern_input_host_banks(0, 0x00000100U, 0);
        CHECK(kern_input_learn_rec_state(&lb, &lm) == 2 && lb == 1U && lm == 0x00080000U,
              "REC learn: found bank 1 bit 0x80000");
        kern_input_learn_rec_stop();
        lantern_settings_t ns = *kern_get_settings();
        ns.rec_bank = lb; ns.rec_mask = lm;
        CHECK(kern_apply_settings(&ns) == 0 && kern_get_settings()->rec_mask == 0x00080000U,
              "REC learn: saved to settings");
        kern_input_flush();
        kern_input_host_banks(0x800U, 0x00080100U, 0);
        kern_input_poll_hw();
        int recs = 0;
        while (kern_input_pop(&ev)) if (ev.btn == LBTN_REC && ev.pressed) recs++;
        CHECK(recs == 1, "REC: the learned bit sends REC, the old guess no longer does");
        kern_input_host_banks(0, 0x00000100U, 0);
        kern_input_poll_hw();
        ns = *kern_get_settings();
        ns.rec_bank = 0U; ns.rec_mask = 0x10U;               /* SET can't become REC */
        (void)kern_apply_settings(&ns);
        CHECK(kern_get_settings()->rec_bank == 0U && kern_get_settings()->rec_mask == 0x800U,
              "REC: a known button is refused and the default comes back");
        kern_input_host_banks(0, 0, 0);
        kern_input_poll_hw();
        kern_input_flush();

        /* Settings > REC Button: the same learning from the page */
        CHECK(kern_launch_module(0) == 0, "REC page: Settings open");
        tap_btn(LBTN_DOWN);
        tap_btn(LBTN_DOWN);           /* row 2: REC Button */
        tap_btn(LBTN_SET);
        kern_input_host_banks(0, 0, 0x00000200U);   /* REC learned in bank 2 this time */
        kern_step_once();
        kern_input_host_banks(0, 0, 0);
        kern_step_once();
        dump_fb("rec_learn");
        tap_btn(LBTN_SET);
        CHECK(kern_get_settings()->rec_bank == 2U && kern_get_settings()->rec_mask == 0x200U &&
              kern_module_status(0) == MOD_RUNNING,
              "REC page: press and release, SET saves bank 2 bit 0x200 and returns to Settings");
        tap_btn(LBTN_Q);
        lantern_settings_t rs = *kern_get_settings();
        rs.rec_bank = 0U; rs.rec_mask = 0x800U;
        (void)kern_apply_settings(&rs);
    }

    printf("\n--- Step 4D: Own-GR0 mapping ---\n");
    {
        uint64_t o = 0;
        CHECK(kern_disp_own_map(S5II_PORT2_BASE_A, &o) && o == LANTERN_DISP_OWN_BASE &&
              kern_disp_own_map(S5II_PORT2_BASE_A + 2U * S5II_PORT2_BUF_STRIDE + 0x40U, &o) &&
              o == LANTERN_DISP_OWN_BASE + 0x40U,
              "Own GR0: each Port-2 buffer (VA form) maps to the private buffer, offset kept");
        CHECK(kern_disp_own_map(0x23CCE000ULL, &o) && o == LANTERN_DISP_OWN_BASE - 0x100000000ULL,
              "Own GR0: the register form (VA - 4 GiB) maps to the private buffer in that form");
        CHECK(kern_disp_own_map(0x423DFE000ULL, &o) && o == LANTERN_DISP_OWN_BASE + 0x300000000ULL &&
              kern_disp_own_map(0x423DFE000ULL + 0x80U, &o) && o == LANTERN_DISP_OWN_BASE + 0x300000080ULL &&
              !kern_disp_own_map(LANTERN_DISP_OWN_BASE + 0x300000000ULL, &o),
              "Own GR0: the uncached alias the firmware commits (0x4_23DFE000, buffer C) maps to the "
              "private buffer's alias");
        CHECK(!kern_disp_own_map(0x123B9E000ULL - 0x1000U, &o) &&
              !kern_disp_own_map(S5II_PORT2_BASE_A + 3U * S5II_PORT2_BUF_STRIDE, &o) &&
              !kern_disp_own_map(LANTERN_DISP_OWN_BASE, &o),
              "Own GR0: other planes' buffers (and the private one) are left alone");
        CHECK(!kern_disp_own_requested(), "Own GR0 not requested without firmware");
    }

    printf("\n--- Step 4E: Stable display (plane 0x15) ---\n");
    {
        /* Premise: passthrough without the Live HUD (config QA left it on). */
        lantern_settings_t ps0 = *kern_get_settings();
        ps0.live_hud = 0U;
        (void)kern_apply_settings(&ps0);
        /* 4:3 scaler: 720x480 CLUT8 -> 960x640 ARGB8888, linear between source pixels */
        static uint8_t  src[S5II_PORT2_WIN_W * S5II_PORT2_WIN_H];
        static uint32_t dst[LANTERN_DISP_PLANE_W * LANTERN_DISP_PLANE_H];
        memset(src, LCOL_WHITE, sizeof(src));
        for (int y = 0; y < S5II_PORT2_WIN_H; y++)
            for (int x = 0; x < S5II_PORT2_WIN_W / 2; x++)
                src[y * S5II_PORT2_WIN_W + x] = LCOL_BLACK;     /* left half black, right half white */
        src[(S5II_PORT2_WIN_H - 1) * S5II_PORT2_WIN_W + S5II_PORT2_WIN_W - 1] = LCOL_TRANSP;
        memset(dst, 0xEE, sizeof(dst));
        kern_disp_plane_scale_rows(dst, LANTERN_DISP_PLANE_W, src, 0, S5II_PORT2_WIN_H, false);
        const uint32_t W = LANTERN_DISP_PLANE_W, H = LANTERN_DISP_PLANE_H;
        bool solid = true;
        for (uint32_t y = 0; y < H; y++) {
            if (dst[y * W + 10] != 0xFF010101U || dst[y * W + W / 2 + 10] != 0xFFFFFFFFU) solid = false;
        }
        CHECK(solid && dst[0] == 0xFF010101U && dst[W - 2] == 0xFFFFFFFFU,
              "Stable display: scaler keeps flat colours exact (palette black 0xFF010101, white)");
        uint32_t edge = dst[100 * W + 479];   /* between source x 359 (black) and 360 (white) */
        CHECK(dst[100 * W + 478] == 0xFF010101U && edge != 0xFF010101U && edge != 0xFFFFFFFFU &&
              (edge >> 24) == 0xFFU && dst[100 * W + 480] == 0xFFFFFFFFU,
              "Stable display: the 4:3 edge pixel is blended, its neighbours are not");
        CHECK((dst[(H - 1) * W + W - 1] >> 24) == 0U && (dst[(H - 1) * W + W - 1] & 0xFFFFFFU) == 0U,
              "Stable display: transparent index 0xFA stays fully transparent at the corner");
        /* only the rows that read the changed source rows are written */
        memset(dst, 0xEE, sizeof(dst));
        kern_disp_plane_scale_rows(dst, LANTERN_DISP_PLANE_W, src, 30, 33, false);
        CHECK(dst[38 * W] == 0xEEEEEEEEU && dst[39 * W] != 0xEEEEEEEEU &&
              dst[43 * W] != 0xEEEEEEEEU && dst[44 * W] == 0xEEEEEEEEU,
              "Stable display: source rows 30..32 rewrite destination rows 39..43 only");

        src[0] = LCOL_RED;
        src[3] = LCOL_BLUE;
        kern_disp_plane_scale_rows(dst, W, src, 0, 1, false);
        CHECK(dst[0] == 0xFF0505F2U && dst[4] == 0xFFF20302U,
              "Stable display: mode 1 puts red in the low byte and blue in bits 16..23");

        /* no display firmware on the host: refused cleanly, GR0 stays */
        const uint8_t *fb = kern_disp_get_backbuf();
        uint8_t before = fb[240 * S5II_PORT2_WIN_W + 360];
        int prc = kern_disp_plane_set(true);
        lantern_disp_plane_status_t ps;
        kern_disp_plane_status(&ps);
        CHECK(prc == -(100 + LPLANE_WHY_HOST) && !kern_disp_plane_requested() && ps.state == LPLANE_OFF &&
              ps.stop_reason == LPLANE_WHY_HOST && fb[240 * S5II_PORT2_WIN_W + 360] == before,
              "Stable display: refused without firmware, back to GR0 and nothing drawn");
        kern_disp_commit();
        kern_disp_plane_tick(fb);
        CHECK(!kern_disp_plane_active() && kern_disp_plane_set(false) == 0,
              "Stable display: commits and ticks stay on GR0 while it is off");
        CHECK(kern_disp_plane_slot19(0, S5II_DISP_VOTE_HIDE_GR1_GR2) == S5II_DISP_VOTE_HIDE_GR1_GR2 &&
              kern_disp_plane_slot19(1, S5II_DISP_VOTE_ALLOW_ALL) == S5II_DISP_VOTE_ALLOW_ALL,
              "Stable display: slot 19 votes unchanged while the plane is off");

        /* Warm-restart residue (LBLOG1 2026-12-20): graphics layer left
         * in mode 1, start refused WHY_MODE -> rc=-110 twice.  Mode 1
         * at start must clear to stock and start; twice in a row. */
        {
            static uint32_t residue_first[LANTERN_DISP_PLANE_W * LANTERN_DISP_PLANE_H];
            uint32_t cleanups0 = kern_disp_plane_host_residue_cleanups();
            kern_disp_plane_host_buffer(residue_first);
            CHECK(kern_disp_plane_mode_action(0U) == LPLANE_MODE_START &&
                  kern_disp_plane_mode_action(1U) == LPLANE_MODE_RESIDUE &&
                  kern_disp_plane_mode_action(2U) == LPLANE_MODE_REFUSE,
                  "Plane residue: mode 0 start / mode 1 clear-then-start / other refuse");
            kern_disp_plane_host_set_gr_mode(1U);   /* hot restart #1 */
            CHECK(kern_disp_plane_set(true) == 0 && kern_disp_plane_active() &&
                  kern_disp_plane_host_gr_mode() == 1U &&
                  kern_disp_plane_host_residue_cleanups() == cleanups0 + 1U,
                  "Plane residue: mode 1 residue cleared, HUD plane starts");
            CHECK(kern_disp_plane_set(false) == 0 &&
                  kern_disp_plane_host_gr_mode() == 0U,
                  "Plane residue: stop returns graphics layer to stock mode 0");
            kern_disp_plane_host_set_gr_mode(1U);   /* hot restart #2 */
            CHECK(kern_disp_plane_set(true) == 0 && kern_disp_plane_active() &&
                  kern_disp_plane_host_residue_cleanups() == cleanups0 + 2U,
                  "Plane residue: second hot restart also re-enters");
            CHECK(kern_disp_plane_set(false) == 0, "Plane residue: stop again");
            kern_disp_plane_host_set_gr_mode(2U);   /* unknown mode: still refuse */
            CHECK(kern_disp_plane_set(true) == -(100 + LPLANE_WHY_MODE) &&
                  !kern_disp_plane_active() && !kern_disp_plane_requested(),
                  "Plane residue: unknown graphics mode still refused rc=-110");
            kern_disp_plane_host_set_gr_mode(0U);
            kern_disp_plane_host_buffer(NULL);
        }

        /* Enable the plane directly (no saved setting), hide and show repeatedly. */
        static uint32_t first[LANTERN_DISP_PLANE_W * LANTERN_DISP_PLANE_H];
        kern_disp_plane_host_buffer(first);
        CHECK(kern_disp_plane_set(true) == 0, "Stable display: plane on with simulated LCD");
        home_ui_render();
        CHECK(kern_disp_plane_active() && !kern_get_settings()->stable_display,
              "Stable display: plane works independently of the saved setting");
        for (int cycle = 0; cycle < 3; cycle++) {
            kern_input_host_banks(0, 0, 0x00400000U);
            host_hal_advance_ms(600);
            kern_input_host_banks(0, 0, 0);
            kern_step_once();
            memset(src, LCOL_TRANSP, sizeof(src));
            for (int y = -8; y < 8; y++)
                for (int x = -8; x < 8; x++) {
                    /* Independent 16x16 area samples per LCD pixel. */
                    unsigned coverage = 0;
                    for (int j = 0; j < 16; ++j)
                        for (int i = 0; i < 16; ++i) {
                            int dx = 32*x + 2*i + 1, dy = 32*y + 2*j + 1;
                            coverage += dx*dx + dy*dy < 248*248;
                        }
                    if (coverage >= 64)
                        src[(240+y)*S5II_PORT2_WIN_W + 18+x] = coverage >= 192 ? 5 : 0xF8;
                }
            CHECK(!kern_os_is_visible() && !kern_disp_plane_requested() && !kern_disp_plane_active() &&
                  !memcmp(fb, src, sizeof(src)), "Stable display: AF-ON leaves only a round yellow dot");
            memset(first, 0xEE, sizeof(first));
            kern_input_host_banks(0, 0, 0x00400000U);
            host_hal_advance_ms(600);
            kern_input_host_banks(0, 0, 0);
            kern_step_once();
            kern_disp_plane_scale_rows(dst, W, fb, 0, S5II_PORT2_WIN_H, false);
            CHECK(kern_os_is_visible() && kern_disp_plane_active() && count_nonblack_pixels(fb) > 2000 &&
                  !memcmp(first, dst, sizeof(dst)), "Stable display: AF-ON resumes with the complete Home frame");
        }
        CHECK(kern_launch_module(0) == 0, "Stable display: open Settings before passthrough");
        kern_os_set_visible(false);
        kern_os_set_visible(true);
        kern_disp_plane_scale_rows(dst, W, fb, 0, S5II_PORT2_WIN_H, false);
        CHECK(kern_module_status(0) == MOD_RUNNING && kern_disp_plane_active() &&
              !memcmp(first, dst, sizeof(dst)), "Stable display: restored tool fills the first frame");
        CHECK(kern_disp_plane_set(false) == 0 && !kern_disp_plane_requested(),
              "Stable display: plane off immediately after resume");
        tap_btn(LBTN_Q);

        (void)kern_disp_plane_variant(2);
        CHECK(kern_disp_plane_set(true) == 0, "Stable display: simulate a video-off test");
        kern_os_set_visible(false);
        kern_os_set_visible(true);
        CHECK(!kern_disp_plane_requested() && !kern_disp_plane_active(),
              "Stable display: AF-ON still escapes a blank test variant");
        (void)kern_disp_plane_variant(0);

        lantern_settings_t ss = *kern_get_settings();
        ss.stable_display = 1U;
        (void)kern_apply_settings(&ss);
        kern_os_set_visible(false);
        kern_os_set_visible(true);
        CHECK(kern_disp_plane_active() && kern_get_settings()->stable_display,
              "Stable display: Settings stays on across passthrough");
        kern_os_set_visible(false);
        kern_disp_plane_host_buffer(NULL);
        kern_os_set_visible(true);
        CHECK(!kern_disp_plane_requested() && !kern_get_settings()->stable_display &&
              count_nonblack_pixels(fb) > 2000, "Stable display: failed resume falls back to Home on GR0");

        /* the setting is saved and loaded with the config file */
        ss = *kern_get_settings();
        ss.stable_display = 1U;
        (void)kern_apply_settings(&ss);
        CHECK(kern_settings_save_sd() == 0, "Stable display: setting saved");
        ss.stable_display = 0U;
        (void)kern_apply_settings(&ss);
        CHECK(kern_settings_load_sd() == 0 && kern_get_settings()->stable_display == 0U &&
              !kern_disp_plane_requested(),
              "Stable display: a saved 'on' is not loaded while the plane is being tested");
        ss = *kern_get_settings();
        ss.stable_display = 0U;
        (void)kern_apply_settings(&ss);
        CHECK(!kern_disp_plane_requested(), "Stable display: setting off");
    }

    /* Docs only (LB_FB_DUMP_DIR set): a tour of the screens for the README, no checks. */
    if (getenv("LB_FB_DUMP_DIR")) {
        printf("\n--- Docs: screen tour ---\n");
        dump_fb_default_look();
        home_ui_init();
        kern_step_once();
        dump_fb("tour_home");
        if (kern_launch_module(0) == 0) {           /* Settings */
            kern_step_once();
            dump_fb("tour_settings");
            tap_btn(LBTN_Q);
        }
        {   /* Live HUD shooting screen and its two pages (batch 2) */
            static uint32_t hud_lcd[LANTERN_DISP_PLANE_W * LANTERN_DISP_PLANE_H];
            kern_disp_plane_host_buffer(hud_lcd);
            lantern_settings_t hc = *kern_get_settings();
            hc.stable_display = 1U;
            hc.live_hud = 1U;
            (void)kern_apply_settings(&hc);
            lantern_live_hud_state_t hst;
            memset(&hst, 0, sizeof(hst));
            strcpy(hst.mode, "M"); strcpy(hst.lens, "f/2.8"); strcpy(hst.shutter, "1/60");
            strcpy(hst.iso, "400"); strcpy(hst.wb, "AWB"); strcpy(hst.focus, "AFC");
            strcpy(hst.style, "STD"); strcpy(hst.shots, "3999"); strcpy(hst.remaining, "4m43s");
            hst.ev_x10 = 0; hst.battery_pct = 80U; hst.card_present = 1U;
            kern_live_hud_set_state(&hst);
            kern_os_set_visible(false);
            dump_fb("tour_hud_main");
            {   /* GPT D mock 01 sample state, for overlay comparison */
                lantern_live_hud_state_t d1;
                memset(&d1, 0, sizeof(d1));
                strcpy(d1.mode, "A"); strcpy(d1.lens, "f/2.8");
                strcpy(d1.shutter, "1/1000"); strcpy(d1.iso, "400");
                strcpy(d1.wb, "5200"); strcpy(d1.focus, "AFC");
                strcpy(d1.style, "L.\xe6\x96\xb0\xe7\xbb\x8f\xe5\x85\xb8");
                strcpy(d1.shots, "1286"); strcpy(d1.detect, "--");
                d1.battery_bars = LHUD_BATT_4; d1.card_present = 1U;
                d1.ev_kind = LHUD_EV_COMP; d1.ev_thirds = 1; d1.ev_valid = 1U;
                d1.ev_comp_medium = LHUD_EV_MEDIUM_STILLS;
                kern_live_hud_set_state(&d1);
                kern_live_hud_render();
                dump_fb("tour_hud_d01");
                kern_live_hud_set_state(&hst);
                kern_live_hud_render();
            }
            tap_btn(LBTN_Q);
            dump_fb("tour_hud_cc1");
            tap_btn(LBTN_PLAY);
            dump_fb("tour_hud_cc2_snapshot");
            tap_btn(LBTN_Q);
            {   /* Chinese localization views */
                lantern_settings_t zc = *kern_get_settings();
                zc.hud_lang = LHUD_LANG_ZH;
                (void)kern_apply_settings(&zc);
                kern_live_hud_render();
                dump_fb("tour_hud_zh_main");
                tap_btn(LBTN_Q);
                dump_fb("tour_hud_zh_cc1");
                tap_btn(LBTN_PLAY);
                dump_fb("tour_hud_zh_cc2_snapshot");
                tap_btn(LBTN_Q);
            }
            {   /* Legacy theme values: placeholder reference views */
                kern_live_hud_set_theme(1);
                kern_live_hud_render();
                dump_fb("tour_hud_legacy1");
                CHECK(kern_live_hud_theme() == LHUD_THEME_REF &&
                      count_nonblack_pixels(kern_disp_get_backbuf()) == 0,
                      "Live HUD: legacy theme value 1 renders reference (LBUI)");
                tap_btn(LBTN_Q);
                dump_fb("tour_hud_legacy1_cc");
                CHECK(kern_live_hud_control_open() && kern_live_hud_page() == 0U &&
                      count_nonblack_pixels(kern_disp_get_backbuf()) == 0,
                      "Live HUD: legacy theme value 1 opens reference control centre");
                { bool g0 = kern_live_hud_grid_on(), a0 = kern_live_hud_af_frame_on(),
                       d0 = kern_live_hud_details_on();
                  tap_btn(LBTN_SET);   /* Quick tile 0: grid toggle only */
                  CHECK(kern_live_hud_grid_on() != g0 &&
                        kern_live_hud_af_frame_on() == a0 &&
                        kern_live_hud_details_on() == d0,
                        "Live HUD: reference SET acts only on its mapped overlay option");
                  tap_btn(LBTN_SET);   /* restore */
                }
                tap_btn(LBTN_Q);
                kern_live_hud_set_theme(2);
                kern_live_hud_render();
                dump_fb("tour_hud_legacy2");
                CHECK(kern_live_hud_theme() == LHUD_THEME_REF &&
                      count_nonblack_pixels(kern_disp_get_backbuf()) == 0,
                      "Live HUD: legacy theme value 2 renders reference (LBUI)");
                tap_btn(LBTN_Q);
                tap_btn(LBTN_DOWN);
                CHECK(kern_live_hud_selection() == 3U,
                      "Live HUD: legacy theme value 2 uses reference grid (+3)");
                tap_btn(LBTN_Q);
                {   /* stored legacy value persists, live layout does not change */
                    lantern_settings_t tc = *kern_get_settings();
                    tc.hud_theme = 2U;
                    (void)kern_apply_settings(&tc);
                    CHECK(kern_get_settings()->hud_theme == 2U &&
                          kern_live_hud_theme() == LHUD_THEME_REF,
                          "Live HUD: hud_theme setting stored, placeholder reference");
                    tc.hud_theme = LHUD_THEME_REF;
                    (void)kern_apply_settings(&tc);
                }
                kern_live_hud_set_theme(0);
                CHECK(kern_live_hud_theme() == 0U, "Live HUD: theme reset to reference");
            }
            kern_live_hud_set_state(NULL);
            kern_os_set_visible(true);
            hc = *kern_get_settings();
            hc.stable_display = 0U;
            hc.live_hud = 0U;
            hc.hud_lang = LHUD_LANG_AUTO;
            (void)kern_apply_settings(&hc);
            kern_disp_plane_host_buffer(NULL);
            home_ui_init();
            kern_step_once();
        }
        home_ui_init();
        kern_step_once();
    }

    /* ======================================================================
     * STEP 5: Ordered Shutdown
     * ====================================================================== */
    printf("\n--- Step 5: Ordered Shutdown ---\n");
    kern_request_shutdown();
    CHECK(kern_step_once() == false, "Kernel stopped on shutdown");
    lantern_kernel_teardown_common(false);
    CHECK(!kern_osal_is_gr1_hidden(), "GR1 HUD restored");
    CHECK(!kern_input_is_hooked(), "TSK4302 unhooked");
    CHECK(!kern_input_btn_boot_hook_armed(), "Safe unload: boot hook remains disarmed on exit");
    kern_input_install_btn_boot_hook();
    CHECK(!kern_input_btn_boot_hook_armed(), "Safe unload: kern_input_install_btn_boot_hook() refuses to arm");
    CHECK(kern_disp_get_backbuf()[0] == LCOL_TRANSP, "Port-2 cleared to 0xFA");
    /* The camera log showed six AF-ON returns from a stock-layer boot. */
    {
        static uint32_t lcd[LANTERN_DISP_PLANE_W * LANTERN_DISP_PLANE_H];
        static uint32_t expected[LANTERN_DISP_PLANE_W * LANTERN_DISP_PLANE_H];
        lantern_kernel_boot_common(395000UL, boot_p0);
        kern_input_set_toggle_mode(LTOGGLE_AFON_HOLD);
        kern_disp_plane_host_buffer(lcd);
        CHECK(!kern_disp_plane_active() && !kern_get_settings()->stable_display,
              "Recovery: normal boot on shared GR0");
        for (int i = 0; i < 6; i++) {
            kern_input_host_banks(0, 0, 0x00400000U);
            host_hal_advance_ms(510);
            kern_step_once();
            kern_input_host_banks(0, 0, 0);
            kern_step_once();   /* P0 guard: switch on the release edge */
            CHECK(!kern_os_is_visible() && !kern_disp_plane_requested(), "Recovery: camera owns the LCD");
            memset(lcd, 0, sizeof(lcd));
            kern_input_host_banks(0, 0, 0x00400000U);
            host_hal_advance_ms(510);
            kern_step_once();
            kern_input_host_banks(0, 0, 0);
            kern_step_once();   /* P0 guard: switch on the release edge */
            const uint8_t *fb = kern_disp_get_backbuf();
            kern_disp_plane_scale_rows(expected, LANTERN_DISP_PLANE_W, fb, 0, S5II_PORT2_WIN_H, false);
            CHECK(kern_os_is_visible() && kern_disp_plane_active() && !kern_get_settings()->stable_display &&
                  count_nonblack_pixels(fb) > 2000 && !memcmp(lcd, expected, sizeof(lcd)),
                  "Recovery: full private Home frame with the saved preference unchanged");
        }
        CHECK(kern_launch_module(0) == 0, "Recovery: open Settings");
        tap_btn(LBTN_UP);
        tap_btn(LBTN_UP);
        tap_btn(LBTN_SET);
        tap_btn(LBTN_Q);
        kern_os_set_visible(false);
        kern_os_set_visible(true);
        CHECK(!kern_disp_plane_requested() && !kern_get_settings()->stable_display,
              "Recovery: explicit session opt-out survives the next return");
        kern_disp_plane_host_buffer(NULL);
        lantern_kernel_teardown_common(false);
    }

    /* Exercise packet vs poll ordering independently of display and SD work. */
    kern_input_init(boot_p0);
    kern_input_set_toggle_mode(LTOGGLE_AFON_HOLD);
    host_hal_advance_ms(0xffffffffU - kern_time_ms() - 230U);
    bool holds_ok = true;
    for (unsigned i = 0; i < 2048U; i++) {
        const uint32_t af = 0x00400000U;
        uint32_t duration = 499U + (i % 3U);
        kern_input_host_banks(0, 0, af);
        host_hal_advance_ms(duration);
        if (i & 1U) kern_input_poll_hw();
        if (i & 2U) kern_input_host_banks(0, 0, af);
        unsigned hits = kern_input_take_toggle();
        kern_input_set_toggle_mode(LTOGGLE_AFON_HOLD);
        kern_input_host_banks(0, 0, 0);
        host_hal_advance_ms(i % 37U);
        kern_input_poll_hw();
        hits += kern_input_take_toggle();
        if (hits != (duration >= 500U)) holds_ok = false;
        kern_input_flush();
    }
    CHECK(holds_ok, "Toggle: 2048 presses around 500 ms, repeats, delayed polls and clock wrap");
    kern_input_set_toggle_mode(LTOGGLE_DISP_Q);
    kern_input_host_banks(0x2040, 0, 0);
    CHECK(kern_input_take_toggle(), "Toggle: immediate custom chord still works");
    kern_input_host_banks(0x2040, 0, 0);
    kern_input_host_banks(0, 0, 0);
    CHECK(!kern_input_take_toggle(), "Toggle: chord repeat and release do not retrigger");
    kern_input_shutdown(false);
    kern_input_init(boot_p0 | LANTERN_PARAM_NO_NATIVE_KEY);
    kern_os_set_visible(false);
    CHECK(!kern_input_is_hooked() && kern_disp_get_backbuf()[240U * S5II_PORT2_WIN_W + 18U] == LCOL_TRANSP,
          "Toggle: no ready dot when native input is disabled");
    kern_input_shutdown(false);

    char rm_cmd[384];
    snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", sd_dir);
    (void)system(rm_cmd);

    printf("\n=== Lightbulb OS v1.9 Release Test: %s (failures=%d) ===\n",
           g_failures == 0 ? "ALL GATES PASSED" : "FAILED", g_failures);
    return g_failures == 0 ? 0 : 1;
}
