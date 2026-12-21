/*
 * Lumix Lightbulb OS — GPT D 烘焙素材贴图 HUD (kernel/kern_hud_lbui.c)
 *
 * 第一期横屏拍摄态：素材不在载荷里，单独放卡上 \DATA\LBUI.BIN
 * （tools/gen_lbui_pack.py 从 GPT 全元素烘焙包裁子集，约 1.17MB），
 * HUD 进入时一次性全量读入 RAM 并校验版本/大小/CRC32，之后只用
 * RAM 里的素材贴图合成到 960x640 ARGB 平面，运行中不读卡。
 * 文件缺失/版本不符/校验失败：降级回原厂界面（HUD 不进入、
 * 恢复 GR1，见 kern_live_hud_enter），日志写明原因，不带病上屏、
 * 不回旧界面。未定位读数显 --，不画假指针；
 * 非机身格调名与未核实 AFA 不进素材、不显。
 *
 * 素材校验通过才启用本路径；删掉卡上 LBUI.BIN 即降级回原厂。
 * 直绘已真机多轮（20/21 版上机）；本文件是 HUD 唯一绘制路
 * （3.0 批3 删内嵌图集中间代），门控见 kern_hud_lbui_applies。
 */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"
#include "lantern_lbui_index.h"

#define AW 960
#define AH 640
#define LBUI_PATH "\\DATA\\LBUI.BIN"
#define LBUI_RAM_CAP (8U * 1024U * 1024U)

#ifdef LANTERN_HOST_TEST
static uint8_t g_ram[LBUI_RAM_CAP];
#else
/* 暂存窗口（28MiB）：素材被覆盖时下次进入 HUD 校验不过会重新读卡。 */
#define g_ram ((uint8_t *)(uintptr_t)LANTERN_SCRATCH_BASE)
#endif
static bool g_loaded;
static uint32_t g_decoded_len;
#ifdef LANTERN_HOST_TEST
/* Host-test seam: pretend the card asset validated (or not) so HUD
 * state/input tests run without a staged LBUI.BIN.  Sticky until
 * changed; -1 clears it and reports the real card result.  Device
 * builds never compile this. */
static int g_host_loaded_override = -1;
void kern_hud_lbui_host_set_loaded(int loaded)
{
    g_host_loaded_override = loaded < 0 ? -1 : (loaded ? 1 : 0);
}
#endif

bool kern_hud_lbui_loaded(void)
{
#ifdef LANTERN_HOST_TEST
    if (g_host_loaded_override >= 0) return g_host_loaded_override != 0;
#endif
    return g_loaded;
}

/* HUD 唯一门控：素材已加载 + HUD 活跃 + 新界面态（非纯原厂常显）
 * + 页序合法（0 控制中心六卡 / 1 快照）。素材缺失已在进入时降级
 * 回原厂，这里再兜一层，present/首帧只认这一条。 */
bool kern_hud_lbui_applies(void)
{
    return kern_hud_lbui_loaded() && kern_live_hud_active() &&
           !kern_live_hud_stock_shown() && kern_live_hud_page() < 2U;
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFU;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320U & (uint32_t)-(int32_t)(c & 1U));
    }
    return c ^ 0xFFFFFFFFU;
}

/* LZ4 block 解码（生成器同格式），越界即失败。 */
static bool lz4_decode(const uint8_t *src, size_t sn, uint8_t *dst, size_t dn)
{
    size_t si = 0, di = 0;
    while (si < sn) {
        uint8_t tok = src[si++];
        size_t lit = tok >> 4;
        if (lit == 15) {
            uint8_t b;
            do { if (si >= sn) return false; b = src[si++]; lit += b; }
            while (b == 255);
        }
        if (si + lit > sn || di + lit > dn) return false;
        memcpy(dst + di, src + si, lit); si += lit; di += lit;
        if (si >= sn) break;
        if (si + 2 > sn) return false;
        size_t off = rd16(src + si); si += 2;
        if (off == 0 || off > di) return false;
        size_t mlen = (tok & 15U) + 4;
        if ((tok & 15U) == 15) {
            uint8_t b;
            do { if (si >= sn) return false; b = src[si++]; mlen += b; }
            while (b == 255);
        }
        if (di + mlen > dn) return false;
        for (size_t i = 0; i < mlen; i++) { dst[di] = dst[di - off]; di++; }
    }
    return di == dn;
}

