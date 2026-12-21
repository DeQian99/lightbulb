/*
 * Lumix Lightbulb OS — Live HUD state/input (kernel/kern_live_hud.c)
 *
 * Camera Passthrough (Lightbulb hidden) normally hands the LCD back to the stock HUD.  With
 * "Live HUD" enabled, Lightbulb keeps display plane 0x15 and the LBUI baked-asset layer
 * (kern_hud_lbui.c, card assets \DATA\LBUI.BIN loaded whole into RAM) draws the shooting
 * interface over live view.  This file owns state, the readout provider, input routing,
 * the DISP stock/new-UI two-state switch and page state only; it draws nothing itself
 * (3.0 batch 2 deleted the CLUT drawing route).  Pages: 0 = control centre six tiles,
 * 1 = memory snapshot, PLAY flips pages.
 *
 *   - New UI: GR0 (Port-2 status bar) stays voted off by the plane, GR1 (AF/detect
 *     boxes) is passed through (GR1 放行, e8a60c4).  DISP switches persistently to
 *     pure stock (plane released, GR0+GR1 stock, only DISP consumed to switch back);
 *     DISP again returns to the new UI.  No 5 s peek, no 3 s boot peek.
 *   - Q opens/closes the control centre.  While it is open, the kernel consumes the
 *     navigation bits (dpad, joystick directions/press, SET/Q/DISP/PLAY) from the
 *     camera packets (kern_input_set_consume) and handles them here; closed, only
 *     Q/DISP are consumed and every direction passes to the stock camera.  All other
 *     buttons (shutter, AF-ON, REC, dials, touch, ...) still reach the stock camera.
 *     Per-bit routing is latched at the press edge in kern_input.c.
 *   - Missing/mismatched LBUI assets degrade to the stock UI: the HUD does not enter,
 *     GR1 is restored, no keys are consumed, and the degrade is logged.  There is no
 *     fallback drawing route and no black screen.
 *
 * Every unmapped readout shows "--" (never a sample value that could mask a real
 * low battery, full card or wrong exposure); the host test can inject a full state with
 * kern_live_hud_set_state().
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"

#define HUD_PAGE_COUNT 2U   /* 0 control centre, 1 snapshot */

/* Key masks consumed from k19 bank 0 while the HUD owns the key (see kern_input.c). */
#define K0_LEFT   0x00000001U
#define K0_RIGHT  0x00000002U
#define K0_UP     0x00000004U
#define K0_DOWN   0x00000008U
#define K0_SET    0x00000010U
#define K0_DISP   0x00000040U
#define K0_Q      0x00002000U
#define K0_PLAY   0x00000020U
#define HUD_CONSUME_CLOSED (K0_Q | K0_DISP)   /* Q = control centre, DISP = stock/new UI */
#define K2_NAV_JOY 0x0000001FU  /* joystick dirs + press (bank 2): same events as dpad */
#define HUD_CONSUME_OPEN   (K0_LEFT | K0_RIGHT | K0_UP | K0_DOWN | K0_SET | K0_DISP | K0_Q | K0_PLAY)

static bool     g_active;
static bool     g_stock_shown;  /* DISP two-state: pure stock, persistent (no peek timer) */
static bool     g_pulse_drawn;  /* 临时触摸脉冲已上屏标记（定位后移除） */
static bool     g_shutter_down;
static bool     g_rec_down;
/* Memory snapshot (temporary card on the control centre):
 * PLAY flips pages, LEFT/RIGHT cycle FIELD, UP/DOWN adjust VALUE,
 * SET saves. Labels keep the manifest spelling FIELD=/VALUE= so the
 * screen matches MEMSNnn.TXT. */
static uint32_t g_snap_field;
static uint32_t g_snap_val_idx[5] = { 11U, 4U, 8U, 6U, 79U };
static char     g_snap_msg[80];
static uint32_t g_snap_saved;
static bool     g_open;
static uint8_t  g_page;
static uint8_t  g_sel;
static uint32_t g_last_draw_ms;
/* 降耗第一步（2026-12-21）：去掉每秒无条件全帧重绘。全状态签名不变
 * 不提交；变化 50 ms 节流，拨轮快转合并、落定值 50 ms 内上屏。 */
#define HUD_REDRAW_MIN_MS 50U
#define HUD_APERTURE_REDRAW_MIN_MS HUD_REDRAW_MIN_MS
static lantern_hud_signature_t g_drawn_sig;
static bool g_drawn_sig_valid;
bool kern_live_hud_aperture_redraw_due(const char *drawn, const char *lens,
                                       uint32_t ms_since_draw)
{
    if (!drawn || !lens || !strcmp(drawn, lens)) return false;
    return ms_since_draw >= HUD_APERTURE_REDRAW_MIN_MS;
}
static uint8_t  g_last_confirm_btn;    /* SET / joystick-press coalescing */
static uint32_t g_last_confirm_ms;

/* Page-transition log (yun 2026-12-18): state changes only, never per
 * tick/frame, so volume is a handful of lines per interaction. */
uint8_t kern_live_hud_theme(void);
static void page_log(const char *what)
{
    lantern_log_printf("PAGE %s theme=%u page=%u open=%u stock=%u\n", what,
                       (unsigned)kern_live_hud_theme(), (unsigned)g_page, g_open ? 1U : 0U,
                       g_stock_shown ? 1U : 0U);
}

/* HUD-side toggles (control centre, Quick page) */
static bool     g_grid       = true;
static bool     g_af_frame   = true;
static bool     g_details    = true;

