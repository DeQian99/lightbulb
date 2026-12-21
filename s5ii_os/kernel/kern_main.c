/*
 * Lumix Lightbulb OS v0.2 — Kernel Core, Registry, Settings, Lifecycle & RIG!
 * (kernel/kern_main.c)
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"
#include "lantern_warm_boot_stub.h"

#ifndef LANTERN_HOST_TEST
extern void kern_osal_set_osal_loop_active(bool active);
typedef void    (*osal_dly_fn)(uint32_t ms);
typedef int32_t (*tk_cre_tsk_fn)(const void *pk_ctsk);
typedef int32_t (*tk_sta_tsk_fn)(int32_t tskid, int32_t stacd);
typedef void    (*tk_exd_tsk_fn)(void);
typedef int32_t (*tk_slp_tsk_fn)(int32_t tmout);
typedef uint32_t (*pwrsw_get_fn)(void);

typedef struct {
    void     *exinf;
    uint32_t  tskatr;
    uint32_t  _pad0;
    void    (*task)(int32_t stacd, void *exinf);
    int32_t   itskpri;
    int32_t   stksz;
    int32_t   sstksz;
    uint32_t  _pad1;
    void     *bufptr;
    uint64_t  ttbr0;
    uint32_t  asid;
    int32_t   slicetime;
    uint32_t  domid;
    uint32_t  _pad2;
    uint64_t  assprc;
    char      dsname[8];
} lantern_T_CTSK;
#endif

/* Statically linked module registry — Home Shell is 100% data-driven over this. */
static const lantern_module_t *const g_modules[] = {
    &g_mod_settings,
};

#define LANTERN_MOD_COUNT ((uint32_t)(sizeof(g_modules) / sizeof(g_modules[0])))

/* Refined cinema-grade opaque CLUT8 themes (verified A=0xFF from 0x1_1E8A_0640) */
static const lantern_theme_t g_themes[LTHEME_COUNT] = {
    [LTHEME_MIDNIGHT] = { /* CLEAN AMOLED: pure black + subtle graphite + mild ice accent */
        .bg         = LCOL_BLACK,       /* 0x01 (  1,  1,  1) Pure AMOLED black */
        .header_bg  = LCOL_BLACK,       /* 0x01 Clean seamless black header */
        .panel_bg   = LCOL_PANEL,       /* 0x0E ( 26, 26, 26) Subtle dark charcoal */
        .card_bg    = LCOL_PANEL,       /* 0x0E Clean dark surface */
        .sel_bg     = LCOL_DKGRAY,      /* 0x16 ( 49, 52, 55) Mild graphite highlight */
        .sel_fg     = LCOL_WHITE,       /* 0x02 Crisp white */
        .border     = LCOL_SUBTLE,      /* 0x1E ( 68, 71, 73) Hairline subtle border */
        .sel_border = LCOL_ICE,         /* 0x69 (161,200,238) Mild cinema ice-blue */
        .fg         = LCOL_OFFWHITE,    /* 0xC8 (222,222,222) Soft clean off-white */
        .fg_dim     = LCOL_DIM_GRAY,    /* 0x98 (143,143,143) Neutral muted gray */
        .accent     = LCOL_ICE,         /* 0x69 Mild ice-blue accent */
        .ok         = LCOL_MINT,        /* 0xE8 ( 95,192,134) Soft mint OK */
        .warn       = LCOL_SAND,        /* 0xC4 (254,220,124) Mild warm sand */
        .err        = LCOL_CRIMSON,     /* 0x2F (196, 46, 41) Muted cinema crimson */
    },
    [LTHEME_HIGH_CONTRAST] = { /* STUDIO NORD: cool slate-teal & ice blue */
        .bg         = LCOL_BLACK,
        .header_bg  = LCOL_NAVY,        /* 0x10 Deep slate navy */
        .panel_bg   = LCOL_PANEL,
        .card_bg    = LCOL_PANEL,
        .sel_bg     = LCOL_TEAL_DARK,   /* 0x30 Cinema slate-teal */
        .sel_fg     = LCOL_WHITE,
        .border     = LCOL_BORDER_SOFT, /* 0x32 Soft slate border */
        .sel_border = LCOL_ICE,
        .fg         = LCOL_WHITE,
        .fg_dim     = LCOL_SAGE,        /* 0x59 Muted sage */
        .accent     = LCOL_ICE,
        .ok         = LCOL_MINT,
        .warn       = LCOL_SAND,
        .err        = LCOL_CRIMSON,
    },
    [LTHEME_AMBER_NIGHT] = { /* WARM TUNGSTEN: low-glare warm night shoot */
        .bg         = LCOL_BLACK,
        .header_bg  = LCOL_PANEL,
        .panel_bg   = LCOL_BLACK,
        .card_bg    = LCOL_PANEL,
        .sel_bg     = LCOL_BRONZE,      /* 0x82 Dark warm bronze */
        .sel_fg     = LCOL_CREAM,       /* 0xD3 Soft warm off-white */
        .border     = LCOL_SUBTLE,
        .sel_border = LCOL_PEACH,       /* 0x66 Mild tungsten amber */
        .fg         = LCOL_CREAM,
        .fg_dim     = LCOL_DIM_GRAY,
        .accent     = LCOL_PEACH,
        .ok         = LCOL_MINT,
        .warn       = LCOL_SAND,
        .err        = LCOL_CRIMSON,
    },
    [LTHEME_MATRIX_GREEN] = { /* FOREST NIGHT: muted pine & sage (zero harsh neon) */
        .bg         = LCOL_BLACK,
        .header_bg  = LCOL_PANEL,
        .panel_bg   = LCOL_BLACK,
        .card_bg    = LCOL_PANEL,
        .sel_bg     = LCOL_PINE,        /* 0x25 Deep forest pine */
        .sel_fg     = LCOL_WHITE,
        .border     = LCOL_DARKGREEN,   /* 0x80 Muted dark forest */
        .sel_border = LCOL_MINT,        /* 0xE8 Soft mint */
        .fg         = LCOL_PALE_MINT,   /* 0xEA Pale sage text */
        .fg_dim     = LCOL_SAGE,
        .accent     = LCOL_MINT,
        .ok         = LCOL_MINT,
        .warn       = LCOL_SAND,
        .err        = LCOL_CRIMSON,
    },
    [LTHEME_SLATE_MONO] = { /* MONOCHROME: Studio pitch-black AMOLED grayscale, pure white accent */
        .bg         = LCOL_BLACK,
        .header_bg  = LCOL_BLACK,
        .panel_bg   = LCOL_BLACK,
        .card_bg    = LCOL_BLACK,
        .sel_bg     = LCOL_PANEL,       /* 0x0E Subtle dark highlight inside 1px white outline */
        .sel_fg     = LCOL_WHITE,
        .border     = LCOL_SUBTLE,      /* 0x1E Hairline 1px monochrome separator */
        .sel_border = LCOL_WHITE,       /* 0x02 Crisp 1px pure white outline */
        .fg         = LCOL_OFFWHITE,
        .fg_dim     = LCOL_DIM_GRAY,
        .accent     = LCOL_WHITE,       /* Pure white default accent */
        .ok         = LCOL_MINT,
        .warn       = LCOL_YELLOW,
        .err        = LCOL_CRIMSON,
    },
    [LTHEME_CRIMSON_DARK] = { /* ASTRO RED: dark-adaptation low-glare wine */
        .bg         = LCOL_BLACK,
        .header_bg  = LCOL_WINE,        /* 0x13 Deep dark wine */
        .panel_bg   = LCOL_BLACK,
        .card_bg    = LCOL_PANEL,
        .sel_bg     = LCOL_ROSEWOOD,    /* 0x84 Muted rosewood */
        .sel_fg     = LCOL_WHITE,
        .border     = LCOL_WINE,
        .sel_border = LCOL_CORAL,       /* 0x62 Soft rose coral */
        .fg         = LCOL_OFFWHITE,
        .fg_dim     = LCOL_DIM_GRAY,
        .accent     = LCOL_CORAL,
        .ok         = LCOL_MINT,
        .warn       = LCOL_SAND,
        .err        = LCOL_CRIMSON,
    },
};

static lantern_theme_t g_active_theme;

static lantern_svc_table_t g_mod_svcs[LANTERN_MOD_COUNT];
static char                g_mod_last_err[LANTERN_MOD_COUNT][96];
static lantern_settings_t  g_settings;

static uint64_t g_boot_ticks     = 0;
static uint64_t g_param0         = 0;
static uint32_t g_loaded_bytes   = 0;
static uint32_t g_duration_ms    = 0;
static bool     g_bg_mode        = false;
static bool     g_anchor_ok      = true;
static bool     g_os_visible           = true;
static bool     g_warm_armed           = false;
static bool     g_warm_apply_pending   = false; /* warm-resumed: apply keep_boot_hook after 1 s */
static bool     g_boot_cfg_loading     = false; /* boot load defers warm apply (stub cave) */