/* HUD 进入时调用：已加载且未被覆盖则跳过；失败降级并记日志。 */
void kern_hud_lbui_try_load(void)
{
    if (g_loaded && g_decoded_len == LBUI_PACK_DECODED &&
        crc32_of(g_ram, g_decoded_len) == LBUI_PACK_CRC32)
        return;
    g_loaded = false;
    /* 压缩包读到 RAM 尾部，解码到 RAM 头部，两区不重叠。 */
    uint8_t *stage = g_ram + LBUI_RAM_CAP - LBUI_PACK_SIZE;
    size_t got = 0;
    int rc = kern_osal_file_read(LBUI_PATH, stage, LBUI_PACK_SIZE, &got);
    if (rc != 0 || got != LBUI_PACK_SIZE) {
        lantern_log_printf("LBUI load fail rc=%d got=%u want=%u, degrade to stock\n",
                           rc, (unsigned)got, (unsigned)LBUI_PACK_SIZE);
        return;
    }
    if (memcmp(stage, "LBUI", 4) != 0 || rd32(stage + 4) != LBUI_PACK_VERSION ||
        rd32(stage + 8) != LBUI_PACK_COUNT || rd32(stage + 12) != LBUI_PACK_SIZE ||
        rd32(stage + 16) != LBUI_PACK_CRC32 ||
        rd32(stage + 20) != LBUI_PACK_DECODED) {
        lantern_log_printf("LBUI header mismatch, degrade to stock\n");
        return;
    }
    if (!lz4_decode(stage + 32, LBUI_PACK_SIZE - 32, g_ram, LBUI_PACK_DECODED) ||
        crc32_of(g_ram, LBUI_PACK_DECODED) != LBUI_PACK_CRC32) {
        lantern_log_printf("LBUI decode/crc fail, degrade to stock\n");
        return;
    }
    g_decoded_len = LBUI_PACK_DECODED;
    g_loaded = true;
    lantern_log_printf("LBUI loaded %u bytes card, %u decoded, %u elements\n",
                       (unsigned)LBUI_PACK_SIZE, (unsigned)g_decoded_len,
                       (unsigned)LBUI_PACK_COUNT);
}

/* ---- 贴图合成 ---- */
typedef struct { uint32_t *dst; int pitch; } canvas_t;

static void px_over(canvas_t *c, int x, int y, const uint8_t *rgba)
{
    int a = rgba[3];
    if (a == 0 || x < 0 || x >= AW || y < 0 || y >= AH) return;
    uint32_t *p = c->dst + (size_t)y * (size_t)c->pitch + x;
    if (a == 255) {
        *p = 0xFF000000U | ((uint32_t)rgba[2] << 16) |
             ((uint32_t)rgba[1] << 8) | rgba[0];
        return;
    }
    uint32_t d = *p;
    int da = (int)(d >> 24);
    int oa = a + da * (255 - a) / 255;
    if (oa <= 0) { *p = 0; return; }
    int r = (rgba[0] * a + (int)(d & 0xFFU) * da * (255 - a) / 255) / oa;
    int g = (rgba[1] * a + (int)((d >> 8) & 0xFFU) * da * (255 - a) / 255) / oa;
    int b = (rgba[2] * a + (int)((d >> 16) & 0xFFU) * da * (255 - a) / 255) / oa;
    *p = ((uint32_t)oa << 24) | ((uint32_t)b << 16) |
         ((uint32_t)g << 8) | (uint32_t)r;
}

/* 元素索引项 20 字节：id,w,h,rsv,x,y,off,len（off 相对解码区首）。 */
static int g_blit_alpha = 255;
/* 贴图快路径（降耗第二步 2026-12-21）：游标逐行推进，去逐像素
 * idx%w / idx/w 取模除法；不透明像素整行段拷贝——源 RGBA 字节序
 * 与平面打包字 0xFFBBGGRR 的小端字节序 [R,G,B,FF] 完全一致，
 * alpha=255 的整行段可 memcpy；纯色不透明段整行段填字。
 * 半透明仍走 px_over 原整数混合公式，一字不改。视觉逐字节不变
 * 由 host 帧对比用例证明（合成素材覆盖三类 tag/半透明/裁剪/
 * 跨行 run，与旧逐像素算法参考实现整帧 memcmp）。 */
