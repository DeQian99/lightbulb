/*
 * 设置模块（modules/mod_settings.c）：15 行可滚动设置页。
 * 剥离批C 已删声音/音量、主页信息条、实验功能行（补丁/音频系统移除）；
 * 剥离批D 删 LogC3（已移除）与界面主题占位两行残留无用行（配置字段保留）。
 * Least-privilege: SVC_DISP | SVC_INPUT | SVC_SETTINGS only.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_mod.h"
#include "lantern_zh.h"

#define SET_ID_COUNT     21  /* setting ids (switch cases below) */
#define SET_ROW_COUNT    15
#define SET_ID_REC       14
#define SET_ID_STABLE    15
#define SET_ID_LIVEHUD   17
#define SET_ID_HUDLANG   18
#define SET_ID_BACKGROUND 20
#define SET_VISIBLE_ROWS  6

/* Display order: camera behaviour, then looks, then system/config. */
static const int k_order[SET_ROW_COUNT] = { 2, 7, SET_ID_REC, 9, 10, 3, 4, 5, 6, 11, SET_ID_HUDLANG, SET_ID_LIVEHUD, SET_ID_BACKGROUND, SET_ID_STABLE, 13 };

static const lantern_svc_table_t *g_svc = NULL;
static mod_status_t g_status = MOD_IDLE;
static int          g_sel    = 0;
static int          g_scroll = 0;
static char         g_summary[64] = "主题、不透明度、切换键、SD 配置";
static char         g_save_msg[48] = "SET：保存 \\DATA\\BULBCFG.TXT";

/* REC button learning page */
static bool         g_learning      = false;
static uint32_t     g_learn_drawn   = 0;
static uint32_t     g_learn_banks[3];
static int          g_learn_found   = 0;      /* kern state: 1 waiting, 2 found */
static uint8_t      g_learn_bank    = 0;
static uint32_t     g_learn_mask    = 0;

static void learn_start(void);