/* Host test / previews can inject a complete state; NULL returns to the camera provider. */
static bool     g_state_override;
static lantern_live_hud_state_t g_override_state;
static int8_t   g_lang_override = -1;   /* -1 auto, 0 English, 1 Chinese (tests) */
static bool     g_lang_zh;
static void hud_refresh_lang(void);
/* ---- basic-info provider: single wiring point for mode/AF/battery/
 * shots/detect. None of these fields is located yet, so all stay unknown
 * and render "--"; wire each field here as its readout is proven.
 * 明标（2026-12-21）：档位（曝光模式）与曝光补偿数值均未定位，
 * 保持 --；OSD +0x54 只是调整态候选、+0x60 是 ISO 重复字段、
 * 电量 state 只是掉格候选，三者单轮证据只进影子日志
 * （kern_hud_provider.c），不上屏、不反推格数/百分比。 ---- */
void kern_hud_info_provider(lantern_hud_info_t *out)
{
    if (!out) return;
    out->mode        = LHUD_MODE_UNKNOWN;
    out->af          = LHUD_AF_UNKNOWN;
    out->battery_pct = LHUD_BATTERY_UNKNOWN;
    out->battery_bars = LHUD_BATT_UNKNOWN;
    out->shots       = LHUD_SHOTS_UNKNOWN;
    out->detect      = LHUD_DETECT_UNKNOWN;
    out->iso_auto_state = LHUD_ISO_AUTO_UNKNOWN;
    out->ev_comp_thirds = 0;
    out->ev_comp_valid  = 0U;
    out->ev_comp_medium = LHUD_EV_MEDIUM_UNKNOWN;
    out->mm_thirds      = 0;
    out->mm_valid       = 0U;
}

static void hud_info_put(const char *s, char *out, size_t cap)
{
    if (!out || cap == 0U) return;
    snprintf(out, cap, "%s", s ? s : "--");
}

void kern_hud_info_format_mode(uint8_t mode, char *out, size_t cap)
{
    static const char *const names[LHUD_MODE_COUNT] = {
        "--", "P", "A", "S", "M", "iA"
    };
    hud_info_put(mode < LHUD_MODE_COUNT ? names[mode] : "--", out, cap);
}

void kern_hud_info_format_af(uint8_t af, char *out, size_t cap)
{
    static const char *const names[LHUD_AF_COUNT] = {
        "--", "AFC", "AFS", "MF", "AFA"
    };
    hud_info_put(af < LHUD_AF_COUNT ? names[af] : "--", out, cap);
}

void kern_hud_info_format_battery(uint8_t pct, char *out, size_t cap)
{
    if (!out || cap == 0U) return;
    if (pct > 100U) snprintf(out, cap, "--%%");
    else snprintf(out, cap, "%u%%", (unsigned)pct);
}

/* Battery bars: reserved display states only, no readout wired yet.
 * Unknown renders an empty gray outline and never blinks; 1 bar is amber;
 * red belongs to the red-blink state (and REC) only. */
uint8_t kern_live_hud_battery_segments(uint8_t bars)
{
    if (bars >= LHUD_BATT_1 && bars <= LHUD_BATT_5)
        return (uint8_t)(bars - LHUD_BATT_1 + 1U);
    if (bars == LHUD_BATT_RED_BLINK) return 1U;
    return 0U;
}

bool kern_live_hud_battery_blink_on(uint32_t ms)
{
    return ((ms / 500U) & 1U) == 0U;   /* approx 1 Hz */
}

uint8_t kern_live_hud_battery_color(uint8_t bars, uint8_t blink_on)
{
    if (bars == LHUD_BATT_RED_BLINK) return blink_on ? LCOL_RED : LCOL_DIM_GRAY;
    if (bars == LHUD_BATT_1) return LCOL_YELLOW;   /* amber */
    if (bars >= LHUD_BATT_2 && bars <= LHUD_BATT_5) return LCOL_WHITE;
    return LCOL_LTGRAY;   /* unknown / out of range */
}

void kern_hud_info_format_shots(uint32_t shots, char *out, size_t cap)
{
    if (!out || cap == 0U) return;
    if (shots == LHUD_SHOTS_UNKNOWN) snprintf(out, cap, "--");
    else snprintf(out, cap, "%u", (unsigned)shots);
}

void kern_hud_info_format_detect(uint8_t detect, char *out, size_t cap)
{
    hud_refresh_lang();
    static const char *const names_en[LHUD_DETECT_COUNT] = {
        "--", "NONE", "HUMAN", "ANIMAL", "CAR", "MOTORCYCLE", "TRAIN", "PLANE"
    };
    static const char *const names_zh[LHUD_DETECT_COUNT] = {
        "--", "无", "人", "动物", "汽车", "摩托车", "火车", "飞机"
    };
    const char *const *names = g_lang_zh ? names_zh : names_en;
    hud_info_put(detect < LHUD_DETECT_COUNT ? names[detect] : "--", out, cap);
}

/* ---- exposure scale model: compensation vs MM, mutually exclusive ---- */
uint8_t kern_hud_info_ev_scale_kind(const lantern_hud_info_t *info)
{
    if (!info) return LHUD_EV_UNKNOWN;
    if (info->mode == LHUD_MODE_M) {
        if (info->iso_auto_state == LHUD_ISO_MANUAL) return LHUD_EV_MM;
        if (info->iso_auto_state == LHUD_ISO_AUTO)   return LHUD_EV_COMP;
        return LHUD_EV_UNKNOWN;   /* M with unknown ISO state: show neither */
    }
    if (info->mode == LHUD_MODE_P || info->mode == LHUD_MODE_A ||
        info->mode == LHUD_MODE_S)
        return LHUD_EV_COMP;
    return LHUD_EV_UNKNOWN;
}

static int16_t hud_ev_comp_max_thirds(uint8_t medium)
{
    return medium == LHUD_EV_MEDIUM_VIDEO
               ? LHUD_EV_COMP_VIDEO_MAX_THIRDS : LHUD_EV_COMP_MAX_THIRDS;
}