typedef struct { int x, y, x0, w; } blit_cursor_t;
static void cursor_advance(blit_cursor_t *cur, int n)
{
    if (n <= 0) return;
    int col = cur->x - cur->x0 + n;
    cur->y += col / cur->w;
    cur->x = cur->x0 + col % cur->w;
}
/* 当前行内从游标起最多可连续处理像素数（不跨行）。 */
static int cursor_row_left(const blit_cursor_t *cur)
{
    return cur->x0 + cur->w - cur->x;
}
static bool blit_id(canvas_t *c, uint16_t id, int ox, int oy)
{
    if (!g_loaded || id >= LBUI_PACK_COUNT) return false;
    const uint8_t *e = g_ram + (size_t)id * 20U;
    if (rd16(e) != id) return false;
    int w = rd16(e + 2), h = rd16(e + 4);
    int x = (int16_t)rd16(e + 8) + ox, y = (int16_t)rd16(e + 10) + oy;
    const uint8_t *p = g_ram + rd32(e + 12);
    const uint8_t *end = p + rd32(e + 16);
    int idx = 0, total = w * h;
    if (w <= 0 || total <= 0) return total >= 0 && idx >= total;
    blit_cursor_t cur = { x, y, x, w };
    while (p < end && idx < total) {
        uint8_t tag = *p++;
        if (p + 2 > end) return false;
        int count = rd16(p); p += 2;
        /* 越界检查用未截断 count，与旧逐像素版口径一致。 */
        if (tag == 2 && p + (size_t)count * 4 > end) return false;
        if (count > total - idx) count = total - idx;
        if (tag == 0) { cursor_advance(&cur, count); idx += count; continue; }
        if (tag == 1) {
            if (p + 4 > end) return false;
            uint8_t q[4] = { p[0], p[1], p[2],
                             (uint8_t)(p[3] * g_blit_alpha / 255) };
            p += 4;
            if (q[3] == 0) { cursor_advance(&cur, count); idx += count; continue; }
            if (q[3] == 255) {
                uint32_t word = 0xFF000000U | ((uint32_t)q[2] << 16) |
                                ((uint32_t)q[1] << 8) | q[0];
                int left = count;
                while (left > 0) {
                    int seg = cursor_row_left(&cur);
                    if (seg > left) seg = left;
                    if (cur.y >= 0 && cur.y < AH) {
                        int sx = cur.x < 0 ? 0 : cur.x;
                        int ex = cur.x + seg > AW ? AW : cur.x + seg;
                        uint32_t *dst = c->dst +
                            (size_t)cur.y * (size_t)c->pitch + sx;
                        for (int i = 0; i < ex - sx; i++) dst[i] = word;
                    }
                    cursor_advance(&cur, seg);
                    left -= seg;
                }
                idx += count;
                continue;
            }
            for (int i = 0; i < count; i++) {
                px_over(c, cur.x, cur.y, q);
                cursor_advance(&cur, 1);
            }
            idx += count;
        } else if (tag == 2) {
            int left = count;
            while (left > 0) {
                int seg = cursor_row_left(&cur);
                if (seg > left) seg = left;
                if (g_blit_alpha == 255 && cur.y >= 0 && cur.y < AH) {
                    /* 行内不透明连续段整段 memcpy；段内遇半透明/
                     * 透明像素即断段走逐像素。 */
                    int i = 0;
                    while (i < seg) {
                        if (p[(size_t)i * 4U + 3U] != 255U) break;
                        i++;
                    }
                    if (i > 0) {
                        int sx = cur.x < 0 ? -cur.x : 0;
                        int ex = cur.x + i > AW ? AW - cur.x : i;
                        if (ex > sx)
                            memcpy(c->dst + (size_t)cur.y * (size_t)c->pitch +
                                       cur.x + sx,
                                   p + (size_t)sx * 4U,
                                   (size_t)(ex - sx) * 4U);
                        cursor_advance(&cur, i);
                        p += (size_t)i * 4U;
                        left -= i;
                        continue;
                    }
                }
                uint8_t q[4] = { p[0], p[1], p[2],
                                 (uint8_t)(p[3] * g_blit_alpha / 255) };
                px_over(c, cur.x, cur.y, q);
                cursor_advance(&cur, 1);
                p += 4;
                left--;
            }
            idx += count;
        } else return false;
    }
    return idx >= total;
}
static bool blit(canvas_t *c, uint16_t id) { return blit_id(c, id, 0, 0); }

#ifdef LANTERN_HOST_TEST
/* Host 帧对比 seam：装入合成素材包（索引+元素字节）并直接贴图，
 * 供快路径与旧逐像素参考实现整帧 memcmp。真机构建不编译。 */
void kern_hud_lbui_host_install_pack(const uint8_t *pack, size_t len)
{
    if (len > LBUI_RAM_CAP) len = LBUI_RAM_CAP;
    memcpy(g_ram, pack, len);
    g_decoded_len = (uint32_t)len;
    g_loaded = true;
}
void kern_hud_lbui_host_uninstall_pack(void)
{
    g_loaded = false;
    g_decoded_len = 0;
}
#endif
static bool blit_id(canvas_t *c, uint16_t id, int ox, int oy);
#ifdef LANTERN_HOST_TEST
bool kern_hud_lbui_host_blit(uint32_t *dst, int pitch_words, uint16_t id,
                             int ox, int oy, int alpha)
{
    canvas_t cv = { dst, pitch_words };
    int saved = g_blit_alpha;
    g_blit_alpha = alpha;
    bool ok = blit_id(&cv, id, ox, oy);
    g_blit_alpha = saved;
    return ok;
}
#endif

static const lbui_word_t *find_word(const lbui_word_t *t, size_t n,
                                    const char *text)
{
    for (size_t i = 0; i < n; i++)
        if (!strcmp(t[i].text, text)) return &t[i];
    return NULL;
}
#define FIND(t, s) find_word(t, sizeof(t) / sizeof((t)[0]), s)

/* 动态字形拼读数：锚点+对齐，缺字跳过（不补绘）。 */
static void glyph_text(canvas_t *c, const lbui_glyph_t *g, size_t n,
                       int ax, int ay, int align, const char *s)
{
    int width = 0;
    for (const char *p = s; *p; p++)
        for (size_t i = 0; i < n; i++)
            if (g[i].cp == (uint8_t)*p) { width += g[i].adv; break; }
    int pen = align == 2 ? ax - width : align == 1 ? ax - width / 2 : ax;
    for (const char *p = s; *p; p++) {
        for (size_t i = 0; i < n; i++) {
            if (g[i].cp != (uint8_t)*p) continue;
            const uint8_t *e = g_ram + (size_t)g[i].id * 20U;
            blit_id(c, g[i].id, pen + g[i].dx - (int16_t)rd16(e + 8),
                    ay + g[i].dy - (int16_t)rd16(e + 10));
            pen += g[i].adv;
            break;
        }
    }
}
#define GLYPH(c, slot, SLOT, s) do { \
    const int sl_[3] = LBUI_SLOT_##SLOT; \
    glyph_text(c, lbui_glyphs_##slot, \
               sizeof(lbui_glyphs_##slot) / sizeof(lbui_glyphs_##slot[0]), \
               sl_[0], sl_[1], sl_[2], s); } while (0)