static void settings_format_val(const lantern_settings_t *s, int row, char *buf, size_t cap)
{
    switch (row) {
        case 2: snprintf(buf, cap, "%s", s->hide_gr1 ? lantern_L(g_svc, "Hidden", "隐藏") : lantern_L(g_svc, "Shown", "显示")); break;
        case 3: snprintf(buf, cap, "%s", s->ui_large_font ? lantern_L(g_svc, "Large", "大字") : lantern_L(g_svc, "Compact", "紧凑")); break;
        case 4: {
            static const char *const tn_en[LTHEME_COUNT] = {
                "AMOLED", "Nord", "Tungsten",
                "Forest", "Monochrome", "Astro Red"
            };
            static const char *const tn_zh[LTHEME_COUNT] = {
                "AMOLED", "Nord", "钨丝",
                "森林", "单色", "星空红"
            };
            snprintf(buf, cap, "%s", (lantern_ui_zh(g_svc) ? tn_zh : tn_en)
                     [s->theme_id < LTHEME_COUNT ? s->theme_id : 0]);
            break;
        }
        case 5: {
            static const char *const bn_en[LBG_COUNT] = {
                "Solid 100%", "Dark 70%", "Trans 50%",
                "Light 35%", "Clear 0%"
            };
            static const char *const bn_zh[LBG_COUNT] = {
                "纯色 100%", "深色 70%", "半透 50%",
                "浅色 35%", "透明 0%"
            };
            snprintf(buf, cap, "%s", (lantern_ui_zh(g_svc) ? bn_zh : bn_en)
                     [s->bg_mode < LBG_COUNT ? s->bg_mode : 0]);
            break;
        }
        case 6: {
            static const char *const an_en[LACCENT_COUNT] = {
                "White (Default)", "Cyan", "Yellow", "Green", "Orange", "Red", "White"
            };
            static const char *const an_zh[LACCENT_COUNT] = {
                "白色（默认）", "青色", "黄色", "绿色", "橙色", "红色", "白色"
            };
            snprintf(buf, cap, "%s", (lantern_ui_zh(g_svc) ? an_zh : an_en)
                     [s->accent_override < LACCENT_COUNT ? s->accent_override : 0]);
            break;
        }
        case 7: {
            static const char *const hn_en[LTOGGLE_COUNT] = {
                "AF-ON Hold", "DISP + Q", "Q Hold",
                "DISP Hold", "AF-ON + DISP", "PLAY Hold", "SET Hold"
            };
            static const char *const hn_zh[LTOGGLE_COUNT] = {
                "AF-ON 长按", "DISP + Q", "Q 长按",
                "DISP 长按", "AF-ON + DISP", "PLAY 长按", "SET 长按"
            };
            snprintf(buf, cap, "%s", (lantern_ui_zh(g_svc) ? hn_zh : hn_en)
                     [s->toggle_hotkey < LTOGGLE_COUNT ? s->toggle_hotkey : 0]);
            break;
        }
        case 9: {
            static const char *const cn_en[LCHORD_COUNT] = {
                "DISP + Q / Q", "DISP + Q Only", "Q Hold Only"
            };
            static const char *const cn_zh[LCHORD_COUNT] = {
                "DISP + Q / Q", "仅 DISP + Q", "仅 Q 长按"
            };
            snprintf(buf, cap, "%s", (lantern_ui_zh(g_svc) ? cn_zh : cn_en)
                     [s->home_chord_mode < LCHORD_COUNT ? s->home_chord_mode : 0]);
            break;
        }
        case 10:
            if (s->auto_shutdown_min == 0) snprintf(buf, cap, "%s", lantern_L(g_svc, "Off", "关"));
            else snprintf(buf, cap, lantern_L(g_svc, "%u min", "%u 分钟"), (unsigned)s->auto_shutdown_min);
            break;
        case 11:
            snprintf(buf, cap, "%s", s->keep_boot_hook ? lantern_L(g_svc, "ON (RAM)", "开（内存）") : lantern_L(g_svc, "Off", "关"));
            break;
        case 13:
            snprintf(buf, cap, "%s", g_save_msg);
            break;
        case SET_ID_BACKGROUND: {
            static const char *const modes_en[] = { "Normal", "No dot", "Defer SD log", "Both off" };
            static const char *const modes_zh[] = { "正常", "无圆点", "延后日志", "全关" };
            snprintf(buf, cap, "%s", (lantern_ui_zh(g_svc) ? modes_zh : modes_en)
                     [s->background_diag & 3U]);
            break;
        }
        case SET_ID_STABLE: {
            lantern_disp_plane_status_t ps;
            memset(&ps, 0, sizeof(ps));
            if (g_svc->disp_plane_status) g_svc->disp_plane_status(&ps);
            if (!s->stable_display && ps.state == LPLANE_ON) snprintf(buf, cap, "%s", lantern_L(g_svc, "ON (Session)", "开（会话）"));
            else if (!s->stable_display)         snprintf(buf, cap, "%s", lantern_L(g_svc, "Off", "关"));
            else if (ps.state == LPLANE_ON)      snprintf(buf, cap, "%s", lantern_L(g_svc, "ON (Plane)", "开（平面）"));
            else if (ps.state == LPLANE_LOST)    snprintf(buf, cap, lantern_L(g_svc, "Fallback (%u)", "回退（%u）"), (unsigned)ps.stop_reason);
            else if (ps.state == LPLANE_FAILED)  snprintf(buf, cap, lantern_L(g_svc, "Failed (%u)", "失败（%u）"), (unsigned)ps.stop_reason);
            else                                 snprintf(buf, cap, "%s", lantern_L(g_svc, "ON", "开"));
            break;
        }
        case SET_ID_REC:
            if (s->rec_bank == 0U && s->rec_mask == 0x800U) snprintf(buf, cap, "%s", lantern_L(g_svc, "Learn (SET)", "学习（SET）"));
            else snprintf(buf, cap, "B%u %08X", (unsigned)s->rec_bank, (unsigned)s->rec_mask);
            break;
        case SET_ID_LIVEHUD:
            snprintf(buf, cap, "%s", s->live_hud ? lantern_L(g_svc, "ON", "开") : lantern_L(g_svc, "Off", "关"));
            break;
        case SET_ID_HUDLANG: {
            /* Bilingual on purpose: findable from either language. */
            static const char *const ln[LHUD_LANG_COUNT] = { "自动 Auto", "English 英文", "中文 Chinese" };
            snprintf(buf, cap, "%s", ln[s->hud_lang < LHUD_LANG_COUNT ? s->hud_lang : 0]);
            break;
        }
        default: buf[0] = '\0'; break;
    }
}

