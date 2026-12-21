/*
 * 主页外壳界面（shell/home_ui.c）：剥离批D 瘦身版。
 * 只留设置与退出到原厂系统两行，页签逻辑已删（原单页签为残留）。
 * 上/下移动选择，SET 打开所选模块或退出。
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"
#include "lantern_zh.h"

#define HOME_MAX_MODS 8U

static uint32_t g_selected       = 0;
static uint32_t g_last_sec_drawn = 0xFFFFFFFFU;
static uint32_t g_last_input_ms  = 0;
/* 主页外壳无 svc 表；lantern_L 只读 get_settings。 */
static const lantern_svc_table_t g_home_svc = { .get_settings = kern_get_settings };
static char     g_banner[96];
static uint8_t  g_banner_color    = LCOL_CYAN;
static uint32_t g_banner_until_ms = 0;
/* 方向键渲染追踪（2026-12-19，设置→主页→上键暖重载）：只记方向键
 * 触发的那次渲染的进出，便于区分重载发生在渲染中还是前后。
 * 每秒时钟渲染保持静默；LBLOG 刷盘节流不变。 */
static bool     g_log_next_render = false;

/* 描述符名保持英文（日志用）；已知名称映射为显示名。 */
static const char *mod_display_name(const lantern_module_t *m)
{
    if (!m || !m->name) return "";
    if (!strcmp(m->name, "Settings")) return lantern_L(&g_home_svc, m->name, "设置");
    return m->name;
}

/* 按显示顺序收集主页列表的注册表下标（系统类模块）。 */
static uint32_t collect_home_modules(uint32_t *out_idxs, uint32_t cap)
{
    uint32_t nmods = kern_module_count();
    uint32_t cnt   = 0;
    for (uint32_t i = 0; i < nmods && cnt < cap; i++) {
        const lantern_module_t *m = kern_module_get(i);
        if (m && m->category == LANTERN_MOD_CAT_SYSTEM)
            out_idxs[cnt++] = i;
    }
    return cnt;
}

void home_ui_init(void)
{
    g_selected        = 0;
    g_last_sec_drawn  = 0xFFFFFFFFU;
    g_last_input_ms   = kern_time_ms();
    g_banner[0]       = '\0';
    g_banner_until_ms = 0;
}

uint32_t home_ui_selection(void) { return g_selected; }

bool home_ui_is_idle(void)
{
    uint32_t now = kern_time_ms();
    return (now >= g_last_input_ms) && ((now - g_last_input_ms) >= 3000U);
}

void home_ui_set_banner(const char *msg, uint8_t color)
{
    if (!msg) return;
    strncpy(g_banner, msg, sizeof(g_banner) - 1);
    g_banner[sizeof(g_banner) - 1] = '\0';
    g_banner_color    = color;
    g_banner_until_ms = kern_time_ms() + 8000U;
}

static void draw_home_footer(const lantern_theme_t *th, const lantern_settings_t *cfg)
{
    int fy = 432;
    kern_disp_fill_rect(0, fy, 720, 48, th->header_bg);
    kern_disp_fill_rect(0, fy, 720, 1, th->border);

    int x = 24;
    int ty = 448;
    kern_disp_ui_icon(x, ty + 5, LUI_ICON_UP, th->fg); x += 11;
    kern_disp_ui_text(x, ty, "/", th->fg_dim, LUI_FONT_SM); x += kern_disp_ui_measure("/", LUI_FONT_SM) + 2;
    kern_disp_ui_icon(x, ty + 5, LUI_ICON_DOWN, th->fg); x += 15;
    const char *sel_lbl = lantern_L(&g_home_svc, "Select", "选择");
    kern_disp_ui_text(x, ty, sel_lbl, th->fg_dim, LUI_FONT_SM); x += kern_disp_ui_measure(sel_lbl, LUI_FONT_SM) + 24;

    kern_disp_ui_text(x, ty, "SET", th->fg, LUI_FONT_SM); x += kern_disp_ui_measure("SET", LUI_FONT_SM) + 7;
    kern_disp_ui_text(x, ty, lantern_L(&g_home_svc, "Go", "打开"), th->fg_dim, LUI_FONT_SM);

    char hide_s[32];
    snprintf(hide_s, sizeof(hide_s), lantern_L(&g_home_svc, "%s Hide", "%s 隐藏"), kern_toggle_hotkey_short_label(cfg->toggle_hotkey));
    kern_disp_ui_text_right(696, ty, hide_s, th->fg_dim, LUI_FONT_SM);
}