/* EV 调整态展开：平时短弧 ±3（GPT原样），EV键呼出后长弧 ±5，
 * 停手约150帧自动收回。EV键位尚未映射（输入层无EV键事件），
 * 触发入口先备好，映射定位后接线；模拟器可直接调用验证。 */
static int g_ev_expand_frames;   /* >0 展开中，含淡入前8帧 */
void kern_hud_lbui_ev_expand(void) { g_ev_expand_frames = 158; }
bool kern_hud_lbui_ev_expanded(void) { return g_ev_expand_frames > 0; }
int kern_hud_lbui_ev_frames(void) { return g_ev_expand_frames; }

/* 快捷菜单 GPT 风格定版（yun 2026-12-20 认可）：只控制中心六卡
 * 显示层，去快捷工具页签、tools 原型不上。三开关真实状态未定位，
 * 显 -- 不画假开关（SET 仍切本机叠加层，状态定位后再显真值）；
 * 格调/白平衡/AF 只显当前值、改值走原厂菜单，未定位显 --。
 * 触发：Q 开/关、四向网格选择（上下±3、左右±1）、PLAY 翻页、
 * DISP 切纯原厂常显；触屏下拉通道未接，靠 input_shadow 影子
 * 日志定位后再接。 */
static void cc_switch_tile(canvas_t *c, uint16_t base_off, uint16_t title,
                           uint16_t value_unknown, bool sel)
{
    blit(c, base_off);
    if (sel) { g_blit_alpha = 90; blit(c, base_off); g_blit_alpha = 255; }
    blit(c, title);
    blit(c, value_unknown);   /* --，不画开关图形 */
}
static void cc_value_tile(canvas_t *c, uint16_t base_normal, bool sel,
                          uint16_t title, uint16_t icon, uint16_t value)
{
    blit(c, (uint16_t)(base_normal + (sel ? 1 : 0)));
    blit(c, title);
    blit(c, value);
    blit(c, icon);
}
/* 机内中文小字形绘制（临时标记/快照页标签共用，不补烘素材）。 */
static void draw_zh_cps(canvas_t *c, int x, int y, int scale,
                        const uint32_t *cps, int n)
{
    int pen = x;
    for (int i = 0; i < n; i++) {
        int xoff = 0, gw = 0, adv = 0;
        const uint64_t *rows = kern_disp_zh_sm_glyph(cps[i], &xoff, &gw, &adv);
        if (!rows) { pen += 24 * scale; continue; }
        for (int r = 0; r < 24; r++) {
            uint64_t bits = rows[r];
            if (!bits) continue;
            for (int col = 0; col < gw; col++) {
                uint32_t lvl = (uint32_t)((bits >> (62 - 2 * col)) & 3ULL);
                if (!lvl) continue;
                uint32_t a = lvl == 3U ? 255U : lvl == 2U ? 170U : 85U;
                uint8_t rgba[4] = { 255, 255, 255, (uint8_t)a };
                int px = pen + (xoff + col) * scale, py = y + r * scale;
                for (int dy = 0; dy < scale; dy++)
                    for (int dx = 0; dx < scale; dx++)
                        px_over(c, px + dx, py + dy, rgba);
            }
        }
        pen += adv * scale;
    }
}
#define ZH(c,x,y,sc,...) do { static const uint32_t z_[] = { __VA_ARGS__ }; \
    draw_zh_cps(c,x,y,sc,z_,(int)(sizeof(z_)/sizeof(z_[0]))); } while (0)

/* 临时快照卡标记（yun 2026-12-21 批准，采集做完移除）：不补烘素材，
 * 机内绘制盖住原对焦框卡标题/值位——深色底 + 琥珀边 + 中文「快照」
 * （机内小号字形 2 倍放大）。卡几何取素材实测：底板 x351 y150
 * 258x121，标题 x372 y180。 */
static void draw_snap_card_mark(canvas_t *c, bool sel)
{
    blit(c, LBUI_L_CC_CENTER_FOCUS_BASE_OFF);
    if (sel) { g_blit_alpha = 90; blit(c, LBUI_L_CC_CENTER_FOCUS_BASE_OFF); g_blit_alpha = 255; }
    const int bx = 365, by = 168, bw = 170, bh = 72;
    for (int y = by; y < by + bh; y++)
        for (int x = bx; x < bx + bw; x++) {
            bool edge = x < bx + 3 || x >= bx + bw - 3 ||
                        y < by + 3 || y >= by + bh - 3;
            c->dst[(size_t)y * (size_t)c->pitch + x] =
                edge ? 0xFF42B6FFU : 0xF0141418U;  /* 平面 BGR 打包，琥珀 */
        }
    static const uint32_t cps[2] = { 0x5FEBU, 0x7167U };  /* 快照 */
    int pen = bx + 36;
    for (int i = 0; i < 2; i++) {
        int xoff = 0, gw = 0, adv = 0;
        const uint64_t *rows = kern_disp_zh_sm_glyph(cps[i], &xoff, &gw, &adv);
        if (!rows) continue;
        for (int r = 0; r < 24; r++) {
            uint64_t bits = rows[r];
            if (!bits) continue;
            for (int col = 0; col < gw; col++) {
                uint32_t lvl = (uint32_t)((bits >> (62 - 2 * col)) & 3ULL);
                if (!lvl) continue;
                uint32_t a = lvl == 3U ? 255U : lvl == 2U ? 170U : 85U;
                uint8_t rgba[4] = { 255, 255, 255, (uint8_t)a };
                int px = pen + (xoff + col) * 2, py = by + 12 + r * 2;
                px_over(c, px, py, rgba);     px_over(c, px + 1, py, rgba);
                px_over(c, px, py + 1, rgba); px_over(c, px + 1, py + 1, rgba);
            }
        }
        pen += adv * 2;
    }
}
/* 临时退出条标记（yun 2026-12-21 批准，后期正式设计替换）：六卡下方
 * 机内绘制「退出原厂」，不补烘素材；选中红边，未选中暗边。 */