bool kern_hud_info_ev_scale_value(const lantern_hud_info_t *info,
                                  int16_t *thirds_out)
{
    if (thirds_out) *thirds_out = 0;
    uint8_t kind = kern_hud_info_ev_scale_kind(info);
    if (kind == LHUD_EV_COMP) {
        if (!info->ev_comp_valid) return false;
        int16_t cap = hud_ev_comp_max_thirds(info->ev_comp_medium);
        if (info->ev_comp_thirds < -cap || info->ev_comp_thirds > cap)
            return false;   /* beyond manual cap for the medium */
        if (thirds_out) *thirds_out = info->ev_comp_thirds;
        return true;
    }
    if (kind == LHUD_EV_MM) {
        if (!info->mm_valid) return false;
        if (thirds_out) *thirds_out = info->mm_thirds;   /* range unverified */
        return true;
    }
    return false;
}

/* 1/3 steps to one decimal: 1->0.3, 2->0.7, 4->1.3, 5->1.7, ... */
static void hud_format_thirds(uint8_t kind, int16_t thirds,
                              char *out, size_t cap)
{
    int t = (int)thirds;
    int a = t < 0 ? -t : t;
    int tenths = (a * 10 + 1) / 3;
    const char *sign = t > 0 ? "+" : t < 0 ? "-" : "";
    snprintf(out, cap, "%s%s%d.%d", kind == LHUD_EV_MM ? "MM" : "",
             sign, tenths / 10, tenths % 10);
}

void kern_hud_info_format_ev_scale(const lantern_hud_info_t *info,
                                   char *out, size_t cap)
{
    if (!out || cap == 0U) return;
    int16_t thirds = 0;
    if (!kern_hud_info_ev_scale_value(info, &thirds)) {
        snprintf(out, cap, "--");
        return;
    }
    hud_format_thirds(kern_hud_info_ev_scale_kind(info), thirds, out, cap);
}

void kern_live_hud_ev_scale_text(const lantern_live_hud_state_t *st,
                                 char *out, size_t cap)
{
    if (!out || cap == 0U) return;
    if (!st || !st->ev_valid ||
        (st->ev_kind != LHUD_EV_COMP && st->ev_kind != LHUD_EV_MM) ||
        (st->ev_kind == LHUD_EV_COMP &&
         (st->ev_thirds < -hud_ev_comp_max_thirds(st->ev_comp_medium) ||
          st->ev_thirds >  hud_ev_comp_max_thirds(st->ev_comp_medium)))) {
        snprintf(out, cap, "--");
        return;
    }
    hud_format_thirds(st->ev_kind, st->ev_thirds, out, cap);
}

int16_t kern_live_hud_ev_scale_clamp_thirds(int16_t thirds, bool *overflow)
{
    if (overflow) *overflow = thirds > LHUD_EV_SCALE_MAX_THIRDS ||
                              thirds < -LHUD_EV_SCALE_MAX_THIRDS;
    if (thirds >  LHUD_EV_SCALE_MAX_THIRDS) return  LHUD_EV_SCALE_MAX_THIRDS;
    if (thirds < -LHUD_EV_SCALE_MAX_THIRDS) return -LHUD_EV_SCALE_MAX_THIRDS;
    return thirds;
}

uint8_t kern_live_hud_ev_scale_color(bool valid, int16_t thirds)
{
    if (!valid) return LCOL_LTGRAY;        /* unknown: gray "--" */
    return thirds != 0 ? LCOL_YELLOW : LCOL_WHITE;   /* amber nonzero */
}

/* Playback info layer: same model, one line, unknowns stay "--". */
void kern_live_hud_playback_info_line(const lantern_hud_info_t *info,
                                      char *out, size_t cap)
{
    if (!out || cap == 0U) return;
    lantern_hud_info_t unknown;
    if (!info) {
        kern_hud_info_provider(&unknown);
        info = &unknown;
    }
    char mode[8], af[8], batt[8], shots[16], detect[16];
    kern_hud_info_format_mode(info->mode, mode, sizeof(mode));
    kern_hud_info_format_af(info->af, af, sizeof(af));
    kern_hud_info_format_battery(info->battery_pct, batt, sizeof(batt));
    kern_hud_info_format_shots(info->shots, shots, sizeof(shots));
    kern_hud_info_format_detect(info->detect, detect, sizeof(detect));
    snprintf(out, cap, "%s  %s  %s  [%s]  %s", mode, af, batt, shots, detect);
}