static void kern_warm_boot_set(bool enable)
{
#ifndef LANTERN_HOST_TEST
    volatile uint32_t *a0   = (volatile uint32_t *)S5II_WARM_ANCHOR0_VA;
    volatile uint32_t *a1   = (volatile uint32_t *)S5II_WARM_ANCHOR1_VA;
    volatile uint32_t *hook = (volatile uint32_t *)S5II_WARM_HOOK_VA;
    uint32_t w0 = *a0, w1 = *a1, wh = *hook;
    if (w0 != S5II_WARM_ANCHOR0_WORD || w1 != S5II_WARM_ANCHOR1_WORD ||
        (wh != S5II_WARM_HOOK_STOCK && wh != S5II_WARM_HOOK_ARMED)) {
        lantern_log_printf("WARM: anchor mismatch (%08x/%08x/%08x) - refused\n",
                           (unsigned)w0, (unsigned)w1, (unsigned)wh);
        g_warm_armed = false;
        return;
    }
    uint8_t *dst = (uint8_t *)S5II_WARM_STUB_VA;
    if (enable) {
        if (sizeof(g_lantern_warm_boot_stub) > 1488U) return;
        /* Never overwrite the stage-1 cave while it already holds the exact same
         * armed stub (especially when booted via warm_osal_entry from that cave!). */
        if (wh == S5II_WARM_HOOK_ARMED &&
            memcmp(dst, g_lantern_warm_boot_stub, sizeof(g_lantern_warm_boot_stub)) == 0) {
            g_warm_armed = true;
            lantern_log_printf("WARM: stage-1 warm auto-start already armed (%u B @ 0x%lx)\n",
                               (unsigned)sizeof(g_lantern_warm_boot_stub),
                               (unsigned long)S5II_WARM_STUB_VA);
            return;
        }
        memset(dst, 0, S5II_WARM_STUB_CAP);
        memcpy(dst, g_lantern_warm_boot_stub, sizeof(g_lantern_warm_boot_stub));
        lantern_dc_cvac_range((uintptr_t)dst, S5II_WARM_STUB_CAP);
        __asm__ volatile("dsb ish" ::: "memory");
        *hook = S5II_WARM_HOOK_ARMED;
        lantern_dc_cvac_range((uintptr_t)hook, 4U);
        __asm__ volatile("dsb ish\n\tic ialluis\n\tdsb ish\n\tisb" ::: "memory");
        g_warm_armed = true;
        lantern_log_printf("WARM: armed stage-1 warm auto-start (%u B @ 0x%lx)\n",
                           (unsigned)sizeof(g_lantern_warm_boot_stub),
                           (unsigned long)S5II_WARM_STUB_VA);
    } else if (wh == S5II_WARM_HOOK_ARMED || g_warm_armed) {
        *hook = S5II_WARM_HOOK_STOCK;
        lantern_dc_cvac_range((uintptr_t)hook, 4U);
        __asm__ volatile("dsb ish\n\tic ialluis\n\tdsb ish\n\tisb" ::: "memory");
        memset(dst, 0, S5II_WARM_STUB_CAP);
        lantern_dc_cvac_range((uintptr_t)dst, S5II_WARM_STUB_CAP);
        __asm__ volatile("dsb ish" ::: "memory");
        g_warm_armed = false;
        lantern_log_printf("WARM: disarmed stage-1 warm auto-start (stock)\n");
    }
#else
    g_warm_armed = enable;
#endif
}
static uint32_t g_active_mod_idx = 0xFFFFFFFFU;
static uint32_t g_resume_mod_idx = 0xFFFFFFFFU; /* tool to reopen when the OS is shown again */
static bool     g_plane_resume   = false;        /* active LCD plane suspended for passthrough */
static bool     g_first_return   = true;         /* one automatic LCD recovery attempt per boot */
static bool     g_own_resume     = false;        /* own-GR0 experiment was on when hidden */
static bool     g_hud_yielded    = false;        /* HUD yielded to the stock menu (slot 0 = 0x00) */
static uint32_t g_hud_yield_clear_ms = 0;        /* when the menu vote first cleared (debounce) */
static volatile bool g_shutdown_req = false;
static volatile bool g_shell_done   = false;
static uint32_t g_heartbeat      = 0;
static uint32_t g_err_count      = 0;
static uint32_t g_last_refresh_ms = 0;
static uint32_t g_view_generation = 1;
static bool     g_runtime_degraded = false;
static uint32_t g_home_active_ms  = 0;
static uint32_t g_home_idle_ms    = 0;
static uint32_t g_last_step_ms    = 0;

static lantern_status_page_t *g_status = NULL;
static lantern_cmd_page_t    *g_cmd    = NULL;

#ifdef LANTERN_HOST_TEST
static lantern_status_page_t g_host_status;
static lantern_cmd_page_t    g_host_cmd;
static uint8_t               g_host_backbuf[LANTERN_DISP_BACKBUF_SIZE];
static uint8_t               g_host_dataset_mem[256 * 1024];
static uint8_t               g_host_export_mem[64 * 1024];
static uint8_t               g_host_frame_pool[128 * 1024];

lantern_cmd_page_t    *kern_host_cmd_page(void)    { return &g_host_cmd; }
lantern_status_page_t *kern_host_status_page(void) { return &g_host_status; }
#endif

/* ---------- Time, Settings & Health ---------- */
uint32_t kern_time_ms(void)
{
    uint64_t delta = lantern_cntvct() - g_boot_ticks;
    return (uint32_t)(delta / S5II_TICKS_PER_MS);
}

void kern_sleep_ms(uint32_t ms)
{
    if (ms == 0) ms = 1;
#ifndef LANTERN_HOST_TEST
    if (ms > 1000) ms = 1000;
    tk_slp_tsk_fn slp = (tk_slp_tsk_fn)S5II_TK_SLP_TSK_VA;
    (void)slp((int32_t)ms);
#else
    host_hal_advance_ms(ms);
#endif
}

const lantern_settings_t *kern_get_settings(void) { return &g_settings; }

const char *kern_toggle_hotkey_label(uint8_t mode)
{
    static const char *const k_names[LTOGGLE_COUNT] = {
        "AF-ON HOLD (0.5s)",
        "DISP+Q CHORD",
        "Q HOLD (0.6s)",
        "DISP HOLD (0.6s)",
        "AF-ON+DISP CHORD",
        "PLAY HOLD (0.6s)",
        "SET HOLD (0.6s)",
    };
    return k_names[mode < LTOGGLE_COUNT ? mode : 0U];
}

const char *kern_toggle_hotkey_short_label(uint8_t mode)
{
    static const char *const k_short[LTOGGLE_COUNT] = {
        "AF-ON",
        "DISP+Q",
        "Q-HOLD",
        "DISP",
        "AF+DSP",
        "PLAY",
        "SET",
    };
    return k_short[mode < LTOGGLE_COUNT ? mode : 0U];
}

static void rebuild_active_theme(void)
{
    uint8_t idx = g_settings.theme_id < LTHEME_COUNT ? g_settings.theme_id : 0U;
    g_active_theme = g_themes[idx];

    static const uint8_t k_bg_map[LBG_COUNT] = {
        LCOL_BLACK,   /* SOLID BLACK 100% opaque (0x01) */
        LCOL_SHADE70, /* DARK TINT 70% (0xFC) */
        LCOL_SHADE50, /* SEMI-TRANS 50% (0xE6) */
        LCOL_SHADE35, /* LIGHT TINT 35% (0x8F) */
        LCOL_TRANSP,  /* CLEAR OVERLAY 0% (0xFA) */
    };
    uint8_t bg_idx = g_settings.bg_mode < LBG_COUNT ? g_settings.bg_mode : 0U;
    g_active_theme.bg = k_bg_map[bg_idx];

    if (g_settings.accent_override > LACCENT_DEFAULT &&
        g_settings.accent_override < LACCENT_COUNT) {
        static const uint8_t k_acc_map[LACCENT_COUNT] = {
            LCOL_CYAN, LCOL_CYAN, LCOL_YELLOW, LCOL_GREEN,
            LCOL_ORANGE, LCOL_RED, LCOL_WHITE,
        };
        uint8_t acc = k_acc_map[g_settings.accent_override];
        g_active_theme.accent     = acc;
        g_active_theme.sel_border = acc;
    }
}

const lantern_theme_t *kern_get_theme(void)
{
    return &g_active_theme;
}

bool kern_os_is_visible(void) { return g_os_visible; }

static int select_display_plane(bool on)
{
    /* A manual selection in Settings or Display Probe overrides automatic recovery. */
    g_first_return = false;
    return kern_disp_plane_set(on);
}

/* Stock-menu yield/recovery for the Live HUD (P0 2026-12-18, LBLOG0):
 * the firmware menu votes slot 0 = 0x00 and the plane yields without
 * repair; here the shell completes the handoff (HUD exit restores GR1,
 * plane request released) and re-enters the HUD once the menu vote has
 * stayed clear for a debounce, so leaving the menu brings the HUD back. */
static void hud_stock_menu_tick(void)
{
    if (kern_live_hud_active()) {
        lantern_disp_plane_status_t ps;
        kern_disp_plane_status(&ps);
        if ((ps.state == LPLANE_LOSING || ps.state == LPLANE_LOST) &&
            ps.stop_reason == LPLANE_WHY_STOCK_MENU) {
            kern_live_hud_exit();          /* consume=0, transparent, GR1 restored */
            (void)kern_disp_plane_set(false);
            g_hud_yielded = true;
            g_hud_yield_clear_ms = 0;
            lantern_log_printf("OS: Live HUD yielded to stock menu, will return when it closes\n");
        }
        return;
    }
    if (!g_hud_yielded) return;
    if (!g_settings.live_hud || !g_settings.stable_display ||
        kern_disp_plane_variant(-1) != 0 || !kern_input_is_hooked()) {
        g_hud_yielded = false;             /* user turned it off meanwhile */
        return;
    }
    if (kern_disp_plane_stock_blocked()) {
        g_hud_yield_clear_ms = 0;
        return;
    }
    uint32_t now = kern_time_ms();
    if (g_hud_yield_clear_ms == 0U) {
        g_hud_yield_clear_ms = now ? now : 1U;
        return;
    }
    if (now - g_hud_yield_clear_ms < 300U) return;
    g_hud_yield_clear_ms = 0;
    /* GR1 放行（yun 2026-12-21）：对焦/检测小格子走 GR1，状态条
     * GR0 仍由 plane 投票隐藏，新界面 GR2 照常。 */
    (void)kern_osal_disp_restore_gr1();
    kern_input_set_suppress(false);
    kern_live_hud_enter();
    if (!kern_live_hud_active()) {
        /* LBUI assets gone meanwhile: stay on the stock UI. */
        g_hud_yielded = false;
        (void)kern_osal_disp_restore_gr1();
        lantern_log_printf("OS: Live HUD assets unavailable, staying on stock UI\n");
        return;
    }
    int hrc = kern_disp_plane_set(true);
    if (hrc == 0 && kern_disp_plane_active()) {
        g_hud_yielded = false;
        lantern_log_printf("OS: stock menu closed, Live HUD restored\n");
        return;
    }
    /* Menu came back mid-restart: yield again instead of fighting it. */
    kern_live_hud_exit();
    (void)kern_disp_plane_set(false);
    lantern_log_printf("OS: Live HUD restore deferred rc=%d\n", hrc);
}