static void draw_exit_bar_mark(canvas_t *c, bool sel)
{
    const int bx = 93, by = 432, bw = 774, bh = 64;
    for (int y = by; y < by + bh; y++)
        for (int x = bx; x < bx + bw; x++) {
            bool edge = x < bx + 3 || x >= bx + bw - 3 ||
                        y < by + 3 || y >= by + bh - 3;
            c->dst[(size_t)y * (size_t)c->pitch + x] =
                edge ? (sel ? 0xFF3C3CE6U : 0xFF5A5A5AU) : 0xF0141418U;
        }
    static const uint32_t cps[4] = { 0x9000U, 0x51FAU, 0x539FU, 0x5382U };
    int pen = bx + bw / 2 - 84;
    for (int i = 0; i < 4; i++) {
        int xoff = 0, gw = 0, adv = 0;
        const uint64_t *rows = kern_disp_zh_sm_glyph(cps[i], &xoff, &gw, &adv);
        if (!rows) continue;
        for (int r = 0; r < 24; r++) {
            uint64_t bits = rows[r];
            if (!bits) continue;
            for (int col = 0; col < gw; col++) {
                uint32_t lvl = (uint32_t)((bits >> (62 - 2 * col)) & 3ULL);
                if (!lvl) continue;
                uint32_t a = lvl == 3U ? 255U : lvl == 2U ? 170U : 85U;
                uint8_t rgba[4] = { 255, 255, 255, (uint8_t)a };
                int px = pen + (xoff + col) * 2, py = by + 8 + r * 2;
                px_over(c, px, py, rgba);     px_over(c, px + 1, py, rgba);
                px_over(c, px, py + 1, rgba); px_over(c, px + 1, py + 1, rgba);
            }
        }
        pen += adv * 2;
    }
}
static void draw_cc(canvas_t *c, const lantern_live_hud_state_t *st)
{
    uint8_t sel = kern_live_hud_selection();
    char buf[48];
    blit(c, LBUI_L_CC_BACKDROP);
    blit(c, LBUI_L_CC_TABS_CENTER_SELECTED);
    blit(c, LBUI_L_CC_TABS_CENTER_UNDERLINE);
    blit(c, LBUI_L_CC_CLOSE_BASE);
    blit(c, LBUI_L_CC_CLOSE_ICON);
    cc_switch_tile(c, LBUI_L_CC_CENTER_GRID_BASE_OFF,
                   LBUI_L_CC_CENTER_GRID_TITLE,
                   LBUI_L_CC_CENTER_GRID_VALUE_UNKNOWN, sel == 0U);
    draw_snap_card_mark(c, sel == 1U);  /* 临时：对焦框卡换 RAM 快照 */
    cc_switch_tile(c, LBUI_L_CC_CENTER_EXPAND_BASE_OFF,
                   LBUI_L_CC_CENTER_EXPAND_TITLE,
                   LBUI_L_CC_CENTER_EXPAND_VALUE_UNKNOWN, sel == 2U);
    const lbui_word_t *style = FIND(lbui_cc_styles, st->style);
    cc_value_tile(c, LBUI_L_CC_CENTER_STYLE_BASE_NORMAL, sel == 3U,
                  LBUI_L_CC_CENTER_STYLE_TITLE, LBUI_L_CC_CENTER_STYLE_ICON,
                  style ? style->id : LBUI_L_CC_CENTER_STYLE_VALUE_UNKNOWN);
    const lbui_word_t *wb = FIND(lbui_cc_wb, st->wb);
    cc_value_tile(c, LBUI_L_CC_CENTER_WB_BASE_NORMAL, sel == 4U,
                  LBUI_L_CC_CENTER_WB_TITLE, LBUI_L_CC_CENTER_WB_ICON,
                  wb ? wb->id : LBUI_L_CC_CENTER_WB_VALUE_UNKNOWN);
    uint16_t afv = LBUI_L_CC_CENTER_AF_VALUE_UNKNOWN;
    if (!strcmp(st->focus, "MF")) afv = LBUI_L_CC_CENTER_AF_VALUE_MF_OFF;
    else if (!strcmp(st->focus, "AFS") || !strcmp(st->focus, "AFC")) {
        const char *det = (st->detect[0] && strcmp(st->detect, "--"))
                              ? st->detect : "\xe5\x85\xb3";
        snprintf(buf, sizeof(buf), "%s \xc2\xb7 %s", st->focus, det);
        const lbui_word_t *af = FIND(lbui_cc_af, buf);
        if (af) afv = af->id;
    }
    cc_value_tile(c, LBUI_L_CC_CENTER_AF_BASE_NORMAL, sel == 5U,
                  LBUI_L_CC_CENTER_AF_TITLE, LBUI_L_CC_CENTER_AF_ICON, afv);
    draw_exit_bar_mark(c, sel == 6U);  /* 临时：彻底退出恢复原厂 */
}