static void hud_provider(lantern_live_hud_state_t *st)
{
    memset(st, 0, sizeof(*st));
    /* Layout defaults: replaced field by field as camera readouts are wired. */
    /* Unknown until mapped: show --, never a sample value that could mask a
     * real low battery / full card / wrong exposure (swarm review 2026-12-18). */
    snprintf(st->lens, sizeof(st->lens), "--");
    snprintf(st->shutter, sizeof(st->shutter), "--");
    snprintf(st->iso, sizeof(st->iso), "--");
    snprintf(st->wb, sizeof(st->wb), "--");
    snprintf(st->style, sizeof(st->style), "--");
    snprintf(st->remaining, sizeof(st->remaining), "--");
    /* Basic info via the unified provider (unknown -> "--"). */
    {
        lantern_hud_info_t info;
        kern_hud_info_provider(&info);
        kern_hud_info_format_mode(info.mode, st->mode, sizeof(st->mode));
        kern_hud_info_format_af(info.af, st->focus, sizeof(st->focus));
        kern_hud_info_format_shots(info.shots, st->shots, sizeof(st->shots));
        kern_hud_info_format_detect(info.detect, st->detect, sizeof(st->detect));
        st->battery_pct = info.battery_pct;
        st->battery_bars = info.battery_bars;
        st->battery_blink_on = (info.battery_bars == LHUD_BATT_RED_BLINK &&
                                kern_live_hud_battery_blink_on(kern_time_ms())) ? 1U : 0U;
        /* Exposure scale via the same model: comp/MM exclusive, unknown
         * kind or unlocated value stays invalid ("--", no marker). */
        st->ev_kind  = kern_hud_info_ev_scale_kind(&info);
        st->ev_comp_medium = info.ev_comp_medium;
        st->ev_valid = kern_hud_info_ev_scale_value(&info, &st->ev_thirds)
                       ? 1U : 0U;
        st->ev_x10   = (int16_t)(((int)st->ev_thirds * 10) / 3);
    }
    st->iso_auto    = 0U;
    st->card_present = 2U;   /* unknown */
    st->recording   = 0U;
    st->rec_ms      = 0U;

    /* Exposure trio from UNVERIFIED shadow candidates (FW 3.7): shown only
     * with the shadow label, -- when out of range/unreadable/disagreeing,
     * never a sample value. Change log per field for the dial test: same
     * value never repeats, >=200 ms between lines (a change inside the
     * window is logged with its final value on a later tick), log buffer
     * only (write failure just drops the line), 0 when invalid. */
    {
        typedef struct { uint32_t logged; uint32_t ms; bool started; } shadow_log_t;
        static shadow_log_t ap_log, sh_log, iso_log;
        shadow_log_t *logs[3] = { &ap_log, &sh_log, &iso_log };
        const char *names[3] = { "APERTURE", "SHUTTER", "ISO" };
        uint32_t ap = kern_inst_camera_aperture_x10_shadow();
        uint32_t sh = kern_inst_camera_shutter_x10_shadow();
        uint8_t iso_auto = 0U;
        uint32_t iso = kern_inst_camera_iso_shadow(&iso_auto);
        /* ISO hold-last (yun real camera 2026-12-19): while dialling ISO
         * the candidate and the known copy update at different instants,
         * so the vote disagrees transiently and the HUD flickered between
         * the number and --. Keep the last valid value for 500 ms; only a
         * disagreement/invalid stretch longer than that is judged Auto/--.
         * A fresh valid value always wins immediately. */
        static uint32_t iso_hold_value;
        static uint32_t iso_hold_ms;
        if (iso > 0U) {
            iso_hold_value = iso;
            iso_hold_ms = kern_time_ms();
        } else if (iso_hold_value > 0U &&
                   (int32_t)(kern_time_ms() - iso_hold_ms) < 500) {
            iso = iso_hold_value;
            iso_auto = 0U;
        }
        if (ap > 0U) {
            snprintf(st->lens, sizeof(st->lens), "F%u.%u",
                     (unsigned)(ap / 10U), (unsigned)(ap % 10U));
            st->aperture_shadow = 1U;
        }
        if (sh > 0U) {
            /* 长曝 1"/2.5" 与分数档 1/60 同一格式化入口；
             * 长曝编码未真机验证（见 provider 表注），原始值
             * 下方日志保留逐档对号。 */
            if (kern_inst_shutter_format(sh, st->shutter,
                                         sizeof(st->shutter)))
                st->shutter_shadow = 1U;
        }
        if (iso > 0U) {
            snprintf(st->iso, sizeof(st->iso), "%u", (unsigned)iso);
            st->iso_shadow = 1U;
        } else if (iso_auto) {
            /* Auto ISO: actual value not located; -- with the AUTO tag,
             * never the set value passed off as actual. */
            st->iso_auto = 1U;
            st->iso_shadow = 1U;
        }
        /* Aperture logs the RAW candidate word (out-of-range included):
         * switching to A mode drove it out of range and back in M it did
         * not recover (yun 2026-12-19); the log must show what it became,
         * not the filtered 0. Shutter likewise logs RAW (长曝编码未验证，
         * 逐档对号看原始值，过滤值会把范围外吞成 0); ISO filtered. */
        uint32_t vals[3] = { kern_inst_camera_aperture_x10_shadow_raw(),
                             kern_inst_camera_shutter_x10_shadow_raw(), iso };
        for (int i = 0; i < 3; i++) {
            shadow_log_t *lg = logs[i];
            if (vals[i] != lg->logged &&
                (!lg->started || (int32_t)(kern_time_ms() - lg->ms) >= 200)) {
                if (i == 0)
                    lantern_log_printf("APERTURE shadow=%u hi=%u t=%ums\n",
                                       (unsigned)vals[i],
                                       (unsigned)(vals[i] >> 16),
                                       (unsigned)kern_time_ms());
                else
                    lantern_log_printf("%s shadow=%u t=%ums\n", names[i],
                                       (unsigned)vals[i],
                                       (unsigned)kern_time_ms());
                lg->logged = vals[i];
                lg->ms = kern_time_ms();
                lg->started = true;
            }
        }
    }
    /* Real Photo Style name when the UI state has V-Log or a named My Photo Style. */
    char ps[32];
    if (kern_inst_photo_style(ps, sizeof(ps))) {
        snprintf(st->style, sizeof(st->style), "%s", ps);
    }
    /* Effective WB kelvin: located 2026-12-19 (+0x1F4) but left unwired
     * until the 2026-12-20 mapping audit. Numeric st->wb renders as
     * "<K>K" in both HUD paths; unknown stays "--". Change-logged so
     * the next real-camera run verifies set-vs-effective behaviour. */
    {
        static uint32_t wbk_logged;
        uint32_t wbk = kern_inst_wb_kelvin();
        if (wbk > 0U)
            snprintf(st->wb, sizeof(st->wb), "%u", (unsigned)wbk);
        if (wbk != wbk_logged) {
            lantern_log_printf("WBK shadow=%u t=%ums\n",
                               (unsigned)wbk, (unsigned)kern_time_ms());
            wbk_logged = wbk;
        }
        static uint32_t wbraw_logged;
        uint32_t wb_base = 0;
        uint32_t wb_raw = kern_inst_wb_raw(&wb_base);
        if (wb_raw != wbraw_logged) {
            lantern_log_printf("WB shadow raw=%08x b0=%u b1=%u trim=%d base=%u t=%ums\n",
                               (unsigned)wb_raw, (unsigned)(wb_raw & 0xFFU),
                               (unsigned)((wb_raw >> 8) & 0xFFU),
                               (int)(int16_t)(wb_raw >> 16),
                               (unsigned)wb_base, (unsigned)kern_time_ms());
            wbraw_logged = wb_raw;
        }
    }
    /* OSD/BATT/MODE 采样已移主循环 200ms，绘制路径不再兼采样。 */
    st->grid       = g_grid ? 1U : 0U;
    st->safe_frame = g_af_frame ? 1U : 0U;
    st->details    = g_details ? 1U : 0U;
}