void kern_os_set_visible(bool visible)
{
    if (visible == g_os_visible)
        return;
    if (visible) kern_disp_ready_stop();
    g_os_visible = visible;
    kern_input_flush();
    if (!visible) {
        /* Switch cleanly into Camera Passthrough Mode. The open tool opens again when
         * the OS comes back, so the tool returns straight to its view after a camera-menu trip. */
        g_resume_mod_idx = 0xFFFFFFFFU;
        if (g_active_mod_idx < LANTERN_MOD_COUNT) {
            g_resume_mod_idx = g_active_mod_idx;
            kern_stop_active_module();
        }
        /* The camera's own GR0 drawing must be visible again while hidden. */
        g_own_resume = kern_disp_own_requested();
        if (g_own_resume) (void)kern_disp_own_set(false);

        /* Live HUD: keep the private plane 0x15 on the LCD and draw our own transparent shooting
         * interface over live view instead of handing the screen back to the stock HUD.  The
         * stock camera keeps running and receives every key except the HUD navigation keys. */
        if (g_settings.live_hud && g_settings.stable_display && !g_own_resume &&
            kern_disp_plane_variant(-1) == 0 && kern_input_is_hooked()) {
            /* GR1 放行对焦/检测格；GR0 状态条仍隐藏（plane 投票）。 */
            (void)kern_osal_disp_restore_gr1();
            kern_input_set_suppress(false);
            kern_live_hud_enter();
            if (!kern_live_hud_active()) {
                /* LBUI assets missing/mismatched: degrade to stock
                 * Camera Passthrough below (GR1 restored there). */
                lantern_log_printf("OS: Live HUD assets unavailable, using Camera Passthrough\n");
            } else {
                int hrc = 0;
                if (!kern_disp_plane_active()) {
                    if (kern_disp_plane_requested()) (void)kern_disp_plane_set(false);
                    hrc = kern_disp_plane_set(true);
                    if (hrc != 0) {
                        /* 热重启重入: 显示层已在mode1时首启超时(rc=-110,
                         * 20版LBLOG7)。停稳后重试一次再降级。 */
                        lantern_log_printf("OS: Live HUD plane retry after rc=%d\n", hrc);
                        (void)kern_disp_plane_set(false);
                        hrc = kern_disp_plane_set(true);
                    }
                }
                if (hrc == 0 && kern_disp_plane_active()) {
                    g_first_return = false;
                    g_hud_yielded = false;
                    lantern_log_printf("OS: HIDDEN -> Live HUD (plane 0x15, Q opens controls, DISP stock/new UI)\n");
                    return;
                }
                /* Plane failed (output changed / lost): fall back to stock Camera Passthrough. */
                kern_live_hud_exit();
                (void)kern_osal_disp_restore_gr1();
                g_settings.stable_display = 0U;
                lantern_log_printf("OS: Live HUD start failed rc=%d, using Camera Passthrough\n", hrc);
            }
        }

        /* On the first ordinary return GR0 can be cleared or voted off by AF.
         * Use a private frame for this session without changing the saved preference.
         * A lost plane, a manual opt-out or a test variant must still escape to GR0. */
        g_plane_resume = kern_disp_plane_variant(-1) == 0 && !g_own_resume &&
                         (kern_disp_plane_active() ||
                          (g_first_return && !kern_disp_plane_requested() && kern_input_is_hooked()));
        g_first_return = false;
        if (kern_disp_plane_requested()) {
            /* Stop repaints GR0 before switching modes. Hand back a transparent frame. */
            kern_disp_clear(LCOL_TRANSP);
            if (kern_disp_plane_set(false) != 0) g_plane_resume = false;
            if (!g_plane_resume) g_settings.stable_display = 0U;
        }
        /* Clear our old menu before giving the camera its HUD back. */
        kern_disp_clear_port2_transparent();
        kern_input_set_suppress(false);
        (void)kern_osal_disp_restore_gr1();
        if (!(g_settings.background_diag & LBG_NO_DOT)) kern_disp_ready_start();
        else lantern_log_printf("DISP: background dot disabled\n");
        lantern_log_printf("OS: HIDDEN -> Camera Passthrough (toggle=%s)\n",
                           kern_toggle_hotkey_label(g_settings.toggle_hotkey));
    } else {
        /* Switch back to Lightbulb OS UI */
        g_hud_yielded = false;
        if (kern_live_hud_active()) {
            kern_live_hud_exit();
            g_plane_resume = false;
            if (!g_settings.hide_gr1) (void)kern_osal_disp_restore_gr1();
            lantern_log_printf("OS: Live HUD off -> Lightbulb OS UI\n");
        }
        kern_input_set_suppress((g_param0 & LANTERN_PARAM_NO_SUPPRESS) == 0UL);
        if (g_settings.hide_gr1)
            (void)kern_osal_disp_hide_gr1();
        if (g_own_resume) (void)kern_disp_own_set(true);
        g_own_resume = false;
        uint32_t resume = g_resume_mod_idx;
        g_resume_mod_idx = 0xFFFFFFFFU;
        /* Avoid flashing a partial menu on the stock layer during mode changes. */
        kern_disp_stage_frame(g_plane_resume);
        if (resume >= LANTERN_MOD_COUNT || kern_launch_module(resume) != 0)
            home_ui_render();
        kern_disp_stage_frame(false);
        /* Start only after Home/the tool has drawn. Plane startup scales the whole
         * back buffer into buffer 0 before it becomes visible and dirties both spares. */
        if (g_plane_resume) {
            g_plane_resume = false;
            int rc = kern_disp_plane_set(true);
            if (rc != 0) {
                g_settings.stable_display = 0U;
                kern_disp_repaint_port2_all();
                lantern_log_printf("PLANE: resume failed rc=%d, repainted GR0\n", rc);
            }
        }
        lantern_log_printf("OS: VISIBLE -> Lightbulb OS UI restored (resume=%d)\n",
                           resume < LANTERN_MOD_COUNT ? (int)resume : -1);
    }
}

#define CFG_BUF_BYTES 8192U /* settings text fits twice (verify readback) */
static char g_cfg_buf[CFG_BUF_BYTES] __attribute__((aligned(64)));
static char g_cfg_verify[CFG_BUF_BYTES] __attribute__((aligned(64)));

int kern_settings_save_sd(void)
{
    char *buf = g_cfg_buf;
    int n = snprintf(buf, CFG_BUF_BYTES,
        "version=15\n"
        "hide_gr1=%u\n"
        "ui_large_font=%u\n"
        "theme_id=%u\n"
        "bg_mode=%u\n"
        "accent_override=%u\n"
        "toggle_hotkey=%u\n"
        "keep_boot_hook=%u\n"
        "home_chord_mode=%u\n"
        "auto_shutdown_min=%u\n"
        "rec_bank=%u\n"
        "rec_mask=%u\n"
        "stable_display=%u\n"
        "live_hud=%u\n"
        "hud_lang=%u\n"
        "hud_theme=%u\n"
        "background_diag=%u\n"
        "input_shadow=%u\n",
        (unsigned)g_settings.hide_gr1,
        (unsigned)g_settings.ui_large_font,
        (unsigned)g_settings.theme_id,
        (unsigned)g_settings.bg_mode,
        (unsigned)g_settings.accent_override,
        (unsigned)g_settings.toggle_hotkey,
        (unsigned)g_settings.keep_boot_hook,
        (unsigned)g_settings.home_chord_mode,
        (unsigned)g_settings.auto_shutdown_min,
        (unsigned)g_settings.rec_bank,
        (unsigned)g_settings.rec_mask,
        (unsigned)g_settings.stable_display,
        (unsigned)g_settings.live_hud,
        (unsigned)g_settings.hud_lang,
        (unsigned)g_settings.hud_theme,
        (unsigned)g_settings.background_diag,
        (unsigned)g_settings.input_shadow);
    if (n <= 0 || (size_t)n >= CFG_BUF_BYTES) return -1;

    /* The camera cannot create folders. On a card without DATA, save to
     * the root, which kern_settings_load_sd reads when DATA has no file.
     * Never write the root copy while a DATA copy exists: it would be
     * shadowed at the next boot. */
    char actual[128];
    const char *path = LANTERN_CFG_SD_PATH;
    int rc = kern_osal_file_write(path, buf, (size_t)n, actual, sizeof(actual));
    if (rc) {
        size_t probe = 0;
        if (kern_osal_file_read(LANTERN_CFG_SD_PATH, g_cfg_verify, sizeof(g_cfg_verify), &probe) != 0) {
            path = LANTERN_CFG_ROOT_PATH;
            lantern_log_printf("CFG: no DATA folder, saving to the card root\n");
            rc = kern_osal_file_write(path, buf, (size_t)n, actual, sizeof(actual));
        }
    }
    if (!rc) {
        size_t got = 0;
        rc = kern_osal_file_read(path, g_cfg_verify, sizeof(g_cfg_verify), &got);
        if (!rc && (got != (size_t)n || memcmp(buf, g_cfg_verify, got))) rc = -5;
        if (rc) lantern_log_printf("CFG: readback failed rc=%d bytes=%u expected=%u\n",
                                   rc, (unsigned)got, (unsigned)n);
    }
    lantern_log_printf("CFG: save '%s' rc=%d (%d B)\n", path, rc, n);
    return rc;
}

static uint32_t parse_u32_simple(const char *s)
{
    uint32_t v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10U + (uint32_t)(*s - '0');
        s++;
    }
    return v;
}