static void settings_adjust(int row, int dir)
{
    if (!g_svc || !g_svc->get_settings || !g_svc->settings_apply) return;
    lantern_settings_t s = *g_svc->get_settings();
    switch (row) {
        case 2: s.hide_gr1 = s.hide_gr1 ? 0U : 1U; break;
        case 3: s.ui_large_font = s.ui_large_font ? 0U : 1U; break;
        case 4: s.theme_id = (uint8_t)((s.theme_id + LTHEME_COUNT + (dir > 0 ? 1 : -1)) % LTHEME_COUNT); break;
        case 5: s.bg_mode = (uint8_t)((s.bg_mode + LBG_COUNT + (dir > 0 ? 1 : -1)) % LBG_COUNT); break;
        case 6: s.accent_override = (uint8_t)((s.accent_override + LACCENT_COUNT + (dir > 0 ? 1 : -1)) % LACCENT_COUNT); break;
        case 7: s.toggle_hotkey = (uint8_t)((s.toggle_hotkey + LTOGGLE_COUNT + (dir > 0 ? 1 : -1)) % LTOGGLE_COUNT); break;
        case 9: s.home_chord_mode = (uint8_t)((s.home_chord_mode + LCHORD_COUNT + (dir > 0 ? 1 : -1)) % LCHORD_COUNT); break;
        case 10:
            if (s.auto_shutdown_min == 0)       s.auto_shutdown_min = 5;
            else if (s.auto_shutdown_min == 5)  s.auto_shutdown_min = 15;
            else if (s.auto_shutdown_min == 15) s.auto_shutdown_min = 30;
            else                                s.auto_shutdown_min = 0;
            break;
        case 11:
            s.keep_boot_hook = s.keep_boot_hook ? 0U : 1U;
            break;
        case SET_ID_BACKGROUND:
            s.background_diag = (uint8_t)((s.background_diag + (dir > 0 ? 1U : 3U)) & 3U);
            break;
        case SET_ID_STABLE: {
            if (!s.stable_display && g_svc->disp_plane_status && g_svc->disp_plane_set) {
                lantern_disp_plane_status_t ps;
                g_svc->disp_plane_status(&ps);
                if (ps.state == LPLANE_ON) {
                    (void)g_svc->disp_plane_set(false);
                    return;
                }
            }
            s.stable_display = s.stable_display ? 0U : 1U;
            break;
        }
        case SET_ID_REC:
            learn_start();
            return;
        case SET_ID_LIVEHUD:
            s.live_hud = s.live_hud ? 0U : 1U;
            break;
        case SET_ID_HUDLANG:
            s.hud_lang = (uint8_t)((s.hud_lang + LHUD_LANG_COUNT + (dir > 0 ? 1 : -1)) % LHUD_LANG_COUNT);
            break;
        case 13:
            if (g_svc->settings_save_sd) {
                int rc = g_svc->settings_save_sd();
                if (rc == 0) snprintf(g_save_msg, sizeof(g_save_msg), "%s",
                                      lantern_L(g_svc, "SAVED TO SD!", "已保存到 SD 卡！"));
                else snprintf(g_save_msg, sizeof(g_save_msg),
                              lantern_L(g_svc, "ERR (%d)", "保存失败（%d）"), rc);
            }
            return;
        default: break;
    }
    (void)g_svc->settings_apply(&s);
    /* Auto-persist settings to \DATA\BULBCFG.TXT immediately on every change! */
    if (g_svc->settings_save_sd) {
        int src = g_svc->settings_save_sd();
        if (src == 0) snprintf(g_save_msg, sizeof(g_save_msg), "%s",
                               lantern_L(g_svc, "AUTO-SAVED TO SD!", "已自动保存到 SD 卡！"));
        else snprintf(g_save_msg, sizeof(g_save_msg),
                      lantern_L(g_svc, "SAVE ERR (rc=%d)", "保存失败（rc=%d）"), src);
    }
    snprintf(g_summary, sizeof(g_summary),
             lantern_L(g_svc, "Theme:%u | BG:%u | Tog:%u",
                       "主题：%u | 背景：%u | 切换：%u"),
             (unsigned)s.theme_id, (unsigned)s.bg_mode, (unsigned)s.toggle_hotkey);
}