/* 快照页：cc backdrop 底板 + 机内中文标签 + 字形槽数字。
 * 批2 极简版只画数字三行（0/640/0）无文字，真机不可读；
 * 标签用机内小字形 2 倍绘制，不新增烘焙元素。状态/输入/保存
 * 逻辑在 kern_live_hud.c（PLAY 翻页、L/R 切字段、U/D 调值、
 * SET 保存、Q 关闭）。 */
static void draw_snapshot(canvas_t *c)
{
    char buf[16];
    blit(c, LBUI_L_CC_BACKDROP);
    ZH(c, 86, 96, 2, 0x5185U, 0x5B58U, 0x5FEBU, 0x7167U); /* 内存快照 */
    ZH(c, 86, 200, 2, 0x5B57U, 0x6BB5U);                   /* 字段 */
    static const uint32_t k_field_names[5][3] = {
        { 0x611FU, 0x5149U, 0x5EA6U },  /* 感光度 */
        { 0x5149U, 0x5708U, 0U },       /* 光圈 */
        { 0x5FEBU, 0x95E8U, 0U },       /* 快门 */
        { 0x767DU, 0x5E73U, 0x8861U },  /* 白平衡 */
        { 0x7535U, 0x91CFU, 0U },       /* 电量 */
    };
    uint32_t f = kern_live_hud_snap_field();
    if (f < 5U)
        draw_zh_cps(c, 300, 200, 2, k_field_names[f],
                    k_field_names[f][2] ? 3 : 2);
    snprintf(buf, sizeof(buf), "%u", (unsigned)f);
    glyph_text(c, lbui_glyphs_count,
               sizeof(lbui_glyphs_count) / sizeof(lbui_glyphs_count[0]),
               560, 200, 0, buf);
    ZH(c, 86, 300, 2, 0x6570U, 0x503CU);                   /* 数值 */
    snprintf(buf, sizeof(buf), "%u", (unsigned)kern_live_hud_snap_value());
    glyph_text(c, lbui_glyphs_iso,
               sizeof(lbui_glyphs_iso) / sizeof(lbui_glyphs_iso[0]),
               300, 300, 0, buf);
    ZH(c, 86, 380, 2, 0x5DF2U, 0x4FDDU, 0x5B58U);          /* 已保存 */
    snprintf(buf, sizeof(buf), "%u", (unsigned)kern_live_hud_snap_saved());
    glyph_text(c, lbui_glyphs_count,
               sizeof(lbui_glyphs_count) / sizeof(lbui_glyphs_count[0]),
               300, 380, 0, buf);
    /* 左右切字段 上下调数值 确认保存 */
    ZH(c, 86, 500, 2, 0x5DE6U, 0x53F3U, 0x5207U, 0x5B57U, 0x6BB5U,
       0x4E0AU, 0x4E0BU, 0x8C03U, 0x6570U, 0x503CU,
       0x786EU, 0x8BA4U, 0x4FDDU, 0x5B58U);
}

/* 临时触摸反馈脉冲（影子门控，触摸通道定位后移除）：input_shadow
 * 开启且影子日志记录到非按键事件时，画琥珀边框 + 圆点约 400 ms，
 * 只证明事件到达，不代表已定位触摸。纯原厂态平面已释放，不画。 */
static void draw_shadow_pulse(canvas_t *c)
{
    if (!kern_input_shadow_pulse_active()) return;
    const uint32_t col = 0xFF42B6FFU;   /* 平面 BGR 打包，琥珀 */
    const int x0 = 8, y0 = 8, x1 = AW - 9, y1 = AH - 9, t = 6;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++)
            if (x < x0 + t || x > x1 - t || y < y0 + t || y > y1 - t)
                c->dst[(size_t)y * (size_t)c->pitch + x] = col;
    const int cx = AW / 2, cy = 72, r = 14;
    for (int y = cy - r; y <= cy + r; y++)
        for (int x = cx - r; x <= cx + r; x++)
            if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r)
                c->dst[(size_t)y * (size_t)c->pitch + x] = col;
}