void home_ui_render(void)
{
    const lantern_theme_t    *th  = kern_get_theme();
    const lantern_settings_t *cfg = kern_get_settings();
    lantern_health_t h;
    kern_get_health(&h);

    uint32_t home_mods[HOME_MAX_MODS];
    uint32_t nmods       = collect_home_modules(home_mods, HOME_MAX_MODS);
    uint32_t total_items = nmods + 1U; /* 系统模块 + 退出到原厂系统 */
    if (g_selected >= total_items) g_selected = 0;
    bool trace = g_log_next_render;
    g_log_next_render = false;
    if (trace)
        lantern_log_printf("HOME render-in sel=%u total=%u\n",
                           (unsigned)g_selected, (unsigned)total_items);

    uint8_t row_font = cfg->ui_large_font ? LUI_FONT_LG : LUI_FONT_SM;
    int     row_fh   = cfg->ui_large_font ? 24 : 19;

    kern_disp_clear(th->bg);

    /* --- 页眉（y=0..50） --- */
    kern_disp_fill_rect(0, 0, 720, 50, th->header_bg);
    kern_disp_fill_rect(0, 50, 720, 1, th->border);
    kern_disp_ui_text(24, 13, LANTERN_VERSION_STR, LCOL_WHITE, LUI_FONT_LG);

    uint32_t sec = h.uptime_ms / 1000U;
    uint32_t mm  = (sec / 60U) % 100U;
    uint32_t ss  = sec % 60U;
    char top_right[32];
    snprintf(top_right, sizeof(top_right), "%02u:%02u", (unsigned)mm, (unsigned)ss);
    kern_disp_ui_text_right(696, 15, top_right, th->fg_dim, LUI_FONT_SM);

    /* --- 菜单行：未选中无边框 --- */
    int row_x = 20;
    int row_w = 680;
    int row_h = 54;
    int pitch = 62;
    int cur_y = 76;

    for (uint32_t v = 0; v < nmods; v++) {
        uint32_t reg_idx = home_mods[v];
        const lantern_module_t *m = kern_module_get(reg_idx);
        mod_status_t st = kern_module_status(reg_idx);
        bool sel = (g_selected == v);

        if (sel) {
            kern_disp_fill_rect(row_x, cur_y, row_w, row_h, th->sel_bg);
            kern_disp_draw_rect(row_x, cur_y, row_w, row_h, th->sel_border);
            kern_disp_ui_icon(row_x + 14, cur_y + (row_h - 10) / 2, LUI_ICON_PTR, LCOL_WHITE);
        }

        int text_y = cur_y + (row_h - row_fh) / 2;
        uint8_t fg = sel ? th->sel_fg : th->fg;
        kern_disp_ui_text(row_x + 34, text_y, mod_display_name(m), fg, row_font);

        /* 右对齐简要状态：失败/降级显状态，其余显设置项数。 */
        const char *st_lbl;
        uint8_t st_c;
        if (st == MOD_FAILED) {
            st_lbl = lantern_L(&g_home_svc, "FAILED", "失败");
            st_c = th->err;
        } else if (st == MOD_DEGRADED) {
            st_lbl = lantern_L(&g_home_svc, "DEGRADED", "已降级");
            st_c = th->err;
        } else {
            st_lbl = lantern_L(&g_home_svc, "15 Items", "15 项");
            st_c = th->fg_dim;
        }
        kern_disp_ui_text_right(row_x + row_w - 18, cur_y + (row_h - 19) / 2, st_lbl, st_c, LUI_FONT_SM);
        cur_y += pitch;
    }

    /* --- 退出到原厂系统（红色关键动作） --- */
    bool shut_sel = (g_selected == nmods);
    int exit_y = cur_y + 6;
    if (shut_sel) {
        kern_disp_fill_rect(row_x, exit_y, row_w, row_h, th->sel_bg);
        kern_disp_draw_rect(row_x, exit_y, row_w, row_h, th->sel_border);
    }
    kern_disp_ui_icon(row_x + 34, exit_y + (row_h - 14) / 2, LUI_ICON_EXIT, th->err);
    kern_disp_ui_text(row_x + 56, exit_y + (row_h - row_fh) / 2, lantern_L(&g_home_svc, "Exit to Stock OS", "退出到原厂系统"), th->err, row_font);

    /* --- 警示横幅（y=402..426） --- */
    if (g_banner[0] && kern_time_ms() < g_banner_until_ms) {
        kern_disp_ui_text(24, 404, g_banner, g_banner_color, LUI_FONT_SM);
    }
    draw_home_footer(th, cfg);
    kern_disp_commit();
    g_last_sec_drawn = sec;
    if (trace)
        lantern_log_printf("HOME render-out sel=%u total=%u\n",
                           (unsigned)g_selected, (unsigned)total_items);
}

void home_ui_tick(void)
{
    uint32_t home_mods[HOME_MAX_MODS];
    uint32_t nmods       = collect_home_modules(home_mods, HOME_MAX_MODS);
    uint32_t total_items = nmods + 1U;
    if (g_selected >= total_items) g_selected = 0;
    bool dirty = false;

    lantern_input_ev_t ev;
    while (kern_input_pop(&ev)) {
        g_last_input_ms = kern_time_ms();
        if (!ev.pressed) continue;
        uint32_t sel_before = g_selected;
        switch ((lantern_btn_t)ev.btn) {
            case LBTN_UP:
                g_selected = (g_selected + total_items - 1U) % total_items;
                dirty = true;
                break;
            case LBTN_DOWN:
                g_selected = (g_selected + 1U) % total_items;
                dirty = true;
                break;
            case LBTN_SET:
            case LBTN_JOY_PRESS:
                if (g_selected < nmods) {
                    (void)kern_launch_module(home_mods[g_selected]);
                    return;
                } else {
                    kern_request_shutdown();
                    return;
                }
            default:
                break;
        }
        if (ev.btn == LBTN_UP || ev.btn == LBTN_DOWN) {
            lantern_log_printf("HOME nav btn=%u sel=%u->%u total=%u\n",
                               (unsigned)ev.btn, (unsigned)sel_before,
                               (unsigned)g_selected, (unsigned)total_items);
            g_log_next_render = true;
        }
    }

    uint32_t sec = kern_time_ms() / 1000U;
    if (dirty || sec != g_last_sec_drawn)
        home_ui_render();
}