static void settings_sync_scroll(void)
{
    if (g_sel < g_scroll) g_scroll = g_sel;
    if (g_sel >= g_scroll + SET_VISIBLE_ROWS) g_scroll = g_sel - SET_VISIBLE_ROWS + 1;
    if (g_scroll < 0) g_scroll = 0;
    if (g_scroll > SET_ROW_COUNT - SET_VISIBLE_ROWS) g_scroll = SET_ROW_COUNT - SET_VISIBLE_ROWS;
}

static void learn_render(void)
{
    const lantern_theme_t *th = g_svc->get_theme();
    g_svc->disp_clear(th->bg);
    g_svc->disp_fill_rect(0, 0, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 48, 720, 1, th->border);
    g_svc->disp_ui_text(24, 12, lantern_L(g_svc, "REC BUTTON", "录制按键"), LCOL_WHITE, LUI_FONT_LG);
    g_svc->disp_ui_text_right(696, 15, g_learn_found == 2 ? lantern_L(g_svc, "DETECTED", "已检测到") : lantern_L(g_svc, "WAITING", "等待中"),
                              g_learn_found == 2 ? th->ok : th->fg_dim, LUI_FONT_SM);

    char line[96];
    if (g_learn_found == 2) {
        g_svc->disp_ui_text(24, 68, lantern_L(g_svc, "REC Button Detected", "已检测到录制按键"), th->ok, LUI_FONT_LG);
        snprintf(line, sizeof(line), lantern_L(g_svc, "Bank %u   Bit 0x%08X", "按键组 %u   位 0x%08X"), (unsigned)g_learn_bank, (unsigned)g_learn_mask);
        g_svc->disp_ui_text(24, 106, line, LCOL_WHITE, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 136, lantern_L(g_svc, "Press SET to save, or LEFT to try again.", "按 SET 保存，或按左键重试。"), th->fg_dim, LUI_FONT_SM);
    } else {
        g_svc->disp_ui_text(24, 68, lantern_L(g_svc, "Press and release the red REC button", "按下并松开红色录制按键"), LCOL_WHITE, LUI_FONT_LG);
        g_svc->disp_ui_text(24, 106, lantern_L(g_svc, "Arrows, SET, PLAY, DISP, Q, joystick and AF-ON are ignored.", "方向键、SET、PLAY、DISP、Q、摇杆与 AF-ON 将被忽略。"), th->fg_dim, LUI_FONT_SM);
    }

    g_svc->disp_fill_rect(24, 174, 672, 1, th->border);
    g_svc->disp_ui_text(24, 190, lantern_L(g_svc, "Live Button Banks", "实时按键组"), th->fg_dim, LUI_FONT_SM);
    snprintf(line, sizeof(line), "B0 %08X   B1 %08X   B2 %08X",
             (unsigned)g_learn_banks[0], (unsigned)g_learn_banks[1], (unsigned)g_learn_banks[2]);
    g_svc->disp_ui_text(24, 218, line, LCOL_WHITE, LUI_FONT_SM);

    /* Other button-task messages: if REC never shows up in a bank it may arrive as one of these. */
    if (g_svc->input_census) {
        lantern_input_census_t c[6];
        uint32_t n = g_svc->input_census(c, 6U);
        g_svc->disp_ui_text(24, 266, lantern_L(g_svc, "Other Input Messages (Source / Event / Count)", "其他输入消息（来源 / 事件 / 计数）"), th->fg_dim, LUI_FONT_SM);
        for (uint32_t i = 0; i < n && i < 6U; i++) {
            snprintf(line, sizeof(line), "%04X  %08X  (%u)",
                     (unsigned)c[i].src, (unsigned)c[i].event_id, (unsigned)c[i].count);
            g_svc->disp_ui_text(24 + (int)(i % 2U) * 340, 296 + (int)(i / 2U) * 28, line,
                                th->fg, LUI_FONT_SM);
        }
    }

    g_svc->disp_fill_rect(0, 432, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 432, 720, 1, th->border);
    {
        int x = 24, ty = 446;
        const char *f_use    = lantern_L(g_svc, "Use", "使用");
        const char *f_retry  = lantern_L(g_svc, "Retry", "重试");
        const char *f_cancel = lantern_L(g_svc, "Cancel", "取消");
        if (g_learn_found == 2) {
            g_svc->disp_ui_text(x, ty, "SET", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("SET", LUI_FONT_SM) + 7;
            g_svc->disp_ui_text(x, ty, f_use, th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure(f_use, LUI_FONT_SM) + 22;
            g_svc->disp_ui_icon(x, ty + 4, LUI_ICON_LEFT, th->fg); x += 12;
            g_svc->disp_ui_text(x, ty, f_retry, th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure(f_retry, LUI_FONT_SM) + 22;
        }
        g_svc->disp_ui_text(x, ty, "Q", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("Q", LUI_FONT_SM) + 7;
        g_svc->disp_ui_text(x, ty, f_cancel, th->fg_dim, LUI_FONT_SM);
    }
    g_svc->disp_commit();
    g_learn_drawn = g_svc->time_ms();
}

static void learn_start(void)
{
    if (!g_svc->input_rec_learn_start) return;
    g_svc->input_rec_learn_start();
    g_learning    = true;
    g_learn_found = 1;
    if (g_svc->input_raw_banks) g_svc->input_raw_banks(g_learn_banks);
    learn_render();
}

static void learn_end(bool use)
{
    if (g_svc->input_rec_learn_stop) g_svc->input_rec_learn_stop();
    if (g_svc->log_msg && g_svc->input_census) {
        lantern_input_census_t c[16];
        uint32_t n = g_svc->input_census(c, 16U);
        g_svc->log_msg("RECLEARN: %s bank=%u mask=%08x, %u other message kinds\n",
                       use ? "saved" : "cancelled", (unsigned)g_learn_bank, (unsigned)g_learn_mask, (unsigned)n);
        for (uint32_t i = 0; i < n && i < 16U; i++)
            g_svc->log_msg("RECLEARN:   src=%04x ev=%08x n=%u\n",
                           (unsigned)c[i].src, (unsigned)c[i].event_id, (unsigned)c[i].count);
    }
    if (use) {
        lantern_settings_t s = *g_svc->get_settings();
        s.rec_bank = g_learn_bank;
        s.rec_mask = g_learn_mask;
        (void)g_svc->settings_apply(&s);
        if (g_svc->settings_save_sd) {
            int rc = g_svc->settings_save_sd();
            if (rc == 0) snprintf(g_save_msg, sizeof(g_save_msg), "%s",
                                  lantern_L(g_svc, "AUTO-SAVED TO SD!", "已自动保存到 SD 卡！"));
            else snprintf(g_save_msg, sizeof(g_save_msg),
                          lantern_L(g_svc, "SAVE ERR (rc=%d)", "保存失败（rc=%d）"), rc);
        }
    }
    g_learning = false;
}

/* Called every tick while learning; true when the page needs drawing. */
static bool learn_tick(void)
{
    bool dirty = false;
    uint32_t b[3] = { 0, 0, 0 };
    if (g_svc->input_raw_banks) g_svc->input_raw_banks(b);
    if (memcmp(b, g_learn_banks, sizeof(b)) != 0) { memcpy(g_learn_banks, b, sizeof(b)); dirty = true; }
    if (g_learn_found != 2 && g_svc->input_rec_learn_state &&
        g_svc->input_rec_learn_state(&g_learn_bank, &g_learn_mask) == 2) {
        g_learn_found = 2;
        dirty = true;
    }
    lantern_input_ev_t ev;
    while (g_svc->input_poll && g_svc->input_poll(&ev)) {
        if (!ev.pressed) continue;
        if (ev.btn == LBTN_Q) { learn_end(false); return true; }
        if (g_learn_found == 2 && (ev.btn == LBTN_SET || ev.btn == LBTN_JOY_PRESS)) { learn_end(true); return true; }
        if (g_learn_found == 2 && ev.btn == LBTN_LEFT) { learn_start(); return false; }
    }
    if (g_svc->time_ms() - g_learn_drawn >= 1000U) dirty = true;   /* message counts */
    if (dirty) learn_render();
    return false;
}

static void settings_render(void)
{
    if (!g_svc || !g_svc->disp_clear) return;
    const lantern_theme_t    *th = g_svc->get_theme();
    const lantern_settings_t *s  = g_svc->get_settings();
    settings_sync_scroll();

    uint8_t row_font = s->ui_large_font ? LUI_FONT_LG : LUI_FONT_SM;
    int     row_fh   = s->ui_large_font ? 24 : 19;

    g_svc->disp_clear(th->bg);

    /* Minimal Pitch-Black Header (y=0..50) */
    g_svc->disp_fill_rect(0, 0, 720, 50, th->header_bg);
    g_svc->disp_fill_rect(0, 50, 720, 1, th->border);
    g_svc->disp_ui_text(24, 13, lantern_L(g_svc, "SETTINGS", "设置"), LCOL_WHITE, LUI_FONT_LG);

    char pg[24];
    snprintf(pg, sizeof(pg), "%d / %d", g_sel + 1, SET_ROW_COUNT);
    g_svc->disp_ui_text_right(696, 15, pg, th->fg_dim, LUI_FONT_SM);

    static const char *const k_labels_en[SET_ID_COUNT] = {
        "", /* retired id */
        "", /* retired id */
        "Camera Overlay",
        "UI Font Size",
        "Color Theme",
        "BG Opacity",
        "Accent Color",
        "Toggle Key",
        "", /* retired id */
        "Home Chord",
        "Auto Off",
        "Warm Auto-Start",
        "", /* retired id */
        "Config File",
        "REC Button",
        "Stable Display",
        "", /* retired id (strip batch D) */
        "Live HUD",
        "HUD Language",
        "", /* retired id (strip batch D) */
        "Background Test",
    };
    static const char *const k_labels_zh[SET_ID_COUNT] = {
        "", /* retired id */
        "", /* retired id */
        "相机叠加层",
        "界面字号",
        "配色主题",
        "背景不透明度",
        "强调色",
        "切换按键",
        "", /* retired id */
        "主页组合键",
        "自动关机",
        "热启动",
        "", /* retired id */
        "配置文件",
        "录制按键",
        "稳定显示",
        "", /* retired id (strip batch D) */
        "实时取景界面",
        "界面语言",
        "", /* retired id (strip batch D) */
        "后台诊断测试",
    };
    const char *const *k_labels = lantern_ui_zh(g_svc) ? k_labels_zh : k_labels_en;

    /* 6 Spacious Rows (y=66..414, 58px pitch, zero borders on unselected items) */
    for (int vis = 0; vis < SET_VISIBLE_ROWS; vis++) {
        int i = g_scroll + vis;
        if (i >= SET_ROW_COUNT) break;
        int id = k_order[i];
        bool sel = (i == g_sel);
        int y = 66 + vis * 58;
        int row_h = 50;

        if (sel) {
            g_svc->disp_fill_rect(20, y, 676, row_h, th->sel_bg);
            g_svc->disp_draw_rect(20, y, 676, row_h, th->sel_border);
            g_svc->disp_ui_icon(32, y + (row_h - 10) / 2, LUI_ICON_PTR, LCOL_WHITE);
        }

        char val[32];
        settings_format_val(s, id, val, sizeof(val));

        uint8_t lcol = sel ? th->sel_fg : th->fg;
        uint8_t vcol = sel ? th->sel_fg : th->fg;
        if (strncmp(val, "ON", 2) == 0 || strncmp(val, "开", 3) == 0) vcol = th->ok;
        else if (strcmp(val, "Off") == 0 || strcmp(val, "Off (Hidden)") == 0 || strcmp(val, "Off (Safe)") == 0 ||
                 strcmp(val, "关") == 0 || strcmp(val, "关（隐藏）") == 0 || strcmp(val, "关（安全）") == 0)
            vcol = sel ? th->fg : th->fg_dim;

        g_svc->disp_ui_text(52, y + (row_h - row_fh) / 2, k_labels[id], lcol, row_font);
        g_svc->disp_ui_text_right(680, y + (row_h - 19) / 2, val, vcol, LUI_FONT_SM);
    }

    /* Subtle 2px Monochrome Scrollbar (x=706) */
    int track_y = 66, track_h = SET_VISIBLE_ROWS * 58 - 8;
    g_svc->disp_fill_rect(706, track_y, 2, track_h, th->border);
    int thumb_h = (track_h * SET_VISIBLE_ROWS) / SET_ROW_COUNT;
    if (thumb_h < 24) thumb_h = 24;
    int max_scr = SET_ROW_COUNT - SET_VISIBLE_ROWS;
    int thumb_y = track_y + (max_scr > 0 ? ((track_h - thumb_h) * g_scroll) / max_scr : 0);
    g_svc->disp_fill_rect(705, thumb_y, 4, thumb_h, LCOL_LTGRAY);

    /* Minimal Monochrome Footer (y=432..480) */
    g_svc->disp_fill_rect(0, 432, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 432, 720, 1, th->border);
    {
        int x = 24, ty = 446;
        const char *f_select = lantern_L(g_svc, "Select", "选择");
        const char *f_change = lantern_L(g_svc, "Change", "更改");
        const char *f_go     = lantern_L(g_svc, "Go", "确认");
        const char *f_home   = lantern_L(g_svc, "Home", "主页");
        g_svc->disp_ui_icon(x, ty + 6, LUI_ICON_UP, th->fg); x += 11;
        g_svc->disp_ui_text(x, ty, "/", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("/", LUI_FONT_SM) + 2;
        g_svc->disp_ui_icon(x, ty + 6, LUI_ICON_DOWN, th->fg); x += 15;
        g_svc->disp_ui_text(x, ty, f_select, th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure(f_select, LUI_FONT_SM) + 20;

        g_svc->disp_ui_icon(x, ty + 4, LUI_ICON_LEFT, th->fg); x += 8;
        g_svc->disp_ui_text(x, ty, "/", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("/", LUI_FONT_SM) + 2;
        g_svc->disp_ui_icon(x, ty + 4, LUI_ICON_RIGHT, th->fg); x += 12;
        g_svc->disp_ui_text(x, ty, f_change, th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure(f_change, LUI_FONT_SM) + 20;

        g_svc->disp_ui_text(x, ty, "SET", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("SET", LUI_FONT_SM) + 7;
        g_svc->disp_ui_text(x, ty, f_go, th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure(f_go, LUI_FONT_SM) + 20;

        g_svc->disp_ui_text(x, ty, "Q", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("Q", LUI_FONT_SM) + 7;
        g_svc->disp_ui_text(x, ty, f_home, th->fg_dim, LUI_FONT_SM);
    }

    g_svc->disp_commit();
}

static int settings_start(const lantern_svc_table_t *svc)
{
    g_svc = svc;
    if (!g_svc || !g_svc->disp_acquire || !g_svc->settings_apply) {
        g_status = MOD_FAILED;
        return -1;
    }
    g_sel    = 0;
    g_scroll = 0;
    g_learning = false;
    snprintf(g_save_msg, sizeof(g_save_msg), "%s",
             lantern_L(g_svc, "SAVED ON EVERY CHANGE", "每次更改自动保存"));
    snprintf(g_summary, sizeof(g_summary), "%s",
             lantern_L(g_svc, "Themes, Opacity, Toggle, SD Cfg",
                       "主题、不透明度、切换键、SD 配置"));
    g_svc->disp_acquire(NULL, NULL);
    g_status = MOD_RUNNING;
    settings_render();
    return 0;
}

static bool settings_tick(void)
{
    if (!g_svc || g_status != MOD_RUNNING)
        return false;

    if (g_learning) {
        if (learn_tick() && !g_learning) settings_render();
        return g_status == MOD_RUNNING;
    }

    bool dirty = false;
    lantern_input_ev_t ev;
    while (g_svc->input_poll && g_svc->input_poll(&ev)) {
        if (!ev.pressed) continue;
        if (g_learning) break;   /* the REC page was opened by this press */
        dirty = true;
        switch ((lantern_btn_t)ev.btn) {
            case LBTN_UP:
                g_sel = (g_sel + SET_ROW_COUNT - 1) % SET_ROW_COUNT;
                break;
            case LBTN_DOWN:
                g_sel = (g_sel + 1) % SET_ROW_COUNT;
                break;
            case LBTN_LEFT:
                if (k_order[g_sel] != SET_ID_REC) settings_adjust(k_order[g_sel], -1);
                break;
            case LBTN_RIGHT:
            case LBTN_SET:
            case LBTN_JOY_PRESS:
                settings_adjust(k_order[g_sel], +1);
                break;
            case LBTN_Q:
                g_status = MOD_IDLE;
                return false;
            default:
                break;
        }
    }

    if (dirty && !g_learning) settings_render();
    return g_status == MOD_RUNNING;
}

static int settings_request_stop(void)
{
    g_status = MOD_IDLE;
    return 0;
}

static mod_status_t settings_get_status(void)  { return g_status; }
static const char  *settings_get_summary(void) { return g_summary; }

static void settings_release(void)
{
    if (g_learning && g_svc && g_svc->input_rec_learn_stop) g_svc->input_rec_learn_stop();
    g_learning = false;
    if (g_svc && g_svc->disp_release) g_svc->disp_release();
    g_svc = NULL;
    if (g_status == MOD_RUNNING || g_status == MOD_STOPPING)
        g_status = MOD_IDLE;
}

const lantern_module_t g_mod_settings = {
    .id            = 3,
    .name          = "Settings",
    .category      = LANTERN_MOD_CAT_SYSTEM,
    .min_abi_major = 0,
    .min_abi_minor = 14,
    .svc_mask      = LANTERN_SVC_DISP | LANTERN_SVC_INPUT | LANTERN_SVC_SETTINGS,
    .start         = settings_start,
    .tick          = settings_tick,
    .request_stop  = settings_request_stop,
    .get_status    = settings_get_status,
    .get_summary   = settings_get_summary,
    .release       = settings_release,
};