int kern_settings_load_sd(void)
{
    char *buf = g_cfg_buf;
    size_t got = 0;
    const char *path = LANTERN_CFG_SD_PATH;
    int rc = kern_osal_file_read(path, buf, CFG_BUF_BYTES - 1U, &got);
    if (rc != 0) {
        /* Cards without a DATA folder keep the file in the root. */
        path = LANTERN_CFG_ROOT_PATH;
        got = 0;
        rc = kern_osal_file_read(path, buf, CFG_BUF_BYTES - 1U, &got);
    }
    if (rc != 0 || !got || got >= CFG_BUF_BYTES - 1U) {
        lantern_log_printf("CFG: cannot load settings rc=%d bytes=%u\n", rc, (unsigned)got);
        return -1;
    }
    buf[got] = '\0';

    lantern_settings_t s = g_settings;
    uint32_t cfg_ver = 0U;
    uint32_t unknown = 0;   /* retired keys (patch.*, audio, tdnr...) land here */
    bool legacy_keep_boot = false;

    char *p = buf;
    while (*p) {
        char *line = p;
        while (*p && *p != '\n' && *p != '\r') p++;
        if (*p) *p++ = '\0';
        while (*p == '\n' || *p == '\r') p++;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line;
        uint32_t v = parse_u32_simple(eq + 1);
        if (strcmp(k, "version") == 0)                  cfg_ver                  = v;
        else if (strcmp(k, "hide_gr1") == 0)                 s.hide_gr1                 = v ? 1U : 0U;
        else if (strcmp(k, "ui_large_font") == 0)            s.ui_large_font            = v ? 1U : 0U;
        else if (strcmp(k, "theme_id") == 0)                 s.theme_id                 = (uint8_t)v;
        else if (strcmp(k, "bg_mode") == 0)                  s.bg_mode                  = (uint8_t)v;
        else if (strcmp(k, "accent_override") == 0)          s.accent_override          = (uint8_t)v;
        else if (strcmp(k, "toggle_hotkey") == 0)            s.toggle_hotkey            = (uint8_t)v;
        else if (strcmp(k, "keep_boot_hook") == 0) {
            /* 止血迁移（2026-12-21）：默认关、关机重启直接原厂。
             * v14 及更早配置里的 keep_boot_hook=1 是旧默认值写下的，
             * 一律忽略并强制 0，不被旧配置顶回；只有 v15 起（本版
             * 保存写 version=15）用户在设置里重新手动开启后保存的
             * 值才生效。version 行须在该键之前（生成文件恒如此），
             * 顺序不对时 cfg_ver 未知、按旧配置处理，fail-closed。 */
            if (cfg_ver >= 15U) s.keep_boot_hook = v ? 1U : 0U;
            else {
                if (v) legacy_keep_boot = true;
                s.keep_boot_hook = 0U;
            }
        }
        else if (strcmp(k, "rec_bank") == 0)                 s.rec_bank                 = (uint8_t)v;
        else if (strcmp(k, "rec_mask") == 0)                 s.rec_mask                 = v;
        else if (strcmp(k, "home_chord_mode") == 0)          s.home_chord_mode          = (uint8_t)v;
        else if (strcmp(k, "auto_shutdown_min") == 0)        s.auto_shutdown_min        = (uint8_t)v;
        else if (strcmp(k, "background_diag") == 0) s.background_diag = v <= 3U ? (uint8_t)v : 0U;
        else if (strcmp(k, "input_shadow") == 0)    s.input_shadow    = v ? 1U : 0U;
        else if (strcmp(k, "stable_display") == 0) {
#ifndef LANTERN_HOST_TEST
            if (cfg_ver >= 10U) s.stable_display = v ? 1U : 0U;
#else
            (void)v; (void)cfg_ver;
#endif
        }
        else if (strcmp(k, "live_hud") == 0)                 s.live_hud                 = v ? 1U : 0U;
        /* Validate before the uint8 cast: hud_theme=257 must not wrap to 1. */
        else if (strcmp(k, "hud_lang") == 0)                 s.hud_lang                 = v < LHUD_LANG_COUNT ? (uint8_t)v : LHUD_LANG_AUTO;
        else if (strcmp(k, "hud_theme") == 0)                s.hud_theme                = v < LHUD_THEME_COUNT ? (uint8_t)v : LHUD_THEME_REF;
        else ++unknown;
    }
    if (legacy_keep_boot)
        lantern_log_printf("CFG: legacy keep_boot_hook=1 ignored (v15 migration, default off, stock on restart)\n");
    uint32_t t0 = kern_time_ms();
    int arc = kern_apply_settings(&s);
    lantern_log_printf("CFG: loaded '%s' (%u B, unknown=%u) in %u ms\n",
                       path, (unsigned)got, (unsigned)unknown,
                       (unsigned)(kern_time_ms() - t0));
    return arc;
}

int kern_apply_settings(const lantern_settings_t *next)
{
    if (!next) return -1;
    lantern_settings_t s = *next;
    if (s.theme_id >= LTHEME_COUNT) s.theme_id = 0U;
    if (s.bg_mode >= LBG_COUNT) s.bg_mode = LBG_SOLID_BLACK;
    if (s.accent_override >= LACCENT_COUNT) s.accent_override = LACCENT_DEFAULT;
    if (s.toggle_hotkey >= LTOGGLE_COUNT) s.toggle_hotkey = LTOGGLE_AFON_HOLD;
    if (s.home_chord_mode >= LCHORD_COUNT) s.home_chord_mode = 0U;
    if (s.background_diag > 3U) s.background_diag = 0;
    s.keep_boot_hook = s.keep_boot_hook ? 1U : 0U;
    bool warm_chg = (s.keep_boot_hook != g_settings.keep_boot_hook);

    bool gr1_changed  = (s.hide_gr1 != g_settings.hide_gr1);
    s.stable_display  = s.stable_display ? 1U : 0U;
    s.live_hud        = s.live_hud ? 1U : 0U;
    if (s.hud_lang >= LHUD_LANG_COUNT) s.hud_lang = LHUD_LANG_AUTO;
    if (s.hud_theme >= LHUD_THEME_COUNT) s.hud_theme = LHUD_THEME_REF;
    bool plane_chg    = (s.stable_display != g_settings.stable_display);

    g_settings = s;
    kern_live_hud_set_theme(g_settings.hud_theme);
    rebuild_active_theme();

    kern_input_set_chord_mode(g_settings.home_chord_mode);
    kern_input_set_toggle_mode(g_settings.toggle_hotkey);
    kern_input_set_shadow(g_settings.input_shadow != 0U);
    if (kern_input_set_rec_button(g_settings.rec_bank, g_settings.rec_mask) != 0) {
        g_settings.rec_bank = 0U;
        g_settings.rec_mask = 0x00000800U;
        (void)kern_input_set_rec_button(0U, 0x00000800U);
    }

    if (gr1_changed && g_os_visible) {
        if (g_settings.hide_gr1) (void)kern_osal_disp_hide_gr1();
        else                     (void)kern_osal_disp_restore_gr1();
    }
    if (plane_chg && g_os_visible) {
        int prc = select_display_plane(g_settings.stable_display != 0U);
        if (prc != 0)
            lantern_log_printf("SET: stable display %s rc=%d\n", g_settings.stable_display ? "on" : "off", prc);
    }
    /* During boot config load the warm apply is deferred to the boot
     * path below (warm-resumed sessions must not touch the stub cave
     * inside lantern_main); later settings changes apply at once. */
    if (warm_chg && !g_boot_cfg_loading)
        kern_warm_boot_set(g_settings.keep_boot_hook != 0U);

    if (g_settings.auto_shutdown_min > 0) {
        g_duration_ms = kern_time_ms() + (uint32_t)g_settings.auto_shutdown_min * 60000U;
    } else if ((g_param0 & LANTERN_PARAM_DUR_MASK) == 0) {
        g_duration_ms = 0;
    }

    lantern_log_printf("SET: gr1=%u theme=%u bg=%u tog=%u\n",
                       (unsigned)g_settings.hide_gr1, (unsigned)g_settings.theme_id,
                       (unsigned)g_settings.bg_mode, (unsigned)g_settings.toggle_hotkey);
    return 0;
}

void kern_get_health(lantern_health_t *out)
{
    if (!out) return;
    out->fw_id           = LANTERN_FW_ID_STR;
    out->cntvct_hz       = (uint32_t)S5II_CNTVCT_HZ;
    out->uptime_ms       = kern_time_ms();
    out->kheap_used      = lantern_kheap_used();
    out->kheap_total     = (uint32_t)LANTERN_KHEAP_SIZE;
    out->arena_peak      = lantern_arena_peak();
    out->reserved_dataset_count = 0;
    out->active_jobs     = kern_inst_active_job_count();
    out->last_commit_us  = kern_disp_last_commit_us();
    out->anchor_ok       = g_anchor_ok ? 1U : 0U;
    out->gr1_hidden      = kern_osal_is_gr1_hidden() ? 1U : 0U;
    out->tsk4302_hooked  = kern_input_is_hooked() ? 1U : 0U;
    out->home_active_ms  = g_home_active_ms;
    out->home_idle_ms    = g_home_idle_ms;
    out->runtime_degraded = g_runtime_degraded ? 1U : 0U;
}

uint32_t kern_view_generation(void)   { return g_view_generation; }
bool     kern_runtime_is_degraded(void) { return g_runtime_degraded; }
void     kern_runtime_clear_degraded(void) { g_runtime_degraded = false; }

void kern_home_record_budget(uint32_t dt_ms, bool is_idle)
{
    if (is_idle) g_home_idle_ms += dt_ms;
    else         g_home_active_ms += dt_ms;
}

uint32_t kern_home_active_ms(void) { return g_home_active_ms; }
uint32_t kern_home_idle_ms(void)   { return g_home_idle_ms; }

/* ---------- Least-Privilege Service Table Builder & A1 Contract Gate ---------- */
int kern_validate_module_contract(const lantern_module_t *m, uint32_t runtime_caps,
                                  char *err_buf, size_t err_cap)
{
    if (!m || !m->name || !m->start || !m->get_status) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Invalid module descriptor");
        return -22;
    }
    if (m->min_abi_major != LANTERN_SVC_ABI_MAJOR) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "ABI major mismatch (mod=%u rt=%u)",
                     (unsigned)m->min_abi_major, (unsigned)LANTERN_SVC_ABI_MAJOR);
        return -38;
    }
    if (m->min_abi_minor > LANTERN_SVC_ABI_MINOR) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "Module needs ABI v%u.%u > runtime v%u.%u",
                     (unsigned)m->min_abi_major, (unsigned)m->min_abi_minor,
                     (unsigned)LANTERN_SVC_ABI_MAJOR, (unsigned)LANTERN_SVC_ABI_MINOR);
        return -38;
    }
    uint32_t missing = m->svc_mask & ~runtime_caps;
    if (missing != 0U) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "Missing required services mask=0x%03x", (unsigned)missing);
        return -95;
    }
    if (err_buf && err_cap) err_buf[0] = '\0';
    return 0;
}