void kern_hud_lbui_draw(uint32_t *dst, int pitch_words)
{
    /* loaded() 而非 g_loaded：真机两者等价，host seam 可单独验脉冲/
     * 快照标记等机内绘制（素材贴图仍由 blit_id 的 g_loaded 门控）。 */
    if (!dst || !kern_hud_lbui_loaded()) return;
    for (int y = 0; y < AH; y++)
        memset(dst + (size_t)y * (size_t)pitch_words, 0,
               (size_t)AW * sizeof(uint32_t));
    canvas_t cv = { dst, pitch_words };
    canvas_t *c = &cv;
    lantern_live_hud_state_t st;
    kern_live_hud_get_state(&st);
    if (kern_live_hud_control_open()) {
        if (kern_live_hud_page() == 0U) draw_cc(c, &st);
        else draw_snapshot(c);
        draw_shadow_pulse(c);   /* 临时脉冲，定位后移除 */
        return;
    }
    bool video = st.recording ||
                 st.ev_comp_medium == LHUD_EV_MEDIUM_VIDEO;
    char buf[32];

    blit(c, video ? LBUI_L_HUD_SHADE_VIDEO : LBUI_L_HUD_SHADE_PHOTO);
    blit(c, LBUI_L_HUD_SHADE_BOTTOM);
    if (video) blit(c, LBUI_L_VIDEO_FRAME);
    if (!st.recording) blit(c, LBUI_L_HUD_PULL);
    if (kern_live_hud_grid_on()) blit(c, LBUI_L_HUD_GRID);

    if (kern_live_hud_details_on()) {
        /* 左上：格调整词 + 分隔 + 色温/白平衡词 + 微调图标 */
        const lbui_word_t *style = FIND(lbui_styles, st.style);
        int shift = 0;
        if (style && strcmp(st.style, "--")) {
            blit(c, style->id);
            const uint8_t *e = g_ram + (size_t)style->id * 20U;
            int end = style->x + rd16(e + 2);
            blit_id(c, LBUI_L_HUD_STYLE_SEPARATOR, end + 9 - 146, 0);
            if (end + 27 > 167) shift = end + 27 - 167;
        } else {
            blit(c, LBUI_L_STYLE_NAME_42);
            blit(c, LBUI_L_HUD_STYLE_SEPARATOR_UNKNOWN);
        }
        if (st.wb[0] >= '0' && st.wb[0] <= '9') {
            snprintf(buf, sizeof(buf), "%sK", st.wb);
            const int sl[3] = LBUI_SLOT_KELVIN;
            glyph_text(c, lbui_glyphs_kelvin,
                       sizeof(lbui_glyphs_kelvin) / sizeof(lbui_glyphs_kelvin[0]),
                       sl[0] + shift, sl[1], sl[2], buf);
            blit_id(c, LBUI_L_WB_DRIFT_OFF, shift, 0);
        } else {
            const lbui_word_t *wb = FIND(lbui_wb_modes, st.wb);
            if (wb) blit_id(c, wb->id, shift, 0);
            else blit_id(c, LBUI_L_WB_UNKNOWN, shift, 0);
        }
        /* 右上：卡图标 + 可拍张数/余量 + 电量格 */
        blit(c, st.card_present == 1U
                    ? (video ? LBUI_L_STORAGE_VIDEO : LBUI_L_STORAGE_PHOTO)
                    : LBUI_L_STORAGE_UNKNOWN);
        GLYPH(c, count, COUNT, video && st.remaining[0] ? st.remaining
                        : st.shots[0] ? st.shots : "--");
        if (st.battery_bars == LHUD_BATT_UNKNOWN)
            blit(c, LBUI_L_POWER_UNKNOWN);
        else if (st.battery_bars == LHUD_BATT_RED_BLINK)
            blit(c, st.battery_blink_on ? LBUI_L_POWER_LEVEL_0
                                        : LBUI_L_POWER_FLASH_DIM);
        else
            blit(c, (uint16_t)(LBUI_L_POWER_LEVEL_0 +
                               kern_live_hud_battery_segments(st.battery_bars)));
    }

    /* 视频状态：录制条/待机 + 规格未知 + 时间码电平 -- */
    if (video) {
        if (st.recording) {
            blit(c, LBUI_L_VIDEO_BASE_VIEW);
            blit(c, LBUI_L_VIDEO_DOT_VIEW);
            blit(c, LBUI_L_VIDEO_REC_VIEW);
            uint32_t sec = st.rec_ms / 1000U;
            snprintf(buf, sizeof(buf), "%02u:%02u:%02u",
                     (unsigned)((sec / 3600U) % 100U),
                     (unsigned)((sec / 60U) % 60U), (unsigned)(sec % 60U));
            GLYPH(c, rec, REC, buf);
        } else {
            blit(c, LBUI_L_VIDEO_STANDBY_BASE);
            blit(c, LBUI_L_VIDEO_STANDBY);
        }
        blit(c, LBUI_L_VIDEO_QUALITY_4);
        blit(c, LBUI_L_VIDEO_STATUS_0);
        blit(c, LBUI_L_VIDEO_STATUS_1);
    }

    /* 左下：档位 + 分隔 + AF（AFA 未核实显 --）+ 检测图标 */
    const lbui_word_t *mode = FIND(lbui_modes, st.mode);
    if (mode) blit(c, mode->id); else blit(c, LBUI_L_MODE_M_20);
    blit(c, mode ? LBUI_L_HUD_MODE_SEPARATOR
                 : LBUI_L_HUD_MODE_SEPARATOR_UNKNOWN);
    const lbui_word_t *af = FIND(lbui_afs, st.focus);
    if (af && strcmp(st.focus, "--")) blit(c, af->id);
    else blit(c, LBUI_L_MODE_AF_3);
    static const struct { const char *t; uint16_t id; } det[] = {
        { "\xe4\xba\xba", LBUI_L_DETECTION_PERSON },
        { "\xe5\x8a\xa8\xe7\x89\xa9", LBUI_L_DETECTION_ANIMAL },
        { "\xe6\xb1\xbd\xe8\xbd\xa6", LBUI_L_DETECTION_CAR },
        { "\xe6\x91\xa9\xe6\x89\x98\xe8\xbd\xa6", LBUI_L_DETECTION_MOTORCYCLE },
        { "\xe7\x81\xab\xe8\xbd\xa6", LBUI_L_DETECTION_TRAIN },
        { "\xe9\xa3\x9e\xe6\x9c\xba", LBUI_L_DETECTION_AIRPLANE },
    };
    for (size_t i = 0; i < sizeof(det) / sizeof(det[0]); i++)
        if (!strcmp(st.detect, det[i].t)) blit(c, det[i].id);

    /* 曝光弧：平时短弧 -3..+3（GPT原样，端点不显±3以外）；
     * EV调整态展开长弧 -5..+5 显示±5；视频恒短弧。未知无指针。 */
    bool expanded = !video && g_ev_expand_frames > 0;
    int fade = 255;
    if (expanded) {
        int age = 158 - g_ev_expand_frames;
        if (age < 8) fade = 40 + age * 215 / 8;
        g_ev_expand_frames--;
    }
    int limit = expanded ? 15 : 9;
    char ev_s[12];
    kern_live_hud_ev_scale_text(&st, ev_s, sizeof(ev_s));
    bool ev_valid = strcmp(ev_s, "--") != 0;
    int sel = st.ev_thirds;
    if (sel > limit) sel = limit;
    if (sel < -limit) sel = -limit;
    uint16_t arc;
    if (!ev_valid)
        arc = expanded ? LBUI_L_ARC_NORMAL_5_UNKNOWN
                       : LBUI_L_ARC_NORMAL_3_UNKNOWN;
    else if (sel == 0)
        arc = expanded ? LBUI_L_ARC_NORMAL_5_ZERO : LBUI_L_ARC_NORMAL_3_ZERO;
    else if (sel > 0)
        arc = (uint16_t)((expanded ? LBUI_L_ARC_NORMAL_5_POS_1
                                   : LBUI_L_ARC_NORMAL_3_POS_1) + sel - 1);
    else
        arc = (uint16_t)((expanded ? LBUI_L_ARC_NORMAL_5_NEG_1
                                   : LBUI_L_ARC_NORMAL_3_NEG_1) - sel - 1);
    if (expanded && fade < 255) {
        uint16_t short_arc = !ev_valid ? LBUI_L_ARC_NORMAL_3_UNKNOWN
            : sel == 0 ? LBUI_L_ARC_NORMAL_3_ZERO
            : sel > 0 ? (uint16_t)(LBUI_L_ARC_NORMAL_3_POS_1 +
                                   (sel > 9 ? 9 : sel) - 1)
                      : (uint16_t)(LBUI_L_ARC_NORMAL_3_NEG_1 +
                                   (sel < -9 ? 9 : -sel) - 1);
        g_blit_alpha = 255 - fade;
        blit_id(c, short_arc, 0, (255 - fade) / 32);
        g_blit_alpha = fade;
        blit_id(c, arc, 0, -(255 - fade) / 32);
        g_blit_alpha = 255;
    } else blit(c, arc);
    uint16_t ev_icon;
    if (!ev_valid) ev_icon = LBUI_L_EV_NORMAL_UNKNOWN_ICON;
    else if (sel == 0) ev_icon = LBUI_L_EV_NORMAL_ZERO_ICON;
    else if (sel > 0) ev_icon = (uint16_t)(LBUI_L_EV_NORMAL_POS_1_ICON + sel - 1);
    else ev_icon = (uint16_t)(LBUI_L_EV_NORMAL_NEG_1_ICON - sel - 1);
    blit(c, ev_icon);
    GLYPH(c, ev, EV, ev_s);

    /* 曝光三要素字形拼读数，不显示影子标记（yun 定） */
    GLYPH(c, shutter, SHUTTER, st.shutter[0] ? st.shutter : "--");
    if (st.lens[0] == 'f' && st.lens[1] == '/')
        snprintf(buf, sizeof(buf), "F%s", st.lens + 2);
    else
        snprintf(buf, sizeof(buf), "%s", st.lens[0] ? st.lens : "--");
    GLYPH(c, aperture, APERTURE, buf);
    const char *iso = st.iso[0] ? st.iso : "--";
    int extra = (int)strlen(iso) - 3;
    blit_id(c, strcmp(iso, "--") ? LBUI_L_EXPOSURE_ISO_LABEL_DEFAULT
                                 : LBUI_L_EXPOSURE_ISO_LABEL_UNKNOWN,
            extra > 0 ? -extra * 28 : 0, 0);
    GLYPH(c, iso, ISO, iso);
    (void)st.iso_auto;  /* 自动 ISO 实际值未定位，iso 位已显 -- */
    draw_shadow_pulse(c);   /* 临时脉冲，定位后移除 */
}