void kern_live_hud_get_state(lantern_live_hud_state_t *out)
{
    if (!out) return;
    if (g_state_override) {
        *out = g_override_state;
        out->grid       = g_grid ? 1U : 0U;
        out->safe_frame = g_af_frame ? 1U : 0U;
        out->details    = g_details ? 1U : 0U;
        return;
    }
    hud_provider(out);
}

void kern_live_hud_set_state(const lantern_live_hud_state_t *st)
{
    if (!st) {
        g_state_override = false;
        return;
    }
    g_override_state = *st;
    g_state_override = true;
}

bool     kern_live_hud_active(void)       { return g_active; }
bool     kern_live_hud_stock_shown(void)  { return g_active && g_stock_shown; }
bool     kern_live_hud_control_open(void) { return g_active && g_open; }
uint8_t  kern_live_hud_page(void)         { return g_page; }
uint8_t  kern_live_hud_selection(void)    { return g_sel; }
uint32_t kern_live_hud_snap_field(void)   { return g_snap_field; }
const char *kern_live_hud_snap_msg(void)  { return g_snap_msg; }
uint32_t kern_live_hud_snap_saved(void)   { return g_snap_saved; }
bool     kern_live_hud_grid_on(void)      { return g_grid; }
bool     kern_live_hud_af_frame_on(void)  { return g_af_frame; }
bool     kern_live_hud_details_on(void)   { return g_details; }

/* ====================================================================== text helpers */

static const char *L(const char *en, const char *zh)
{
    return g_lang_zh ? zh : en;
}

/* ---- memory snapshot (FIELD/VALUE, same tables as the snapshot row) ---- */
static const char *const k_snap_fields[5] = { "iso", "aperture", "shutter", "wb", "battery" };
static const uint16_t k_snap_aperture_x10[] = { 18,20,22,25,28,32,35,40,45,50,56,63,71,80,90,100,110,130,160 };
static const uint32_t k_snap_shutter_us[]   = { 1000000,500000,250000,125000,62500,33333,25000,20000,16667,12500,10000,8000,5000,4000,2500,2000,1000,500,250,125 };
static const uint16_t k_snap_wb_kelvin[]    = { 2500,3000,3500,4000,4500,5000,5500,6000,6500,7000,8000,9000,10000 };
static uint32_t snap_value_count(uint32_t f)
{
    switch (f) {
        case 1: return (uint32_t)(sizeof(k_snap_aperture_x10) / sizeof(k_snap_aperture_x10[0]));
        case 2: return (uint32_t)(sizeof(k_snap_shutter_us) / sizeof(k_snap_shutter_us[0]));
        case 3: return (uint32_t)(sizeof(k_snap_wb_kelvin) / sizeof(k_snap_wb_kelvin[0]));
        case 4: return 100U;
        default: return KERN_ISO_STEPS;
    }
}
static uint32_t snap_value(uint32_t f)
{
    uint32_t i = g_snap_val_idx[f] % snap_value_count(f);
    switch (f) {
        case 1: return k_snap_aperture_x10[i];
        case 2: return k_snap_shutter_us[i];
        case 3: return k_snap_wb_kelvin[i];
        case 4: return i + 1U;
        default: return kern_iso_steps[i];
    }
}
uint32_t kern_live_hud_snap_value(void) { return snap_value(g_snap_field); }

void kern_live_hud_signature_build(lantern_hud_signature_t *sig,
                                   const lantern_live_hud_state_t *st,
                                   bool pulse)
{
    if (!sig) return;
    memset(sig, 0, sizeof(*sig));
    if (st) sig->st = *st;
    sig->st.rec_ms = (sig->st.rec_ms / 1000U) * 1000U; /* 显示到秒 */
    sig->open = g_open ? 1U : 0U;
    sig->page = g_page;
    sig->sel = g_sel;
    sig->pulse = pulse ? 1U : 0U;
    sig->lang_zh = g_lang_zh ? 1U : 0U;
    sig->ev_frames = (uint32_t)kern_hud_lbui_ev_frames();
    sig->snap_field = g_snap_field;
    sig->snap_value = snap_value(g_snap_field);
    sig->snap_saved = g_snap_saved;
    snprintf(sig->snap_msg, sizeof(sig->snap_msg), "%s", g_snap_msg);
}

bool kern_live_hud_signature_due(const lantern_hud_signature_t *drawn,
                                 const lantern_hud_signature_t *cur,
                                 bool drawn_valid, uint32_t ms_since_draw)
{
    if (!cur) return false;
    if (drawn_valid && drawn && !memcmp(drawn, cur, sizeof(*cur)))
        return false;                 /* 签名不变：永不提交 */
    return ms_since_draw >= HUD_REDRAW_MIN_MS;
}

static void hud_present(bool first);
static void snap_progress_cb(size_t done, size_t total, void *ctx)
{
    uint32_t *last = (uint32_t *)ctx;
    uint32_t pct = total ? (uint32_t)(((uint64_t)done * 100U) / total) : 0U;
    if (last && *last == pct) return;
    if (last) *last = pct;
    snprintf(g_snap_msg, sizeof(g_snap_msg),
             L("Saving FIELD=%s VALUE=%u: %u%% (keep still)",
               "正在保存 FIELD=%s VALUE=%u：%u%%（请保持不动）"),
             k_snap_fields[g_snap_field], (unsigned)snap_value(g_snap_field),
             (unsigned)pct);
    hud_present(true);
}