static void build_module_svc_table(lantern_svc_table_t *t, uint32_t mask, uint32_t runtime_caps)
{
    memset(t, 0, sizeof(*t));
    t->abi_major    = LANTERN_SVC_ABI_MAJOR;
    t->abi_minor    = LANTERN_SVC_ABI_MINOR;
    t->struct_size  = (uint32_t)sizeof(lantern_svc_table_t);
    t->runtime_caps = runtime_caps;
    t->granted_mask = mask & runtime_caps;

    t->time_ms      = kern_time_ms;
    t->cntvct       = lantern_cntvct;
    t->sleep_ms     = kern_sleep_ms;
    t->log_msg      = lantern_log_printf;
    t->get_health   = kern_get_health;
    t->get_settings = kern_get_settings;
    t->get_theme    = kern_get_theme;

    if (mask & LANTERN_SVC_DISP) {
        t->disp_acquire      = kern_disp_acquire;
        t->disp_commit       = kern_disp_commit;
        t->disp_release      = kern_disp_release;
        t->disp_clear        = kern_disp_clear;
        t->disp_fill_rect    = kern_disp_fill_rect;
        t->disp_draw_rect    = kern_disp_draw_rect;
        t->disp_draw_text    = kern_disp_draw_text;
        t->disp_draw_text_ex = kern_disp_draw_text_ex;
        t->disp_probe        = kern_disp_own_probe;
        t->disp_own_set      = kern_disp_own_set;
        t->disp_probe_log    = kern_disp_own_log;
        t->disp_plane_set    = select_display_plane;
        t->disp_plane_status = kern_disp_plane_status;
        t->disp_plane_variant = kern_disp_plane_variant;
        t->disp_ui_measure   = kern_disp_ui_measure;
        t->disp_ui_text      = kern_disp_ui_text;
        t->disp_ui_text_right = kern_disp_ui_text_right;
        t->disp_ui_icon      = kern_disp_ui_icon;
    }
    if (mask & LANTERN_SVC_INPUT) {
        t->input_poll      = kern_input_pop;
        t->input_held_mask = kern_input_held_mask;
        t->input_flush     = kern_input_flush;
        t->input_raw_banks       = kern_input_raw_banks;
        t->input_rec_learn_start = kern_input_learn_rec_start;
        t->input_rec_learn_state = kern_input_learn_rec_state;
        t->input_rec_learn_stop  = kern_input_learn_rec_stop;
        t->input_census          = kern_input_census;
    }
    if (mask & LANTERN_SVC_FILE_READ) {
        t->file_read      = kern_osal_file_read;
        t->file_read_prog = kern_osal_file_read_prog;
    }
    if (mask & LANTERN_SVC_FILE_WRITE) {
        t->file_write    = kern_osal_file_write;
        t->file_open     = kern_osal_file_open;
        t->file_write_fd = kern_osal_file_write_fd;
        t->file_seek     = kern_osal_file_seek;
        t->file_sync     = kern_osal_file_sync;
        t->file_close    = kern_osal_file_close;
        t->file_append   = kern_osal_file_append;
    }
    if (mask & LANTERN_SVC_CAPTURE) {
        /* Strip batch D: only the memory snapshot remains live here. */
        t->capture_memsnap          = kern_inst_memsnap;
        t->capture_memsnap_field    = kern_inst_memsnap_field;
    }
    if (mask & LANTERN_SVC_JOBS) {
        t->job_count = kern_inst_job_count;
        t->job_get   = kern_inst_job_get;
        t->job_find  = kern_inst_job_find;
    }
    if (mask & LANTERN_SVC_SETTINGS) {
        t->settings_apply   = kern_apply_settings;
        t->settings_save_sd = kern_settings_save_sd;
    }
}

/* ---------- Module Registry & Lifecycle ---------- */
uint32_t kern_module_count(void) { return LANTERN_MOD_COUNT; }

const lantern_module_t *kern_module_get(uint32_t idx)
{
    if (idx >= LANTERN_MOD_COUNT) return NULL;
    return g_modules[idx];
}

mod_status_t kern_module_status(uint32_t idx)
{
    if (idx >= LANTERN_MOD_COUNT) return MOD_FAILED;
    return g_modules[idx]->get_status();
}

const char *kern_module_summary(uint32_t idx)
{
    if (idx >= LANTERN_MOD_COUNT) return "";
    return g_modules[idx]->get_summary ? g_modules[idx]->get_summary() : "";
}

const char *kern_module_last_error(uint32_t idx)
{
    if (idx >= LANTERN_MOD_COUNT) return "";
    return g_mod_last_err[idx];
}

static void finish_active_module(void)
{
    if (g_active_mod_idx >= LANTERN_MOD_COUNT)
        return;

    const lantern_module_t *m = g_modules[g_active_mod_idx];
    mod_status_t st = m->get_status();
    if (st == MOD_FAILED && m->get_summary) {
        strncpy(g_mod_last_err[g_active_mod_idx], m->get_summary(),
                sizeof(g_mod_last_err[0]) - 1);
        home_ui_set_banner(m->get_summary(), kern_get_theme()->err);
        g_err_count++;
    } else if (st == MOD_DEGRADED || st == MOD_RUNNING || st == MOD_STOPPING) {
        g_runtime_degraded = true;
        /* Crash-safe isolation: immediately close leaked SD handles */
        kern_osal_file_close_all();
        snprintf(g_mod_last_err[g_active_mod_idx], sizeof(g_mod_last_err[0]),
                 "DEGRADED: failed to settle on stop");
        home_ui_set_banner("Runtime DEGRADED: module failed settle deadline", kern_get_theme()->err);
        g_err_count++;
    }

    if (m->release) m->release();
    kern_disp_release();
    kern_input_flush();
    kern_input_clear_home_chord();
    if (g_os_visible) {
        /* Home owns every key: re-assert suppression and drop any Live
         * HUD consume mask left over from before the module ran, so a
         * direction key here can never leak to the stock side. */
        kern_input_set_consume(0U, 0U, 0U);
        kern_input_set_suppress((g_param0 & LANTERN_PARAM_NO_SUPPRESS) == 0UL);
    }

    /* A3/A4: Advance view generation without cancelling live background jobs! */
    g_view_generation++;

    lantern_log_printf("KERN: module '%s' returned to Home (status=%u view_gen=%u degraded=%u)\n",
                       m->name, (unsigned)st, (unsigned)g_view_generation,
                       g_runtime_degraded ? 1U : 0U);
    g_active_mod_idx = 0xFFFFFFFFU;
    if (g_os_visible) home_ui_render();
}

int kern_launch_module_adhoc(const lantern_module_t *m, uint32_t runtime_caps)
{
    if (g_runtime_degraded) {
        lantern_log_printf("KERN: adhoc launch refused — runtime DEGRADED\n");
        return -11;
    }
    char err_msg[96];
    int vrc = kern_validate_module_contract(m, runtime_caps, err_msg, sizeof(err_msg));
    if (vrc != 0) {
        /* A1: Fail BEFORE touching focus or display! */
        lantern_log_printf("KERN: contract rejected '%s': %s (rc=%d)\n",
                           (m && m->name) ? m->name : "<null>", err_msg, vrc);
        return vrc;
    }

    lantern_svc_table_t svc;
    build_module_svc_table(&svc, m->svc_mask, runtime_caps);
    int rc = m->start(&svc);
    if (rc != 0) {
        if (m->release) m->release();
        kern_disp_release();
        g_view_generation++;
        return rc;
    }

    /* Request stop and enforce A2 bounded settle deadline (4 ticks max). */
    if (m->request_stop) (void)m->request_stop();
    for (int step = 0; step < 4; step++) {
        mod_status_t st = m->get_status();
        if (st == MOD_IDLE || st == MOD_SETTLED || st == MOD_RECLAIMABLE ||
            st == MOD_RESULT_READY || st == MOD_FAILED) {
            break;
        }
        if (m->tick) (void)m->tick();
    }
    mod_status_t final_st = m->get_status();
    if (final_st == MOD_RUNNING || final_st == MOD_STOPPING || final_st == MOD_DEGRADED) {
        g_runtime_degraded = true;
        lantern_log_printf("KERN: adhoc '%s' missed settle deadline -> DEGRADED\n", m->name);
        if (m->release) m->release();
        kern_disp_release();
        g_view_generation++;
        return -110;
    }

    if (m->release) m->release();
    kern_disp_release();
    g_view_generation++;
    return 0;
}

int kern_launch_module(uint32_t idx)
{
    if (idx >= LANTERN_MOD_COUNT) return -1;
    if (g_active_mod_idx != 0xFFFFFFFFU) return -2;

    const lantern_module_t *m = g_modules[idx];

    if (g_runtime_degraded) {
        snprintf(g_mod_last_err[idx], sizeof(g_mod_last_err[idx]),
                 "Refused: runtime DEGRADED");
        home_ui_set_banner("Runtime DEGRADED — recover/reboot before relaunch", kern_get_theme()->err);
        lantern_log_printf("KERN: refused '%s' launch (runtime DEGRADED)\n", m->name);
        return -11;
    }

    /* A1: Validate ABI version & required services BEFORE grabbing focus/display */
    int vrc = kern_validate_module_contract(m, LANTERN_SVC_ALL_KNOWN,
                                            g_mod_last_err[idx], sizeof(g_mod_last_err[idx]));
    if (vrc != 0) {
        home_ui_set_banner(g_mod_last_err[idx], kern_get_theme()->err);
        g_err_count++;
        lantern_log_printf("KERN: contract rejected '%s': %s\n", m->name, g_mod_last_err[idx]);
        return vrc;
    }

    g_mod_last_err[idx][0] = '\0';
    kern_input_flush();
    kern_input_clear_home_chord();

    lantern_log_printf("KERN: launching module[%u] '%s' (abi=%u.%u svc_mask=0x%03x)\n",
                       (unsigned)idx, m->name, (unsigned)m->min_abi_major,
                       (unsigned)m->min_abi_minor, (unsigned)m->svc_mask);

    uint32_t t_start = kern_time_ms();
    int rc = m->start(&g_mod_svcs[idx]);
    uint32_t t_took = kern_time_ms() - t_start;
    if (rc != 0) {
        const char *msg = (m->get_summary && m->get_summary()[0]) ? m->get_summary() : "Module start failed";
        strncpy(g_mod_last_err[idx], msg, sizeof(g_mod_last_err[idx]) - 1);
        home_ui_set_banner(msg, kern_get_theme()->err);
        g_err_count++;
        if (m->release) m->release();
        kern_disp_release();
        kern_input_flush();
        lantern_log_printf("KERN: module '%s' start failed rc=%d after %u ms (%s)\n", m->name, rc,
                           (unsigned)t_took, msg);
        home_ui_render();
        return rc;
    }

    lantern_log_printf("KERN: module '%s' started in %u ms\n", m->name, (unsigned)t_took);
    g_active_mod_idx = idx;
    return 0;
}

int kern_stop_active_module(void)
{
    if (g_active_mod_idx >= LANTERN_MOD_COUNT)
        return 0;
    const lantern_module_t *m = g_modules[g_active_mod_idx];
    if (m->request_stop) (void)m->request_stop();
    for (int step = 0; step < 4; step++) {
        mod_status_t st = m->get_status();
        if (st == MOD_IDLE || st == MOD_SETTLED || st == MOD_RECLAIMABLE ||
            st == MOD_RESULT_READY || st == MOD_FAILED) {
            break;
        }
        if (m->tick) (void)m->tick();
    }
    finish_active_module();
    return 0;
}

void kern_request_rec_exit(void)
{
    kern_request_shutdown();
}

void kern_request_shutdown(void)   { g_shutdown_req = true; }
bool kern_shutdown_requested(void) { return g_shutdown_req; }

/* ---------- Status Page & USB RIG! Command Channel ---------- */
static void update_status_page(void)
{
    if (!g_status) return;
    g_status->heartbeat        = g_heartbeat;
    g_status->uptime_ms        = kern_time_ms();
    g_status->active_mod_id    = g_active_mod_idx;
    g_status->active_mod_state = (g_active_mod_idx < LANTERN_MOD_COUNT)
                               ? (uint32_t)g_modules[g_active_mod_idx]->get_status() : 0U;
    g_status->active_jobs      = kern_inst_active_job_count();
    g_status->total_jobs       = kern_inst_job_count();
    g_status->log_len          = lantern_log_length();
    g_status->loaded_size      = g_loaded_bytes;
    g_status->param0           = (uint32_t)g_param0;
    g_status->kheap_used       = lantern_kheap_used();
    g_status->arena_peak       = lantern_arena_peak();
    g_status->gr1_hidden       = kern_osal_is_gr1_hidden() ? 1U : 0U;
    g_status->tsk4302_hooked   = kern_input_is_hooked() ? 1U : 0U;
    g_status->anchor_audit_ok  = g_anchor_ok ? 1U : 0U;
    g_status->err_count         = g_err_count;
    g_status->home_active_ms    = g_home_active_ms;
    g_status->home_idle_ms      = g_home_idle_ms;
    g_status->runtime_degraded  = g_runtime_degraded ? 1U : 0U;

}

void kern_status_refresh(void)
{
    g_heartbeat++;
    update_status_page();
}

static void poll_usb_rig_cmd(void)
{
    if (!g_cmd || g_cmd->magic != LANTERN_CMD_MAGIC) return;
    uint32_t seq = g_cmd->seq;
    if (seq == g_cmd->ack_seq) return;

    uint32_t cmd = g_cmd->cmd, arg0 = g_cmd->arg0, arg1 = g_cmd->arg1;
    char out[1024];
    out[0] = '\0';
    int rc = 0;

    switch ((lantern_rig_cmd_t)cmd) {
        case RIG_CMD_MOD_LIST: {
            size_t p = 0;
            for (uint32_t i = 0; i < LANTERN_MOD_COUNT && p + 64 < sizeof(out); i++) {
                p += (size_t)snprintf(out + p, sizeof(out) - p, "%u:%s:cat=%u:st=%u:mask=0x%03x\n",
                                      (unsigned)i, g_modules[i]->name, (unsigned)g_modules[i]->category,
                                      (unsigned)g_modules[i]->get_status(), (unsigned)g_modules[i]->svc_mask);
            }
            break;
        }
        case RIG_CMD_MOD_LAUNCH:
            rc = kern_launch_module(arg0);
            snprintf(out, sizeof(out), "{\"cmd\":\"mod.launch\",\"id\":%u,\"rc\":%d}", (unsigned)arg0, rc);
            break;
        case RIG_CMD_MOD_STOP:
            rc = kern_stop_active_module();
            snprintf(out, sizeof(out), "{\"cmd\":\"mod.stop\",\"rc\":%d}", rc);
            break;
        case RIG_CMD_JOB_LIST: {
            uint32_t n = kern_inst_job_count();
            size_t p = (size_t)snprintf(out, sizeof(out), "jobs=%u active=%u\n",
                                        (unsigned)n, (unsigned)kern_inst_active_job_count());
            uint32_t start = (n > 8) ? (n - 8) : 0;
            for (uint32_t i = start; i < n && p + 80 < sizeof(out); i++) {
                lantern_job_t j;
                if (kern_inst_job_get(i, &j)) {
                    p += (size_t)snprintf(out + p, sizeof(out) - p, "#%u st=%u rc=%d %s\n",
                                          (unsigned)j.id, (unsigned)j.state, (int)j.result_code, j.detail);
                }
            }
            break;
        }
        case RIG_CMD_JOB_RESULT: {
            lantern_job_t j;
            if (kern_inst_job_find(arg0, &j)) {
                snprintf(out, sizeof(out), "#%u kind=%u st=%u rc=%d bytes=%u %s",
                         (unsigned)j.id, (unsigned)j.kind, (unsigned)j.state,
                         (int)j.result_code, (unsigned)j.bytes_written, j.detail);
            } else {
                rc = -2;
                snprintf(out, sizeof(out), "job #%u not found", (unsigned)arg0);
            }
            break;
        }
        case RIG_CMD_KEY_EVENT:
            kern_input_inject((lantern_btn_t)arg0, arg1 != 0);
            snprintf(out, sizeof(out), "key btn=%u pressed=%u", (unsigned)arg0, (unsigned)arg1);
            break;
        case RIG_CMD_INJECT_EXPORT_FAIL:
            kern_osal_set_inject_export_fail(arg0 != 0);
            snprintf(out, sizeof(out), "inject_export_fail=%u", (unsigned)(arg0 != 0));
            break;
        case RIG_CMD_RECOVERY_AUDIT: {
            lantern_health_t h;
            kern_get_health(&h);
            snprintf(out, sizeof(out),
                     "{\"os\":\"%s\",\"fw\":\"%s\",\"anchor_ok\":%u,\"gr1_hidden\":%u,\"tsk4302\":%u,\"uptime_ms\":%u}",
                     LANTERN_VERSION_STR, h.fw_id, (unsigned)h.anchor_ok, (unsigned)h.gr1_hidden,
                     (unsigned)h.tsk4302_hooked, (unsigned)h.uptime_ms);
            break;
        }
        case RIG_CMD_QUIT:
            g_settings.keep_boot_hook = 0U;
            if (arg0 == 1U) kern_request_rec_exit();
            else kern_request_shutdown();
            snprintf(out, sizeof(out), "{\"shutdown\":true,\"keep_hook\":0}");
            break;
        default:
            rc = -22;
            snprintf(out, sizeof(out), "{\"error\":\"unknown cmd\",\"cmd\":%u}", (unsigned)cmd);
            break;
    }

    size_t olen = strlen(out);
    if (olen >= sizeof(g_cmd->result_buf)) olen = sizeof(g_cmd->result_buf) - 1;
    for (size_t i = 0; i < olen; i++) g_cmd->result_buf[i] = out[i];
    g_cmd->result_buf[olen] = '\0';
    g_cmd->result_len = (uint32_t)olen;
    g_cmd->result_rc  = rc;
    if (g_status) {
        g_status->last_cmd_seq = seq;
        g_status->last_cmd_rc  = rc;
    }
    g_cmd->ack_seq = seq;
}

/* ---------- Single Cooperative Shell/Kernel Step ---------- */
/* ---------- Session log on the card ----------
 * Each boot writes \DATA\LBLOGn.TXT (n = 0..9, kept in \DATA\LBLOG.SEQ), so the
 * last ten sessions survive, including one that ended in a crash: new log text
 * is appended every 3 s from the main loop. */
#define LOG_FILE_MAX_BYTES  (2U * 1024U * 1024U)
#define LOG_FLUSH_TICKS     (1ULL * S5II_CNTVCT_HZ)
static char     g_logf_path[24];
static char     g_logf_buf[32768];
static uint64_t g_logf_done   = 0;   /* log bytes (since boot) already on the card */
static uint64_t g_logf_last_t = 0;
static uint32_t g_logf_bytes  = 0;
static uint8_t  g_logf_errors = 0;
static int      g_logf_fd     = -1;  /* own handle: the broker's append cache serves modules */

static int logf_append(const void *src, size_t n)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        if (g_logf_fd < 1) {
            g_logf_fd = kern_osal_file_open(g_logf_path, LANTERN_FMODE_APPEND, NULL, 0);
            if (g_logf_fd < 1) { g_logf_fd = -1; return -5; }
        }
        size_t wrote = 0;
        int rc = kern_osal_file_write_fd(g_logf_fd, src, n, &wrote);
        if (rc == 0 && wrote == n) return kern_osal_file_sync(g_logf_fd);
        /* The handle may have been closed under us (close_all): reopen once. */
        (void)kern_osal_file_close(g_logf_fd);
        g_logf_fd = -1;
    }
    return -6;
}

static void logf_close(void)
{
    if (g_logf_fd >= 1) (void)kern_osal_file_close(g_logf_fd);
    g_logf_fd = -1;
}

void kern_log_open_sd(void)
{
    char seq_txt[8] = { 0 };
    size_t got = 0;
    uint32_t seq = 0;
    if (kern_osal_file_read("\\DATA\\LBLOG.SEQ", seq_txt, sizeof(seq_txt) - 1U, &got) == 0 && got > 0U) {
        seq_txt[got] = '\0';
        seq = (parse_u32_simple(seq_txt) + 1U) % 10U;
    }
    snprintf(seq_txt, sizeof(seq_txt), "%u\n", (unsigned)seq);
    (void)kern_osal_file_write("\\DATA\\LBLOG.SEQ", seq_txt, strlen(seq_txt), NULL, 0);

    snprintf(g_logf_path, sizeof(g_logf_path), "\\DATA\\LBLOG%u.TXT", (unsigned)seq);
    int n = snprintf(g_logf_buf, sizeof(g_logf_buf), "=== %s session log %u ===\n",
                     LANTERN_VERSION_STR, (unsigned)seq);
    /* A fresh file (write truncates); later text is appended. */
    if (kern_osal_file_write(g_logf_path, g_logf_buf, (size_t)n, NULL, 0) != 0) {
        g_logf_path[0] = '\0';
        return;
    }
    g_logf_bytes  = (uint32_t)n;
    g_logf_done   = 0;
    g_logf_errors = 0;
    lantern_log_printf("LOG: this session is saved to %s\n", g_logf_path);
    kern_log_flush_sd(true);
}