/* SET on the snapshot page: save, then report number + FIELD + VALUE. */
static void snap_save(void)
{
    uint32_t last_pct = 0xFFFFFFFFU;
    lantern_memsnap_result_t r;
    memset(&r, 0, sizeof(r));
    snap_progress_cb(0, 1, &last_pct);
    int rc = kern_inst_memsnap_field(g_snap_field, snap_value(g_snap_field), &r,
                                     snap_progress_cb, &last_pct);
    if (rc == 0) {
        g_snap_saved++;
        snprintf(g_snap_msg, sizeof(g_snap_msg),
                 L("Saved MEMSN%02u FIELD=%s VALUE=%u",
                   "已保存 MEMSN%02u FIELD=%s VALUE=%u"),
                 (unsigned)r.index, k_snap_fields[g_snap_field],
                 (unsigned)snap_value(g_snap_field));
    } else {
        snprintf(g_snap_msg, sizeof(g_snap_msg),
                 L("Save failed FIELD=%s VALUE=%u rc=%d",
                   "保存失败 FIELD=%s VALUE=%u rc=%d"),
                 k_snap_fields[g_snap_field],
                 (unsigned)snap_value(g_snap_field), rc);
    }
}

/* Safe read of the camera UI language ID at 0x1_2117_86F0 (Lumen: 2 = Simplified Chinese). */
static bool hud_camera_is_zh(void)
{
#ifndef LANTERN_HOST_TEST
    const uint64_t va = 0x1211786F0ULL;
    uint64_t par;
    __asm__ volatile("at s1e1r, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(va) : "memory");
    if (par & 1ULL) return false;                      /* translation fault */
    if (((par >> 56) & 0xF0ULL) == 0ULL) return false;  /* device memory */
    return *(const volatile uint32_t *)(uintptr_t)va == 2U;
#else
    return false;
#endif
}

static void hud_refresh_lang(void)
{
    if (g_lang_override >= 0) { g_lang_zh = (g_lang_override == 1); return; }
    const lantern_settings_t *cfg = kern_get_settings();
    if (cfg && cfg->hud_lang == LHUD_LANG_ZH) g_lang_zh = true;
    else if (cfg && cfg->hud_lang == LHUD_LANG_EN) g_lang_zh = false;
    else g_lang_zh = hud_camera_is_zh();
}

void kern_live_hud_set_lang(int lang)
{
    g_lang_override = (lang < 0) ? -1 : (lang ? 1 : 0);
}

bool kern_live_hud_lang_zh(void)
{
    hud_refresh_lang();
    return g_lang_zh;
}

/* ====================================================================== theme placeholder
 * 3.0 batch 1 deleted the legacy alternate layouts.  kern_live_hud_set_theme()
 * is kept as a placeholder so existing callers and the persisted hud_theme
 * setting keep working: any value stays on the reference layout, the stored
 * hud_theme value is still parsed/saved but has no effect, and pressing the
 * settings entry cannot strand selection or crash. */
void kern_live_hud_set_theme(int theme)
{
    (void)theme;
    if (g_sel > 6U) g_sel = 0U;   /* 0-5 six tiles, 6 exit-to-stock bar */
}
uint8_t kern_live_hud_theme(void) { return LHUD_THEME_REF; }

/* ====================================================================== frame render */

/* The exposure trio comes from unverified shadow candidates: say so on
 * screen so it never reads as a formal readout. The
 * label names only the fields actually present (never over-claims),
 * and shadow values are amber to match; formal values
 * stay white and "--" stays gray. Removing the label and restoring
 * white values must land in the same batch. */
void kern_live_hud_shadow_label(const lantern_live_hud_state_t *st,
                                char *out, size_t cap)
{
    if (!out || cap == 0U) return;
    out[0] = '\0';
    if (!st) return;
    hud_refresh_lang();
    const char *names[3];
    int n = 0;
    if (st->shutter_shadow)  names[n++] = L("Shutter", "快门");
    if (st->aperture_shadow) names[n++] = L("Aperture", "光圈");
    if (st->iso_shadow)      names[n++] = "ISO";
    if (n == 0) return;
    char joined[48];
    joined[0] = '\0';
    for (int i = 0; i < n; i++) {
        if (i) strncat(joined, "/", sizeof(joined) - strlen(joined) - 1U);
        strncat(joined, names[i], sizeof(joined) - strlen(joined) - 1U);
    }
    snprintf(out, cap, "%s%s", joined,
             L(" shadow - unverified", "影子·未验证"));
}

uint8_t kern_live_hud_shadow_value_color(uint8_t shadow, const char *value)
{
    if (!value || !value[0] || !strcmp(value, "--") || !strcmp(value, "---"))
        return LCOL_LTGRAY;
    return shadow ? LCOL_YELLOW : LCOL_WHITE;
}

/* 3.0 batch 2: CLUT drawing deleted.  The CLUT back buffer stays
 * transparent; kern_disp_commit() presents through the plane path,
 * which blits the LBUI baked assets (kern_hud_lbui.c) into plane
 * 0x15.  Pure-stock state releases the plane instead (GR0 returns). */
static void hud_draw_frame(void)
{
    kern_disp_clear(LCOL_TRANSP);
}

void kern_live_hud_render(void)
{
    if (!g_active || g_stock_shown) return;
    hud_draw_frame();
}

static void hud_apply_consume(void)
{
    if (g_stock_shown) {
        /* Pure stock: only DISP is ours (switch back).  While the stock
         * menu hard-blocks the layers, even DISP passes to stock. */
        kern_input_set_consume(kern_disp_plane_stock_blocked() ? 0U : K0_DISP,
                               0U, 0U);
    } else if (g_open) {
        kern_input_set_consume(HUD_CONSUME_OPEN, 0U, K2_NAV_JOY);
    } else {
        /* Closed new UI: Q/DISP only, every direction passes through. */
        kern_input_set_consume(HUD_CONSUME_CLOSED, 0U, 0U);
    }
}

/* Called from the input packet path on a Q press edge, before the shell
 * tick flips g_open: arm the open consume mask now so a navigation key
 * pressed in between cannot leak to the stock side while also queueing for
 * the menu. The tick re-applies the mask from g_open every pass, so this
 * cannot stick if the Q event is ever lost.  In pure-stock state Q belongs
 * to the stock camera, so nothing is pre-armed there. */
void kern_live_hud_prearm_open(void)
{
    if (!g_active || g_open || g_stock_shown) return;
    kern_input_set_consume(HUD_CONSUME_OPEN, 0U, K2_NAV_JOY);
}

static void hud_present(bool first)
{
    if (g_stock_shown) return;   /* pure stock: never commit over GR0 */
    if (first) kern_disp_set_force_full(true);
    hud_draw_frame();
    kern_disp_commit();
    if (first) kern_disp_set_force_full(false);
}

/* DISP two-state, new UI -> pure stock (persistent, no timer): close the
 * centre, blank the plane frame, release plane 0x15 so GR0 (status bar)
 * and GR1 (AF/detect) are both stock again, keep only DISP consumed. */
static void hud_show_stock(void)
{
    if (g_stock_shown) return;
    g_open = false;
    g_sel = 0U;
    g_stock_shown = true;
    g_pulse_drawn = false;
    hud_apply_consume();
    if (kern_disp_plane_active()) {
        /* Transparent GR2 frame first: if the plane stop ever fails, the
         * screen is stock GR1 over live view, not a frozen new-UI frame. */
        kern_disp_clear(LCOL_TRANSP);
        kern_disp_plane_commit(kern_disp_get_backbuf(), 0, S5II_PORT2_WIN_H);
    }
    int rc = kern_disp_plane_set(false);
    (void)kern_osal_disp_restore_gr1();   /* GR1 放行对焦/检测格 */
    page_log("stock-on");
    if (rc != 0)
        lantern_log_printf("HUD: plane release rc=%d, staying on stock state\n", rc);
}

/* DISP two-state, pure stock -> new UI.  Plane start failure falls back
 * to pure stock (never a black/frozen screen) and is logged. */
static void hud_show_new_ui(void)
{
    if (!g_stock_shown) return;
    if (kern_disp_plane_stock_blocked()) {
        lantern_log_printf("HUD: DISP ignored while stock menu blocks layers\n");
        return;
    }
    g_stock_shown = false;
    g_open = false;
    g_page = 0U;
    g_sel = 0U;
    (void)kern_osal_disp_restore_gr1();   /* GR1 放行对焦/检测格 */
    int rc = kern_disp_plane_set(true);
    if (rc != 0 || !kern_disp_plane_active()) {
        g_stock_shown = true;
        hud_apply_consume();
        (void)kern_osal_disp_restore_gr1();
        lantern_log_printf("HUD: plane restart rc=%d, staying on pure stock\n", rc);
        page_log("stock-on");
        return;
    }
    hud_apply_consume();
    g_last_draw_ms = kern_time_ms();
    g_drawn_sig_valid = false;
    page_log("new-ui-on");
    hud_present(true);
}

void kern_live_hud_enter(void)
{
    kern_hud_lbui_try_load();  /* card assets -> RAM; no assets, no HUD */
    if (!kern_hud_lbui_loaded()) {
        /* 3.0 batch 2 degrade: back to the stock UI, never the old
         * drawing route and never a black screen.  Callers check
         * kern_live_hud_active() and stay in Camera Passthrough. */
        g_active = false;
        g_open   = false;
        g_stock_shown = false;
        kern_input_set_consume(0U, 0U, 0U);
        (void)kern_osal_disp_restore_gr1();
        lantern_log_printf("LBUI degrade: assets unavailable, stock UI (HUD not entered)\n");
        return;
    }
    /* Straight into the new UI: no 3 s boot peek any more. */
    g_active  = true;
    g_open    = false;
    g_stock_shown = false;
    g_pulse_drawn = false;
    g_page    = 0U;
    g_sel     = 0U;
    g_last_draw_ms = kern_time_ms();
    g_drawn_sig_valid = false;
    hud_apply_consume();
    page_log("hud-enter");
    hud_present(true);
}

void kern_live_hud_exit(void)
{
    if (!g_active) return;
    /* Clean handoff order (P0 2026-12-18): stop owning first so no tick
     * redraws, release every consumed key, hand back a transparent frame
     * (no HUD residue on the plane or GR0), then restore the stock GR1
     * layer.  From pure stock the plane is already released, so no commit
     * touches stock GR0.  Callers that want GR1 hidden again (OS UI with
     * hide_gr1) re-hide after this returns; a duplicate restore from the
     * caller is a no-op in the broker. */
    bool plane_requested = kern_disp_plane_requested();
    g_active = false;
    g_open   = false;
    g_stock_shown = false;
    g_pulse_drawn = false;
    kern_input_set_consume(0U, 0U, 0U);
    if (plane_requested) {
        kern_disp_clear(LCOL_TRANSP);
        kern_disp_commit();
    }
    (void)kern_osal_disp_restore_gr1();
    page_log("hud-exit");
}

/* ====================================================================== input / tick */

void kern_live_hud_tick(void)
{
    if (!g_active) return;
    hud_refresh_lang();

    bool dirty = false;
    lantern_input_ev_t ev;
    while (kern_input_pop(&ev)) {
        if (ev.btn == LBTN_SHUTTER) g_shutter_down = ev.pressed != 0U;
        if (ev.btn == LBTN_REC)     g_rec_down     = ev.pressed != 0U;
        if (!ev.pressed) continue;
        if (g_stock_shown) {
            /* Pure stock, persistent: only DISP switches back.  Q,
             * directions, PLAY, shutter/REC all belong to stock and
             * never end the stock state. */
            if (ev.btn == LBTN_DISP) hud_show_new_ui();
            continue;
        }
        switch ((lantern_btn_t)ev.btn) {
            case LBTN_UP:
            case LBTN_DOWN: {
                if (!g_open) break;   /* closed: directions pass through */
                if (g_page == 0U) {
                    /* Six tiles 3x2 + exit bar (sel 6, yun 2026-12-21):
                     * down: top row -> bottom row -> exit -> top centre;
                     * up: bottom row -> top row, exit -> bottom centre,
                     * top row -> exit. */
                    if (ev.btn == LBTN_DOWN)
                        g_sel = g_sel < 3U ? (uint8_t)(g_sel + 3U)
                              : g_sel < 6U ? 6U : 1U;
                    else
                        g_sel = (g_sel >= 3U && g_sel < 6U)
                              ? (uint8_t)(g_sel - 3U)
                              : g_sel == 6U ? 4U : 6U;
                } else {
                    uint32_t n = snap_value_count(g_snap_field);
                    uint32_t d = ev.btn == LBTN_UP ? 1U : n - 1U;
                    g_snap_val_idx[g_snap_field] =
                        (g_snap_val_idx[g_snap_field] + d) % n;
                }
                dirty = true;
                break;
            }
            case LBTN_LEFT:
            case LBTN_RIGHT: {
                if (!g_open) break;   /* closed: directions pass through */
                if (g_page == 0U) {
                    /* Left/right cycle all seven entries (tiles + exit). */
                    g_sel = (uint8_t)((g_sel + (ev.btn == LBTN_RIGHT ? 1U : 6U)) % 7U);
                } else {
                    /* Snapshot page: left/right cycle FIELD. */
                    g_snap_field = (g_snap_field +
                                    (ev.btn == LBTN_RIGHT ? 1U : 4U)) % 5U;
                }
                dirty = true;
                break;
            }
            case LBTN_PLAY:
                if (g_open) {
                    g_page = (uint8_t)((g_page + 1U) % HUD_PAGE_COUNT);
                    g_sel = 0U;
                    page_log(g_page ? "page-snapshot" : "page-centre");
                    dirty = true;
                }
                break;
            case LBTN_SET:
            case LBTN_JOY_PRESS:
                /* SET and joystick-press are the same confirm action here.
                 * One physical press that reports as both (or a thumb
                 * catching both) within 120 ms must act once, not twice.
                 * Same-button repeats still count. */
                if (g_last_confirm_btn != 0U && g_last_confirm_btn != ev.btn &&
                    (uint32_t)(ev.time_ms - g_last_confirm_ms) < 120U)
                    break;
                g_last_confirm_btn = ev.btn;
                g_last_confirm_ms  = ev.time_ms;
                if (g_open && g_page == 0U) {
                    if (g_sel == 0U)      g_grid     = !g_grid;
                    else if (g_sel == 1U) {
                        /* 临时（yun 2026-12-21 批准）：原对焦框卡换 RAM
                         * 快照入口，SET 直达快照页，保存逻辑复用；
                         * 采集做完后移除、恢复对焦框卡。 */
                        g_page = 1U;
                        page_log("snap-card");
                    }
                    else if (g_sel == 2U) g_details  = !g_details;
                    else if (g_sel == 6U) {
                        /* 彻底退出恢复原厂（yun 2026-12-21）：复用主页
                         * 「退出到原厂系统」同一逻辑 kern_request_shutdown，
                         * 有序 teardown 恢复平面/输入/GR1 并解除热启动钩子。 */
                        page_log("exit-stock");
                        kern_request_shutdown();
                    }
                    dirty = true;
                } else if (g_open && g_page == 1U) {
                    snap_save();
                    dirty = true;
                }
                break;
            case LBTN_DISP:
                /* Two-state switch: open or closed, DISP goes to pure
                 * stock and stays there until DISP again. */
                hud_show_stock();
                break;
            case LBTN_Q:
                if (g_open) {
                    g_open = false;
                    g_sel  = 0U;
                    dirty  = true;
                    page_log("menu-close");
                } else if (g_shutter_down || g_rec_down) {
                    /* Half-press held: opening now would blind the full
                     * press that follows (no fresh edge to close with). */
                    break;
                } else {
                    g_open = true;
                    g_page = 0U;
                    g_sel  = 0U;
                    dirty  = true;
                    page_log("menu-open");
                }
                break;
            case LBTN_SHUTTER:
            case LBTN_REC:
                /* Stock logic (yun, 2026-12-18): pressing shutter/REC while
                 * adjusting means done adjusting -- close the menu back to
                 * the shooting screen. The key itself is not consumed, so
                 * the stock camera still shoots/records. */
                if (g_open) {
                    page_log("menu-close-shutter");
                    g_open = false;
                    g_sel  = 0U;
                    dirty  = true;
                }
                break;
            case LBTN_HOME_CHORD:
                /* Home chords are suppressed while the HUD is active
                 * (kern_input.c); ignore any stale event here. */
                break;
            default:
                break;
        }
    }
    hud_apply_consume();
    if (g_stock_shown) {
        g_pulse_drawn = false;
        return;   /* pure stock: no provider, no commits over GR0 */
    }

    /* 临时触摸反馈脉冲（影子门控，定位后移除）：亮起/熄灭都要重绘，
     * 约 400 ms 后自动消失；只证明非按键事件到达。 */
    bool pulse = kern_input_shadow_pulse_active();
    if (pulse != g_pulse_drawn) dirty = true;
    g_pulse_drawn = pulse;

    uint32_t now = kern_time_ms();
    lantern_live_hud_state_t st;
    kern_live_hud_get_state(&st);
    lantern_hud_signature_t sig;
    kern_live_hud_signature_build(&sig, &st, pulse);
    if (kern_live_hud_signature_due(&g_drawn_sig, &sig, g_drawn_sig_valid,
                                    now - g_last_draw_ms)) {
        hud_present(dirty || !g_drawn_sig_valid);
        g_drawn_sig = sig;
        g_drawn_sig_valid = true;
        g_last_draw_ms = now;
    }
}