void kern_log_flush_sd(bool force)
{
    if (!g_logf_path[0]) return;
    uint64_t now = lantern_cntvct();
    if (!force && now - g_logf_last_t < LOG_FLUSH_TICKS) return;
    g_logf_last_t = now;
    for (int i = 0; i < 64; i++) {
        uint64_t skipped = 0;
        size_t n = lantern_log_copy_since(g_logf_done, g_logf_buf, sizeof(g_logf_buf), &skipped);
        if (skipped > 0ULL) {
            char note[80];
            int m = snprintf(note, sizeof(note), "\n[%llu B of log left RAM before reaching the card]\n",
                             (unsigned long long)skipped);
            (void)logf_append(note, (size_t)m);
            g_logf_done += skipped;
        }
        if (n == 0U) break;
        if (g_logf_bytes + n > LOG_FILE_MAX_BYTES) {
            static const char k_full[] = "\n[session log reached 2 MiB: stopped here]\n";
            (void)logf_append(k_full, sizeof(k_full) - 1U);
            logf_close();
            g_logf_path[0] = '\0';
            return;
        }
        if (logf_append(g_logf_buf, n) != 0) {
            if (++g_logf_errors >= 3U) { logf_close(); g_logf_path[0] = '\0'; } /* card gone: stop trying */
            return;
        }
        g_logf_errors = 0;
        g_logf_done  += n;
        g_logf_bytes += (uint32_t)n;
    }
    /* Close after each flush so no DFS handle stays dangling open if power is cut unexpectedly. */
    logf_close();
}

bool kern_step_once(void)
{
    g_heartbeat++;
    /* 分段落卡：每秒无条件落卡，不再因后台诊断延迟把中段日志
     * 挤出 56KiB RAM 环。 */
    kern_log_flush_sd(false);
    kern_input_poll_hw();
    kern_input_log_drain();
    {   /* OSD/BATT/MODE 独立主循环 200ms 采样：DISP 纯原厂、菜单
         * 让行、控制中心打开时都采，不再挂绘制路径。 */
        static uint32_t last_osd_ms;
        static bool osd_started;
        uint32_t now = kern_time_ms();
        if ((kern_live_hud_active() || g_hud_yielded) &&
            (!osd_started || (int32_t)(now - last_osd_ms) >= 200)) {
            osd_started = true;
            last_osd_ms = now;
            kern_inst_shadow_log_tick();
        }
    }
    poll_usb_rig_cmd();

    if (g_warm_apply_pending && kern_time_ms() >= 1000U) {
        g_warm_apply_pending = false;
        /* Warm-resumed session: only now touch the stub cave. keep=0
         * disarms it, so the next power cycle boots straight to stock. */
        kern_warm_boot_set(g_settings.keep_boot_hook != 0U);
    }

    if (g_duration_ms > 0 && kern_time_ms() >= g_duration_ms) {
        lantern_log_printf("KERN: duration timer reached (%u ms), shutting down\n",
                           (unsigned)g_duration_ms);
        g_shutdown_req = true;
    }

    if (g_shutdown_req) {
        if (g_active_mod_idx < LANTERN_MOD_COUNT)
            kern_stop_active_module();
        update_status_page();
        return false;
    }

    /* v0.5: Reliable customizable OS Toggle (Show/Hide <-> Camera Passthrough) */
    if (kern_input_take_toggle()) {
        uint32_t start = kern_time_ms();
        kern_os_set_visible(!g_os_visible);
        lantern_log_printf("INPUT: toggle -> %s in %u ms, hook=%u plane=%u\n",
                           g_os_visible ? "UI" : "camera", (unsigned)(kern_time_ms() - start),
                           (unsigned)kern_input_is_hooked(), (unsigned)kern_disp_plane_active());
    }

    if (!g_os_visible) {
        hud_stock_menu_tick();
        if (kern_live_hud_active()) {
            kern_live_hud_tick();
            /* GR1 常放行（对焦/检测格），不再每 tick 强制隐藏。 */
            kern_disp_plane_tick(kern_disp_get_backbuf());
        } else if (!g_hud_yielded && !(g_settings.background_diag & LBG_NO_DOT)) {
            /* Fallback when no LCD commits have arrived (never over the stock menu). */
            kern_disp_ready_dot();
        }
        update_status_page();
        return !g_shutdown_req;
    }

    if (g_active_mod_idx < LANTERN_MOD_COUNT) {
        const lantern_module_t *m = g_modules[g_active_mod_idx];
        if (kern_input_home_chord_triggered()) {
            kern_input_clear_home_chord();
            lantern_log_printf("KERN: Home chord triggered while in '%s'\n", m->name);
            kern_stop_active_module();
        } else {
            bool keep = m->tick ? m->tick() : false;
            mod_status_t st = m->get_status();
            if (!keep || st == MOD_IDLE || st == MOD_RESULT_READY || st == MOD_FAILED) {
                finish_active_module();
            }
        }
    } else {
        if (kern_input_home_chord_triggered())
            kern_input_clear_home_chord();
        uint32_t now_ms = kern_time_ms();
        uint32_t dt_ms  = (now_ms >= g_last_step_ms) ? (now_ms - g_last_step_ms) : 0U;
        if (dt_ms > 500U) dt_ms = 500U;
        g_last_step_ms = now_ms;
        kern_home_record_budget(dt_ms, home_ui_is_idle());
        home_ui_tick();
    }

    if (g_shutdown_req) return false;
    /* Keep stock GR1/GR2 overlays (AF boxes, peaking, camera OSD) hidden every tick (<0.2 us) */
    if (g_settings.hide_gr1) {
        kern_osal_disp_keep_gr1_hidden();
    }

    /* Zero-tear 6-point sentinel anti-clear check: restores ONLY a Port-2 buffer
     * that the stock ~2 Hz clearer or HUD overdrew! */
    kern_disp_anti_clear_tick();
    /* Stable display: post a frame a commit had to leave, or repaint GR0 when the plane lets go */
    kern_disp_plane_tick(kern_disp_get_backbuf());

    update_status_page();
    return !g_shutdown_req;
}

/* ---------- Boot Safety Audit & Init ---------- */
static void boot_anchor_audit(void)
{
#ifndef LANTERN_HOST_TEST
    uint32_t w_op66  = *(volatile uint32_t *)S5II_OP66_HANDLER_VA;
    uint32_t w_sitea = *(volatile uint32_t *)S5II_TSK4302_IN_VA;
    uint32_t w_siteb = *(volatile uint32_t *)S5II_TSK4302_SITE_B_VA;
    g_anchor_ok = (w_op66 == S5II_OP66_HANDLER_STOCK &&
                   w_sitea == S5II_TSK4302_IN_STOCK &&
                   w_siteb == S5II_TSK4302_SITE_B_STOCK);
    lantern_log_printf("AUDIT: op66=0x%08x siteA=0x%08x siteB=0x%08x -> %s\n",
                       (unsigned)w_op66, (unsigned)w_sitea, (unsigned)w_siteb,
                       g_anchor_ok ? "PASS" : "WARN");
#else
    g_anchor_ok = true;
#endif
}

void lantern_kernel_boot_common(uint64_t loaded_bytes, uint64_t param0)
{
    g_loaded_bytes    = (uint32_t)loaded_bytes;
    g_param0          = param0;
    g_bg_mode         = (param0 & LANTERN_PARAM_BG_MODE) != 0;
    g_active_mod_idx  = 0xFFFFFFFFU;
    g_shutdown_req    = false;
    g_shell_done      = false;
    g_heartbeat       = 0;
    g_err_count        = 0;
    g_last_refresh_ms  = 0;
    g_view_generation  = 1;
    g_runtime_degraded = false;
    g_home_active_ms   = 0;
    g_home_idle_ms     = 0;
    g_last_step_ms     = 0;

    /* Initialize default settings from boot param0 */
    g_os_visible    = true;
    g_plane_resume  = false;
    g_first_return  = true;
    memset(&g_settings, 0, sizeof(g_settings));
    g_settings.hide_gr1          = (param0 & LANTERN_PARAM_HIDE_GR1) ? 1U : 0U;
    g_settings.ui_large_font     = 1U;
    g_settings.theme_id          = LTHEME_SLATE_MONO;
    g_settings.home_chord_mode   = LCHORD_BOTH;
#ifndef LANTERN_HOST_TEST
    g_settings.stable_display    = 1U; /* plane 0x15 stable display: zero GR0/live-view flicker on LCD */
    g_settings.live_hud          = 1U; /* default camera screen: Live HUD on plane 0x15 */
#else
    g_settings.stable_display    = 0U;
    g_settings.live_hud          = 0U; /* host tests enable it explicitly */
#endif
    g_settings.hud_lang          = LHUD_LANG_AUTO;
    g_settings.hud_theme         = LHUD_THEME_REF;
    g_settings.auto_shutdown_min = 0U;
    g_settings.bg_mode           = LBG_SOLID_BLACK;   /* 0x01 100% opaque black default! */
    g_settings.accent_override   = LACCENT_DEFAULT;
    g_settings.toggle_hotkey     = LTOGGLE_AFON_HOLD; /* Hold AF-ON 0.5s (dedicated thumb button!) */
    g_settings.keep_boot_hook    = 0U;                /* 止血默认关：关机重启直接原厂，设置里手动开才武装 */
    g_settings.rec_bank          = 0U;
    g_settings.rec_mask          = 0x00000800U;             /* until learned in Settings */
    rebuild_active_theme();

    uint32_t dur_sec = (uint32_t)(param0 & LANTERN_PARAM_DUR_MASK);
    if (dur_sec > 3600U) dur_sec = 3600U;
    g_duration_ms = dur_sec * 1000U;

#ifndef LANTERN_HOST_TEST
    lantern_libc_init(LANTERN_KHEAP_BASE, LANTERN_KHEAP_SIZE,
                      LANTERN_ARENA_BASE, LANTERN_ARENA_SIZE,
                      LANTERN_LOG_UNCACHED, LANTERN_LOG_SIZE);
    g_status = (lantern_status_page_t *)LANTERN_STATUS_UNCACHED;
    g_cmd    = (lantern_cmd_page_t *)LANTERN_CMD_UNCACHED;
    kern_disp_init((uint8_t *)LANTERN_DISP_BACKBUF_BASE);
    kern_inst_init((void *)LANTERN_DATASET_BASE, LANTERN_DATASET_SIZE,
                   (void *)LANTERN_EXPORT_BASE, LANTERN_EXPORT_SIZE,
                   (void *)LANTERN_FRAME_POOL_BASE, LANTERN_FRAME_POOL_SIZE);
#else
    lantern_libc_init(0, LANTERN_KHEAP_SIZE, 0, LANTERN_ARENA_SIZE, 0, LANTERN_LOG_SIZE);
    g_status = &g_host_status;
    g_cmd    = &g_host_cmd;
    kern_disp_init(g_host_backbuf);
    kern_inst_init(g_host_dataset_mem, sizeof(g_host_dataset_mem),
                   g_host_export_mem, sizeof(g_host_export_mem),
                   g_host_frame_pool, sizeof(g_host_frame_pool));
#endif

    memset(g_status, 0, sizeof(*g_status));
    g_status->magic = LANTERN_STATUS_MAGIC_RUN;
    if (g_cmd->magic != LANTERN_CMD_MAGIC) {
        memset(g_cmd, 0, sizeof(*g_cmd));
        g_cmd->magic = LANTERN_CMD_MAGIC;
    }
    /* A previous host session can leave an unacknowledged QUIT/command in the
     * retained CMD page.  Never execute stale host commands on a new boot. */
    g_cmd->magic       = LANTERN_CMD_MAGIC;
    g_cmd->seq         = 0;
    g_cmd->ack_seq     = 0;
    g_cmd->cmd         = 0;
    g_cmd->payload_len = 0;
    g_cmd->result_len  = 0;
    g_cmd->result_rc   = 0;

    g_boot_ticks = lantern_cntvct();
    lantern_log_printf("=== %s (%s) boot loaded=%u param0=0x%x bg=%d ===\n",
                       LANTERN_VERSION_STR, LANTERN_FW_ID_STR,
                       (unsigned)loaded_bytes, (unsigned)param0, g_bg_mode ? 1 : 0);

    boot_anchor_audit();

    for (uint32_t i = 0; i < LANTERN_MOD_COUNT; i++) {
        build_module_svc_table(&g_mod_svcs[i], g_modules[i]->svc_mask, LANTERN_SVC_ALL_KNOWN);
        g_mod_last_err[i][0] = '\0';
    }

    bool start_hidden = (param0 & LANTERN_PARAM_START_HIDDEN) != 0UL;
    kern_osal_init(g_bg_mode);
    if (!start_hidden && g_settings.hide_gr1)
        (void)kern_osal_disp_hide_gr1();

    kern_input_init(param0);
    kern_input_set_chord_mode(g_settings.home_chord_mode);
    kern_input_set_toggle_mode(g_settings.toggle_hotkey);
    if (kern_input_set_rec_button(g_settings.rec_bank, g_settings.rec_mask) != 0) {
        g_settings.rec_bank = 0U;
        g_settings.rec_mask = 0x00000800U;
        (void)kern_input_set_rec_button(0U, 0x00000800U);
    }
    if (!start_hidden) {
        /* Show what is happening while the card is read. */
        const lantern_theme_t *th = kern_get_theme();
        kern_disp_clear(th->bg);
        kern_disp_draw_text_ex(16, 12, LANTERN_VERSION_STR, th->fg, LCOL_TRANSP, 2, 2);
        kern_disp_ui_text(28, 210, "正在加载设置...", th->fg, LUI_FONT_LG);
        kern_disp_commit();
    }
    /* Auto-load saved user config from \DATA\BULBCFG.TXT if present on SD card */
    g_boot_cfg_loading = true;
    (void)kern_settings_load_sd();
    g_boot_cfg_loading = false;
    kern_log_open_sd();
    g_warm_apply_pending = false;
    if (start_hidden) {
        /* Booted via warm_osal_entry inside 0x1_0F93_7600: keep the
         * already-armed stub untouched during lantern_main() and defer
         * applying keep_boot_hook (upgrade or disarm) to LBGOS +1 s. */
        g_warm_armed = true;
        g_warm_apply_pending = true;
        lantern_log_printf("WARM: resumed via stage-1 warm auto-start (keep_boot_hook=%u)\n",
                           (unsigned)g_settings.keep_boot_hook);
    } else {
        /* keep=0 also disarms a stub left armed by an earlier session,
         * so power off/on goes straight to the stock camera. */
        kern_warm_boot_set(g_settings.keep_boot_hook != 0U);
    }
    home_ui_init();
    /* Default camera screen: start straight in the Live HUD (Live HUD + Stable Display on). */
    bool auto_hud = !start_hidden && g_settings.live_hud && g_settings.stable_display;
    if (start_hidden || auto_hud) {
        kern_os_set_visible(false);
    } else {
#ifndef LANTERN_HOST_TEST
        if (g_settings.stable_display && !kern_disp_plane_active()) {
            kern_disp_stage_frame(true);
            home_ui_render();
            kern_disp_stage_frame(false);
            if (kern_disp_plane_set(true) != 0) {
                g_settings.stable_display = 0U;
                kern_disp_repaint_port2_all();
            }
        } else
#endif
        {
            home_ui_render();
        }
    }

    update_status_page();
}

void lantern_kernel_teardown_common(bool is_bg_task)
{
    if (kern_live_hud_active()) kern_live_hud_exit();
    lantern_log_printf("KERN: ordered teardown starting\n");
    kern_log_flush_sd(true);
    kern_disp_ready_stop();
    if (g_active_mod_idx < LANTERN_MOD_COUNT)
        kern_stop_active_module();
    kern_inst_cancel_pending_jobs();
    lantern_log_printf("EXIT: restoring camera display\n");
    kern_log_flush_sd(true);
    kern_osal_file_close_all();
    lantern_log_printf("EXIT: settings released, restoring display\n");
    kern_log_flush_sd(true);
    /* Match the normal hand-back order. Finish display work while
     * inputs are still suppressed, then let the stock UI redraw. */
    kern_disp_clear(LCOL_TRANSP);
    kern_disp_plane_shutdown();
    kern_disp_own_shutdown();
    kern_disp_clear_port2_transparent();
    (void)kern_osal_disp_restore_gr1();
    lantern_log_printf("EXIT: display released, restoring input\n");
    kern_log_flush_sd(true);
    kern_input_shutdown(is_bg_task);
    lantern_arena_reset();

    /* Explicit Exit to Stock OS always disarms the stage-1 warm auto-start hook.
     * Normal power-switch OFF -> ON bypasses this exit path so the armed hook stays active. */
    kern_warm_boot_set(false);

    if (g_status) {
        g_status->exit_code = 0;
        g_status->magic     = LANTERN_STATUS_MAGIC_EXIT;
        update_status_page();
    }
    lantern_log_printf("KERN: clean shutdown complete (uptime=%u ms)\n",
                       (unsigned)kern_time_ms());
    kern_log_flush_sd(true);
    logf_close();
}

/* 降耗第二步（2026-12-21）：拍摄态（OS 隐藏、Live HUD）主循环
 * 睡眠 25->50 ms，唤醒次数减半。按键不丢靠钩子键位快照入环
 * （kern_input.c），响应延迟上限 50 ms + 一轮处理；OS 可见时
 * 仍 2 ms 保 anti-clear 节奏，不动。 */
uint32_t kern_shell_sleep_ms(bool os_visible)
{
    return os_visible ? 2U : 50U;
}

#ifndef LANTERN_HOST_TEST
static void lantern_shell_task_entry(int32_t stacd, void *exinf)
{
    (void)stacd;
    (void)exinf;
    while (kern_step_once()) {
        kern_sleep_ms(kern_shell_sleep_ms(g_os_visible));
    }
    if (g_bg_mode) {
        lantern_kernel_teardown_common(true);
    }
    __atomic_store_n(&g_shell_done, true, __ATOMIC_RELEASE);
    tk_exd_tsk_fn exd = (tk_exd_tsk_fn)S5II_TK_EXD_TSK_VA;
    exd();
    while (1) {}
}

uint32_t lantern_main(uint64_t loaded_bytes, uint64_t param0)
{
    lantern_status_page_t *st = (lantern_status_page_t *)LANTERN_STATUS_UNCACHED;
    /* Only treat as already-running if TSK4302 is STILL hooked (normal power-switch
     * preserves DRAM st->magic via self-refresh while resetting TSK4302 to stock!). */
    if ((param0 & LANTERN_PARAM_BG_MODE) &&
        st->magic == LANTERN_STATUS_MAGIC_RUN &&
        *(volatile uint32_t *)S5II_TSK4302_IN_VA != S5II_TSK4302_IN_STOCK) {
        return 0xE002U;
    }

    lantern_kernel_boot_common(loaded_bytes, param0);

    lantern_T_CTSK ctsk;
    memset(&ctsk, 0, sizeof(ctsk));
    ctsk.exinf   = (void *)param0;
    ctsk.tskatr  = 0x00000043U;
    ctsk.task    = lantern_shell_task_entry;
    ctsk.itskpri = 120;
    ctsk.stksz   = 0;
    ctsk.sstksz  = 0x00020000;
    memcpy(ctsk.dsname, "LBGOS\0\0\0", 8);

    tk_cre_tsk_fn cre = (tk_cre_tsk_fn)S5II_TK_CRE_TSK_VA;
    tk_sta_tsk_fn sta = (tk_sta_tsk_fn)S5II_TK_STA_TSK_VA;
    int32_t tid = cre(&ctsk);
    if (tid <= 0) {
        lantern_kernel_teardown_common(false);
        st->magic     = LANTERN_STATUS_MAGIC_ERR;
        st->exit_code = (uint32_t)tid;
        return (uint32_t)tid;
    }

    st->shell_tskid = (uint32_t)tid;
    kern_osal_set_osal_loop_active(true);
    __asm__ volatile("dsb sy" ::: "memory");

    int32_t rc = sta(tid, 0);
    if (rc != 0) {
        kern_osal_set_osal_loop_active(false);
        lantern_kernel_teardown_common(false);
        st->magic     = LANTERN_STATUS_MAGIC_ERR;
        st->exit_code = (uint32_t)rc;
        return (uint32_t)rc;
    }

    if (g_bg_mode) {
        return (uint32_t)tid;
    }

    osal_dly_fn dly = (osal_dly_fn)S5II_OSAL_DLY_TSK_VA;
    while (!__atomic_load_n(&g_shell_done, __ATOMIC_ACQUIRE)) {
        kern_osal_osal_poll_once();
        dly(4U);
    }

    kern_osal_set_osal_loop_active(false);
    lantern_kernel_teardown_common(false);
    return 0U;
}
#endif
