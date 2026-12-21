/*
 * Lumix Lightbulb OS v0.2 — Single-Owner TSK4302 Input Manager (kernel/kern_input.c)
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include "lantern_internal.h"
#include "lantern_btn_boot_stub.h"

#define INPUT_Q_CAP 64U

static lantern_input_ev_t g_ev_q[INPUT_Q_CAP];
static volatile uint32_t  g_ev_head = 0;
static volatile uint32_t  g_ev_tail = 0;

/* 降耗第二步（2026-12-21）：拍摄态主循环睡眠 25->50 ms。钩子此前
 * 只更新 g_bank_now、边沿靠主循环轮询比对，50 ms 内按下又松开会
 * 被吞（prev 与 cur 同为松开）。改为钩子把每次键位变化的快照
 * 入环（只入环、不格式化、不落卡），主循环逐个排空做边沿判定，
 * 短按不丢；响应延迟上限 = 睡眠 50 ms + 一轮处理。环满丢弃计数
 * 并在排空后以最新键位补一次同步，不静默错位。 */
#define BANK_RING_CAP 128U
typedef struct { uint32_t cur[3]; uint32_t time_ms; } bank_rec_t;
static bank_rec_t g_bank_ring[BANK_RING_CAP];
static volatile uint32_t g_bank_ring_head = 0;
static uint32_t g_bank_ring_tail = 0;
static uint32_t g_bank_ring_last[3];
static volatile uint32_t g_bank_ring_dropped = 0;
static volatile uint32_t g_bank_ring_overflow = 0;

static uint32_t g_held_mask        = 0;

/* Key-event log ring (yun 2026-12-18): push_ev runs in the packet/hook
 * path, so it only records {btn, edge, ms, hold} into this ring -- no
 * formatting, no card I/O there. kern_input_log_drain() runs on the main
 * loop and turns records into LBLOG lines. Volume: edges only, a human
 * makes <10/s, ~40 B/line, so <400 B/s into RAM; the card flush is
 * already rate-limited to once per 3 s and the file caps at 2 MiB.
 * Overflow drops records and reports the count once, never blocks. */
#define KEY_LOG_CAP 64U
#define KEY_LONG_MS 500U
typedef struct { uint8_t btn; uint8_t pressed; uint16_t hold_ms; uint32_t time_ms; } key_log_rec_t;
static key_log_rec_t g_key_log[KEY_LOG_CAP];
static volatile uint32_t g_key_log_head = 0;
static uint32_t g_key_log_tail = 0;
static volatile uint32_t g_key_log_dropped = 0;
static uint32_t g_key_down_ms[LBTN_COUNT];

static void key_log_note(lantern_btn_t btn, bool pressed, uint32_t now_ms)
{
    uint32_t hold = 0;
    if (pressed) g_key_down_ms[btn] = now_ms;
    else if (g_key_down_ms[btn]) { hold = now_ms - g_key_down_ms[btn]; g_key_down_ms[btn] = 0; }
    uint32_t head = g_key_log_head;
    if (head - g_key_log_tail >= KEY_LOG_CAP) { g_key_log_dropped++; return; }
    key_log_rec_t *r = &g_key_log[head & (KEY_LOG_CAP - 1U)];
    r->btn = (uint8_t)btn; r->pressed = pressed ? 1U : 0U;
    r->hold_ms = hold > 0xFFFFU ? 0xFFFFU : (uint16_t)hold;
    r->time_ms = now_ms;
    __atomic_store_n(&g_key_log_head, head + 1U, __ATOMIC_RELEASE);
}

static const char *key_name(uint8_t btn)
{
    static const char *const names[LBTN_COUNT] = {
        "NONE", "LEFT", "RIGHT", "UP", "DOWN", "SET", "PLAY", "DISP",
        "Q", "REC", "SHUTTER", "AFON", "JOY", "HOME_CHORD", "TOGGLE_OS",
    };
    return btn < LBTN_COUNT ? names[btn] : "?";
}

/* 触屏/EV键影子日志 (默认关, BULBCFG input_shadow=1 短测开):
 * 未映射bank位变化 + 非k19消息只记录不消费/不拦截, 回传判读定位。
 * 钩子内只入环, 主循环落日志。过滤: (src,event,param)三元组
 * 每键前3条全记后心跳聚合5秒汇总; param变化/新src/event永不
 * 合并; RAWKEY bits变化全记、同bits 100ms聚合; param落已知
 * RAM区间时采样前32字节。单次全记上限2000条。 */
static volatile uint32_t g_shadow_on = 0U;
/* 临时触摸反馈脉冲（影子门控，触摸通道定位后移除）：影子日志真正
 * 记录一条非按键（非 k19）事件时亮约 400 ms，HUD 画边框/圆点，
 * 只证明有事件到达，不证明那就是触摸。合并/截断的事件不亮。 */
#define SHADOW_PULSE_MS 400U
static volatile uint32_t g_shadow_pulse_until_ms = 0U;
bool kern_input_shadow_pulse_active(void)
{
    uint32_t until = __atomic_load_n(&g_shadow_pulse_until_ms, __ATOMIC_ACQUIRE);
    return g_shadow_on != 0U && until != 0U &&
           (int32_t)(kern_time_ms() - until) < 0;
}
typedef struct {
    uint8_t bank, kind, capped;
    uint32_t bits, time_ms, count, first_ms;
} raw_log_rec_t;
static raw_log_rec_t g_raw_log[64];
static volatile uint32_t g_raw_log_head = 0;
static uint32_t g_raw_log_tail = 0;
static volatile uint32_t g_raw_dropped = 0U;
static volatile uint32_t g_raw_merged = 0U;
static struct {
    bool used;
    uint32_t bits, seg_count, seg_first_ms, seg_last_ms, suppressed;
} g_raw_rate[3];

static void raw_log_push(uint8_t bank, uint8_t kind, uint32_t bits,
                         uint32_t time_ms, uint32_t count, uint32_t first_ms,
                         bool capped)
{
    uint32_t head = g_raw_log_head;
    if (head - g_raw_log_tail >= 64U) { g_raw_dropped++; return; }
    raw_log_rec_t *r = &g_raw_log[head & 63U];
    r->bank = bank; r->kind = kind; r->capped = capped ? 1U : 0U;
    r->bits = bits; r->time_ms = time_ms; r->count = count;
    r->first_ms = first_ms;
    __atomic_store_n(&g_raw_log_head, head + 1U, __ATOMIC_RELEASE);
}

static void raw_flush_bank(uint32_t bank)
{
    if (bank > 2U || !g_raw_rate[bank].used ||
        g_raw_rate[bank].suppressed == 0U) return;
    raw_log_push((uint8_t)bank, 1U, g_raw_rate[bank].bits,
                 g_raw_rate[bank].seg_last_ms, g_raw_rate[bank].seg_count,
                 g_raw_rate[bank].seg_first_ms, true);
    g_raw_rate[bank].suppressed = 0U;
    g_raw_rate[bank].seg_count = 1U;
    g_raw_rate[bank].seg_first_ms = g_raw_rate[bank].seg_last_ms;
}

static void raw_log_note(uint8_t bank, uint32_t bits, uint32_t now_ms)
{
    if (!bits || !g_shadow_on || bank > 2U) return;
    /* bits 变化永不合并；同 bank 同 bits 100ms 内只计数聚合。 */
    if (g_raw_rate[bank].used && g_raw_rate[bank].bits == bits &&
        now_ms - g_raw_rate[bank].seg_last_ms < 100U) {
        g_raw_rate[bank].seg_count++;
        g_raw_rate[bank].seg_last_ms = now_ms;
        g_raw_rate[bank].suppressed++;
        g_raw_merged++;
        return;
    }
    raw_flush_bank(bank);
    g_raw_rate[bank].used = true;
    g_raw_rate[bank].bits = bits;
    g_raw_rate[bank].seg_count = 1U;
    g_raw_rate[bank].seg_first_ms = now_ms;
    g_raw_rate[bank].seg_last_ms = now_ms;
    g_raw_rate[bank].suppressed = 0U;
    raw_log_push(bank, 0U, bits, now_ms, 1U, now_ms, false);
}

#define SHADOW_CAP 128U
#define SHADOW_TOTAL_MAX 2000U
#define SHADOW_SLOTS 32U
#define SHADOW_FULL_PER_SEG 3U
typedef struct {
    uint8_t kind, is_new, capped, ptr_valid;
    uint32_t src, event_id, param_lo, param_hi, time_ms;
    uint32_t count, first_ms;
    uint8_t ptr_bytes[32];
} shadow_rec_t;
static shadow_rec_t g_shadow_log[SHADOW_CAP];
static volatile uint32_t g_shadow_head = 0;
static uint32_t g_shadow_tail = 0;
static volatile uint32_t g_shadow_total = 0U;
static volatile uint32_t g_shadow_dropped = 0U;
static volatile uint32_t g_shadow_merged = 0U;
static volatile uint32_t g_shadow_capped = 0U;
static volatile uint32_t g_shadow_summary_force = 0U;
static struct {
    bool used;
    uint32_t src, event_id;
    uint64_t param;
    uint32_t seg_count, seg_first_ms, seg_last_ms;
    uint32_t full_count, suppressed;
    bool capped;
} g_shadow_rate[SHADOW_SLOTS];

static bool shadow_ptr_sample(uint64_t param, uint8_t out[32])
{
    /* 已知 RTOS RAM 区间（同 kern_instruments 内存图）；区间外绝不读。 */
    static const struct { uint64_t va; uint32_t len; } ranges[] = {
        { 0x10F810000ULL, 0x00080000U },
        { 0x10F926000ULL, 0x04D28280U },
        { 0x11464E280ULL, 0x036E6570U },
        { 0x117D34800ULL, 0x0425BD00U },
        { 0x11CA39000ULL, 0x03297000U },
    };
    bool inside = false;
    for (size_t i = 0; i < sizeof(ranges) / sizeof(ranges[0]); i++) {
        if (param >= ranges[i].va &&
            param - ranges[i].va + 32U <= ranges[i].len) {
            inside = true;
            break;
        }
    }
    if (!inside) return false;
    uint64_t va = param;
    uint32_t done = 0;
    while (done < 32U) {
        uint32_t off = (uint32_t)(va & 0xFFFULL);
        const volatile uint8_t *page = msnap_page(va - off);
        if (!page) return false;
        uint32_t n = 4096U - off;
        if (n > 32U - done) n = 32U - done;
        for (uint32_t j = 0; j < n; j++) out[done + j] = page[off + j];
        done += n;
        va += n;
    }
    return true;
}

static void shadow_push(uint8_t kind, uint32_t src, uint32_t event_id,
                        uint64_t param, uint32_t time_ms, uint32_t count,
                        uint32_t first_ms, bool is_new, bool capped,
                        bool sample_ptr)
{
    uint32_t head = g_shadow_head;
    if (head - g_shadow_tail >= SHADOW_CAP) { g_shadow_dropped++; return; }
    shadow_rec_t *r = &g_shadow_log[head & (SHADOW_CAP - 1U)];
    memset(r, 0, sizeof(*r));
    r->kind = kind; r->is_new = is_new ? 1U : 0U;
    r->capped = capped ? 1U : 0U;
    r->src = src; r->event_id = event_id;
    r->param_lo = (uint32_t)param; r->param_hi = (uint32_t)(param >> 32);
    r->time_ms = time_ms; r->count = count; r->first_ms = first_ms;
    if (sample_ptr)
        r->ptr_valid = shadow_ptr_sample(param, r->ptr_bytes) ? 1U : 0U;
    __atomic_store_n(&g_shadow_head, head + 1U, __ATOMIC_RELEASE);
}

static void shadow_flush_slot(uint32_t i)
{
    if (!g_shadow_rate[i].used || g_shadow_rate[i].suppressed == 0U) return;
    shadow_push(1U, g_shadow_rate[i].src, g_shadow_rate[i].event_id,
                g_shadow_rate[i].param, g_shadow_rate[i].seg_last_ms,
                g_shadow_rate[i].seg_count, g_shadow_rate[i].seg_first_ms,
                false, g_shadow_rate[i].capped, false);
    g_shadow_rate[i].suppressed = 0U;
    g_shadow_rate[i].capped = false;
    g_shadow_rate[i].seg_count = 0U;
    g_shadow_rate[i].full_count = 0U;
    g_shadow_rate[i].seg_first_ms = 0U;
}

static void shadow_note(uint32_t src, uint32_t event_id, uint64_t param, uint32_t now_ms)
{
    if (!g_shadow_on) return;
    int slot = -1;
    bool combo_seen = false;
    for (uint32_t i = 0; i < SHADOW_SLOTS; i++) {
        if (!g_shadow_rate[i].used) continue;
        if (g_shadow_rate[i].src == src &&
            g_shadow_rate[i].event_id == event_id) {
            combo_seen = true;
            if (g_shadow_rate[i].param == param) slot = (int)i;
        }
    }
    bool is_new = !combo_seen;
    bool slot_created = slot < 0;
    if (slot < 0) {
        for (uint32_t i = 0; i < SHADOW_SLOTS; i++) {
            if (!g_shadow_rate[i].used) { slot = (int)i; break; }
        }
        if (slot < 0) {
            /* param 变化产生新键，表满时淘汰最旧键并先落其汇总，
             * 新键本身永不因表满被合并吞掉。 */
            slot = 0;
            for (uint32_t i = 1; i < SHADOW_SLOTS; i++) {
                if ((int32_t)(g_shadow_rate[i].seg_last_ms -
                              g_shadow_rate[slot].seg_last_ms) < 0)
                    slot = (int)i;
            }
            shadow_flush_slot((uint32_t)slot);
        }
        memset(&g_shadow_rate[slot], 0, sizeof(g_shadow_rate[slot]));
        g_shadow_rate[slot].used = true;
        g_shadow_rate[slot].src = src;
        g_shadow_rate[slot].event_id = event_id;
        g_shadow_rate[slot].param = param;
        g_shadow_rate[slot].seg_first_ms = now_ms;
    }
    if (g_shadow_rate[slot].seg_count == 0U)
        g_shadow_rate[slot].seg_first_ms = now_ms;
    g_shadow_rate[slot].seg_count++;
    g_shadow_rate[slot].seg_last_ms = now_ms;
    if (g_shadow_rate[slot].full_count >= SHADOW_FULL_PER_SEG) {
        g_shadow_rate[slot].suppressed++;
        g_shadow_rate[slot].capped = true;
        g_shadow_merged++;
        g_shadow_capped++;
        return;
    }
    if (g_shadow_total >= SHADOW_TOTAL_MAX) { g_shadow_dropped++; return; }
    g_shadow_rate[slot].full_count++;
    g_shadow_total++;
    /* 临时脉冲：仅新组合或 param 变化（新键）亮；同三元组心跳
     * 重复及已知心跳 src=0x29/0 不亮，修空闲黄框闪烁。 */
    if (slot_created && src != 0x29U && src != 0U) {
        uint32_t until = now_ms + SHADOW_PULSE_MS;
        __atomic_store_n(&g_shadow_pulse_until_ms, until ? until : 1U,
                         __ATOMIC_RELEASE);
    }
    /* 每键前 3 条全记；param 若像 RAM 指针同步采样前 32 字节。 */
    shadow_push(0U, src, event_id, param, now_ms, 1U, now_ms,
                is_new && g_shadow_rate[slot].full_count == 1U,
                false, true);
}

void kern_input_set_shadow(bool on)
{
    if (!on && g_shadow_on) {
        g_shadow_on = 0U;
        g_shadow_summary_force = 1U;
        for (uint32_t i = 0; i < SHADOW_SLOTS; i++) shadow_flush_slot(i);
        for (uint32_t i = 0; i < 3U; i++) raw_flush_bank(i);
        return;
    }
    if (on && !g_shadow_on) {
        g_shadow_total = 0U; g_shadow_dropped = 0U; g_shadow_merged = 0U;
        g_shadow_capped = 0U; g_raw_dropped = 0U; g_raw_merged = 0U;
        memset(g_shadow_rate, 0, sizeof(g_shadow_rate));
        memset(g_raw_rate, 0, sizeof(g_raw_rate));
        g_shadow_pulse_until_ms = 0U;
    }
    g_shadow_on = on ? 1U : 0U;
}

/* Main-loop only. Bounded to 32 lines per call so a burst cannot stretch
 * one step; the rest drains next step. */
void kern_input_log_drain(void)
{
    for (int i = 0; i < 32; i++) {
        uint32_t head = __atomic_load_n(&g_key_log_head, __ATOMIC_ACQUIRE);
        if (g_key_log_tail == head) break;
        key_log_rec_t r = g_key_log[g_key_log_tail & (KEY_LOG_CAP - 1U)];
        g_key_log_tail++;
        if (r.pressed)
            lantern_log_printf("KEY %s down t=%ums\n", key_name(r.btn), (unsigned)r.time_ms);
        else
            lantern_log_printf("KEY %s up t=%ums hold=%ums long=%u\n", key_name(r.btn),
                               (unsigned)r.time_ms, (unsigned)r.hold_ms,
                               r.hold_ms >= KEY_LONG_MS ? 1U : 0U);
    }
    uint32_t dropped = __atomic_exchange_n(&g_key_log_dropped, 0U, __ATOMIC_ACQ_REL);
    if (dropped) lantern_log_printf("KEY dropped=%u (log ring full)\n", (unsigned)dropped);
    uint32_t bank_dropped = __atomic_exchange_n(&g_bank_ring_dropped, 0U,
                                                __ATOMIC_ACQ_REL);
    if (bank_dropped)
        lantern_log_printf("KEY bank_ring dropped=%u (hook ring full)\n",
                           (unsigned)bank_dropped);
    for (int i = 0; i < 32; i++) {
        uint32_t head = __atomic_load_n(&g_raw_log_head, __ATOMIC_ACQUIRE);
        if (g_raw_log_tail == head) break;
        raw_log_rec_t r = g_raw_log[g_raw_log_tail & 63U];
        g_raw_log_tail++;
        if (r.kind == 1U)
            lantern_log_printf("RAWKEY_SUM bank=%u bits=%08x count=%u first_ms=%u last_ms=%u capped=%u\n",
                               (unsigned)r.bank, (unsigned)r.bits,
                               (unsigned)r.count, (unsigned)r.first_ms,
                               (unsigned)r.time_ms, (unsigned)r.capped);
        else
            lantern_log_printf("RAWKEY bank=%u bits=%08x t=%ums\n",
                               (unsigned)r.bank, (unsigned)r.bits,
                               (unsigned)r.time_ms);
    }
    uint32_t raw_dropped = __atomic_exchange_n(&g_raw_dropped, 0U, __ATOMIC_ACQ_REL);
    uint32_t raw_merged = __atomic_exchange_n(&g_raw_merged, 0U, __ATOMIC_ACQ_REL);
    if (raw_dropped)
        lantern_log_printf("RAWKEY dropped=%u merged=%u\n",
                           (unsigned)raw_dropped, (unsigned)raw_merged);
    for (int i = 0; i < 32; i++) {
        uint32_t head = __atomic_load_n(&g_shadow_head, __ATOMIC_ACQUIRE);
        if (g_shadow_tail == head) break;
        shadow_rec_t r = g_shadow_log[g_shadow_tail & (SHADOW_CAP - 1U)];
        g_shadow_tail++;
        if (r.kind == 1U) {
            lantern_log_printf("SHADOW_SUM src=%08x event=%08x param=%08x%08x count=%u first_ms=%u last_ms=%u capped=%u\n",
                               (unsigned)r.src, (unsigned)r.event_id,
                               (unsigned)r.param_hi, (unsigned)r.param_lo,
                               (unsigned)r.count, (unsigned)r.first_ms,
                               (unsigned)r.time_ms, (unsigned)r.capped);
        } else {
            lantern_log_printf("%s src=%08x event=%08x param=%08x%08x t=%ums\n",
                               r.is_new ? "SHADOW_NEW" : "SHADOW",
                               (unsigned)r.src, (unsigned)r.event_id,
                               (unsigned)r.param_hi, (unsigned)r.param_lo,
                               (unsigned)r.time_ms);
            if (r.ptr_valid) {
                char hex[65];
                static const char dig[] = "0123456789abcdef";
                for (uint32_t j = 0; j < 32U; j++) {
                    hex[j * 2U] = dig[r.ptr_bytes[j] >> 4];
                    hex[j * 2U + 1U] = dig[r.ptr_bytes[j] & 15U];
                }
                hex[64] = '\0';
                lantern_log_printf("SHADOW_PTR src=%08x event=%08x at=%08x%08x bytes=%s\n",
                                   (unsigned)r.src, (unsigned)r.event_id,
                                   (unsigned)r.param_hi, (unsigned)r.param_lo, hex);
            }
        }
    }
    /* 周期汇总已删：SHADOW_SUM/RAWKEY_SUM 只在影子关闭或槽位
     * 淘汰时落一行；dropped/merged 计数 60 秒才汇总一次（关闭
     * 时强制），不再每轮 drain 刷屏挤出环形缓冲。 */
    {
        static uint32_t last_summary_ms;
        static bool summary_started;
        uint32_t now = kern_time_ms();
        bool force = __atomic_exchange_n(&g_shadow_summary_force, 0U,
                                         __ATOMIC_ACQ_REL) != 0U;
        if (force || !summary_started ||
            (int32_t)(now - last_summary_ms) >= 60000) {
            summary_started = true;
            last_summary_ms = now;
            uint32_t sh_dropped = __atomic_exchange_n(&g_shadow_dropped, 0U, __ATOMIC_ACQ_REL);
            uint32_t sh_merged = __atomic_exchange_n(&g_shadow_merged, 0U, __ATOMIC_ACQ_REL);
            uint32_t sh_capped = __atomic_exchange_n(&g_shadow_capped, 0U, __ATOMIC_ACQ_REL);
            if (sh_dropped || sh_merged || sh_capped)
                lantern_log_printf("SHADOW dropped=%u merged=%u capped=%u total=%u%s\n",
                                   (unsigned)sh_dropped, (unsigned)sh_merged,
                                   (unsigned)sh_capped, (unsigned)g_shadow_total,
                                   g_shadow_total >= SHADOW_TOTAL_MAX ? " truncated" : "");
        }
    }
}
/* k19 bits masked out of the camera packet while still queued for Lightbulb (Live HUD). */
static volatile uint32_t g_consume_bank[3];

/* The REC button: a bit in one of the three k19 button banks. Bank 0 bit 0x800 is the old guess;
 * Settings > REC Button learns the real one (kern_input_learn_rec_*), kept in BULBCFG.TXT. */
static volatile uint8_t  g_rec_bank = 0U;
static volatile uint32_t g_rec_mask = 0x00000800U;
static bool              g_rec_prev = false;

/* REC learning: the first bit that turns on in any bank (compared with the banks at start). */
static volatile uint8_t  g_learn_state = 0U;   /* 0 off, 1 waiting, 2 found */
static uint32_t          g_learn_base[3];
static uint8_t           g_learn_bank  = 0U;
static uint32_t          g_learn_mask  = 0U;

/* Other TSK4302 messages counted while learning, in case REC is not a k19 bank bit. */
#define CENSUS_CAP 16U
static volatile uint32_t g_census_on = 0U;
static lantern_input_census_t g_census[CENSUS_CAP];
static volatile uint32_t g_census_n = 0U;
static uint32_t g_q_press_start_ms = 0;
static bool     g_q_held           = false;
static bool     g_chord_latched    = false;
static volatile bool g_home_chord  = false;
static uint8_t  g_chord_mode       = LCHORD_BOTH;

/* One atomic snapshot across TSK4302 and the shell. High word = press time in ms.
 * Only packets change DOWN. Polls can expire a hold, never synthesize an edge. */
#define TOG_MODE    0xffULL
#define TOG_DOWN    (1ULL << 8)
#define TOG_FIRED   (1ULL << 9)
#define TOG_PENDING (1ULL << 10)
#define AFON_BIT    0x00400000U
static uint64_t g_toggle = LTOGGLE_AFON_HOLD;

void kern_input_set_chord_mode(uint8_t mode)
{
    if (mode < LCHORD_COUNT)
        g_chord_mode = mode;
}

void kern_input_set_toggle_mode(uint8_t mode)
{
    if (mode >= LTOGGLE_COUNT) return;
    /* Applying unrelated settings during a hold must not rearm the same press. */
    if ((__atomic_load_n(&g_toggle, __ATOMIC_ACQUIRE) & TOG_MODE) != mode)
        __atomic_store_n(&g_toggle, mode, __ATOMIC_RELEASE);
}

static void push_ev(lantern_btn_t btn, bool pressed, uint32_t now_ms)
{
    if (btn == LBTN_NONE || btn >= LBTN_COUNT)
        return;
    if (pressed)
        g_held_mask |= (1U << btn);
    else
        g_held_mask &= ~(1U << btn);
    key_log_note(btn, pressed, now_ms);

    if (btn == LBTN_HOME_CHORD && pressed) {
        g_home_chord = true;
        return;
    }
    if (btn == LBTN_TOGGLE_OS && pressed) {
        __atomic_fetch_or(&g_toggle, TOG_PENDING, __ATOMIC_RELEASE);
        return;
    }

    if ((g_ev_head - g_ev_tail) >= INPUT_Q_CAP)
        return;
    lantern_input_ev_t *e = &g_ev_q[g_ev_head & (INPUT_Q_CAP - 1U)];
    e->btn     = (uint8_t)btn;
    e->pressed = pressed ? 1U : 0U;
    e->_pad    = 0;
    e->time_ms = now_ms;
    g_ev_head++;
}

/* ---------- Bank processing shared by the camera hook and the host tests ---------- */

/* Bits that already have a job, never learned as REC. */
#define KNOWN_B0 0x0000237FU  /* arrows, SET, PLAY, DISP, shutter half/full, Q */
#define KNOWN_B2 0x0040001FU  /* joystick, AF-ON */

static volatile uint32_t g_bank_now[3];   /* latest k19 banks, written per packet */
static uint32_t          g_prev_banks[3];
/* 键位快照环声明见文件头（降耗第二步钩子入环）。 */
/* Per-bit routing latch (packet producer only): a bit keeps the owner it had
 * at its press edge until its release packet has gone by. Without this, a
 * consume-mask change mid-hold (control centre opens/closes, OS shows/hides)
 * either swallows the release of a key the stock side saw pressed (stuck
 * held/repeat on the stock side) or leaks the held tail of a key only
 * Lightbulb saw (phantom stock action, e.g. Q held a beat after closing the
 * control centre popping the stock Q menu). AF-ON had this latch alone
 * before; it now covers every bank bit. */
static uint32_t g_route_latched[3];  /* bits with a routing decision in force */
static uint32_t g_route_consume[3];  /* latched bits routed to Lightbulb */

static bool toggle_active(uint8_t mode, uint32_t b0, uint32_t b2, uint32_t *hold_ms)
{
    switch (mode) {
        case LTOGGLE_AFON_HOLD: *hold_ms = 500U; return (b2 & AFON_BIT) != 0U;
        case LTOGGLE_DISP_Q:    *hold_ms = 0U;   return (b0 & 0x00002040U) == 0x00002040U;
        case LTOGGLE_Q_HOLD:    *hold_ms = 600U; return (b0 & 0x00002000U) != 0U;
        case LTOGGLE_DISP_HOLD: *hold_ms = 600U; return (b0 & 0x00000040U) != 0U;
        case LTOGGLE_AFON_DISP: *hold_ms = 0U;
            return ((b0 & 0x00000040U) != 0U) && ((b2 & AFON_BIT) != 0U);
        case LTOGGLE_PLAY_HOLD: *hold_ms = 600U; return (b0 & 0x00000020U) != 0U;
        case LTOGGLE_SET_HOLD:  *hold_ms = 600U; return (b0 & 0x00000010U) != 0U;
        default:                *hold_ms = 0U;   return false;
    }
}

/* A release packet can complete a hold even if the shell was busy for its
 * entire duration. A timer racing that release can only win once. */
static void update_toggle(bool packet, uint32_t b0, uint32_t b2, uint32_t packet_ms)
{
    uint64_t old = __atomic_load_n(&g_toggle, __ATOMIC_ACQUIRE);
    for (;;) {
        bool down = (old & TOG_DOWN) != 0;
        if (!packet && (!down || (old & TOG_FIRED))) return;
        uint32_t hold_ms;
        bool active = toggle_active((uint8_t)old, b0, b2, &hold_ms);
        if (!packet) active = down;
        uint64_t next = old;
        if (active && !down)
            next = (old & (TOG_MODE | TOG_PENDING)) | TOG_DOWN | ((uint64_t)packet_ms << 32);
        if ((next & TOG_DOWN) && !(next & TOG_FIRED)) {
            /* Take the poll clock after loading the snapshot. Otherwise a newer
             * press could appear almost 2^32 ms old via unsigned subtraction. */
            uint32_t now = packet ? packet_ms : kern_time_ms();
            if (now - (uint32_t)(next >> 32) >= hold_ms)
                next |= TOG_FIRED | TOG_PENDING;
        }
        if (!active) next &= TOG_MODE | TOG_PENDING;
        if (next == old || __atomic_compare_exchange_n(&g_toggle, &old, next, false,
                                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;
    }
}

static void learn_note(const uint32_t cur[3])
{
    if (g_learn_state == 1U) {           /* waiting for a new bit */
        static const uint32_t known[3] = { KNOWN_B0, 0U, KNOWN_B2 };
        for (uint32_t b = 0; b < 3U; b++) {
            uint32_t fresh = cur[b] & ~g_learn_base[b] & ~known[b];
            g_learn_base[b] &= cur[b];   /* a released bit may be learned when pressed again */
            if (fresh && g_learn_state == 1U) {
                g_learn_bank  = (uint8_t)b;
                g_learn_mask  = fresh & (0U - fresh);   /* lowest new bit */
                g_learn_state = 3U;
            }
        }
    } else if (g_learn_state == 3U) {    /* candidate held: a button, not a switch, releases */
        if ((cur[g_learn_bank] & g_learn_mask) == 0U)
            g_learn_state = 2U;
    }
}

static void banks_note(const uint32_t cur[3], uint32_t now_ms)
{
    g_bank_now[0] = cur[0];
    g_bank_now[1] = cur[1];
    g_bank_now[2] = cur[2];
    if (cur[0] != g_bank_ring_last[0] || cur[1] != g_bank_ring_last[1] ||
        cur[2] != g_bank_ring_last[2]) {
        uint32_t head = g_bank_ring_head;
        if (head - g_bank_ring_tail >= BANK_RING_CAP) {
            g_bank_ring_dropped++;
            g_bank_ring_overflow = 1U;
        } else {
            bank_rec_t *r = &g_bank_ring[head & (BANK_RING_CAP - 1U)];
            r->cur[0] = cur[0]; r->cur[1] = cur[1]; r->cur[2] = cur[2];
            r->time_ms = now_ms;
            __atomic_store_n(&g_bank_ring_head, head + 1U, __ATOMIC_RELEASE);
        }
        g_bank_ring_last[0] = cur[0];
        g_bank_ring_last[1] = cur[1];
        g_bank_ring_last[2] = cur[2];
    }
    update_toggle(true, cur[0], cur[2], now_ms);
    if (g_learn_state != 0U)
        learn_note(cur);
}

/* 单个键位快照的边沿判定（主循环排空钩子环时逐个调用）：
 * 边沿时间戳用包到达时刻 packet_ms，长按到期判定用排空时刻
 * now_ms，两者分开，睡眠拉长不改变 hold 时长口径。 */
static void process_snapshot(const uint32_t cur[3], uint32_t packet_ms,
                             uint32_t now_ms)
{
    uint32_t b0 = cur[0], b1 = cur[1], b2 = cur[2];

    /* Always evaluate the OS toggle (works both VISIBLE and HIDDEN) */
    update_toggle(false, 0, 0, 0);
    uint8_t mode = (uint8_t)__atomic_load_n(&g_toggle, __ATOMIC_ACQUIRE);

    bool rec_now = ((g_rec_bank == 0U ? b0 : g_rec_bank == 1U ? b1 : b2) & g_rec_mask) != 0U;

    /* When OS is hidden (Camera Passthrough Mode), do NOT queue camera presses into
     * Lightbulb OS's UI queue; just keep prev masks synced.  The Live HUD overlay is the
     * exception: it keeps running while hidden and consumes its navigation keys. */
    if (!kern_os_is_visible() && !kern_live_hud_active()) {
        /* Do not carry a pending Q hold or Home chord into the resumed tool. */
        g_q_held = g_chord_latched = g_home_chord = false;
        g_prev_banks[0] = b0; g_prev_banks[1] = b1; g_prev_banks[2] = b2;
        g_rec_prev = rec_now;
        return;
    }

    /* Reserved Home chord #1: simultaneous DISP (0x40) + Q (0x2000) */
    /* While the Live HUD is active Q toggles the control centre and
     * DISP toggles stock/new UI, so the Home chords must not also fire
     * (a latent chord would surface later in a module). The configured
     * OS toggle hotkey is separate and still applies. */
    bool allow_dispq = !kern_live_hud_active() &&
                       (g_chord_mode == LCHORD_BOTH || g_chord_mode == LCHORD_DISPQ_ONLY) &&
                       (mode != LTOGGLE_DISP_Q);
    bool allow_qhold = !kern_live_hud_active() &&
                       (g_chord_mode == LCHORD_BOTH || g_chord_mode == LCHORD_QHOLD_ONLY) &&
                       (mode != LTOGGLE_Q_HOLD);

    bool disp_q = allow_dispq && ((b0 & 0x2040U) == 0x2040U);
    if (disp_q && !g_chord_latched) {
        g_chord_latched = true;
        g_home_chord    = true;
    } else if (!disp_q && !(b0 & 0x2000U)) {
        g_chord_latched = false;
    }

    /* Reserved Home chord #2: Q held continuously >= 1200 ms */
    bool q_now = allow_qhold && ((b0 & 0x2000U) != 0);
    if (q_now && !g_q_held) {
        g_q_held = true;
        g_q_press_start_ms = packet_ms;
    } else if (!q_now) {
        g_q_held = false;
    } else if (g_q_held && !g_chord_latched && (now_ms - g_q_press_start_ms) >= 1200U) {
        g_chord_latched = true;
        g_home_chord    = true;
    }

    /* Directions are one logical button with two physical sources (dpad in
     * bank 0, joystick in bank 2, same bit positions). Emit the OR edge only:
     * pushing both at once is one press, and releasing one while the other
     * stays down is not a release. Per-source edges double-triggered menu
     * navigation and cleared the held mask early. */
    static const struct { uint32_t mask; lantern_btn_t btn; } dir_map[] = {
        { 0x00000001U, LBTN_LEFT  },
        { 0x00000002U, LBTN_RIGHT },
        { 0x00000004U, LBTN_UP    },
        { 0x00000008U, LBTN_DOWN  },
    };
    for (size_t i = 0; i < sizeof(dir_map) / sizeof(dir_map[0]); i++) {
        bool was = ((g_prev_banks[0] | g_prev_banks[2]) & dir_map[i].mask) != 0;
        bool now = ((b0 | b2) & dir_map[i].mask) != 0;
        if (was != now)
            push_ev(dir_map[i].btn, now, packet_ms);
    }

    static const struct { uint32_t mask; lantern_btn_t btn; } b0_map[] = {
        { 0x00000010U, LBTN_SET     },
        { 0x00000020U, LBTN_PLAY    },
        { 0x00000040U, LBTN_DISP    },
        { 0x00002000U, LBTN_Q       },
    };
    uint32_t diff0 = b0 ^ g_prev_banks[0];
    if (diff0) {
        for (size_t i = 0; i < sizeof(b0_map) / sizeof(b0_map[0]); i++) {
            if (diff0 & b0_map[i].mask)
                push_ev(b0_map[i].btn, (b0 & b0_map[i].mask) != 0, packet_ms);
        }
        bool shut_old = (g_prev_banks[0] & 0x00000300U) != 0;
        bool shut_new = (b0 & 0x00000300U) != 0;
        if (shut_old != shut_new)
            push_ev(LBTN_SHUTTER, shut_new, packet_ms);
    }

    static const struct { uint32_t mask; lantern_btn_t btn; } b2_map[] = {
        { 0x00000010U, LBTN_JOY_PRESS },
        { 0x00400000U, LBTN_AFON      },
    };
    uint32_t diff2 = b2 ^ g_prev_banks[2];
    if (diff2) {
        for (size_t i = 0; i < sizeof(b2_map) / sizeof(b2_map[0]); i++) {
            if (diff2 & b2_map[i].mask)
                push_ev(b2_map[i].btn, (b2 & b2_map[i].mask) != 0, packet_ms);
        }
    }

    /* REC: the learned bit (bank 0 bit 0x800 until learned); quiet while learning */
    if (rec_now != g_rec_prev && g_learn_state == 0U)
        push_ev(LBTN_REC, rec_now, packet_ms);
    g_rec_prev = rec_now;

    raw_log_note(0, (b0 ^ g_prev_banks[0]) & ~0x2B7FU, packet_ms);
    raw_log_note(1, b1 ^ g_prev_banks[1], packet_ms);
    raw_log_note(2, (b2 ^ g_prev_banks[2]) & ~0x40001FU, packet_ms);
    g_prev_banks[0] = b0; g_prev_banks[1] = b1; g_prev_banks[2] = b2;
}


/* 主循环每轮调用：排空钩子快照环逐个判边沿；环空时仍跑一次
 * 最新键位（无边沿，只做长按/切换到期判定，与改环前口径一致）。
 * 环溢出后补一次最新键位同步，prev 不停留在旧值。 */
static void process_banks(uint32_t now_ms)
{
    bool any = false;
    for (;;) {
        uint32_t head = __atomic_load_n(&g_bank_ring_head, __ATOMIC_ACQUIRE);
        if (g_bank_ring_tail == head) break;
        bank_rec_t r = g_bank_ring[g_bank_ring_tail & (BANK_RING_CAP - 1U)];
        g_bank_ring_tail++;
        process_snapshot(r.cur, r.time_ms, now_ms);
        any = true;
    }
    if (!any || __atomic_exchange_n(&g_bank_ring_overflow, 0U,
                                    __ATOMIC_ACQ_REL)) {
        uint32_t cur[3] = { g_bank_now[0], g_bank_now[1], g_bank_now[2] };
        process_snapshot(cur, now_ms, now_ms);
    }
}

__attribute__((unused)) static void census_note(uint32_t src, uint32_t event_id)
{
    uint32_t n = g_census_n;
    for (uint32_t i = 0; i < n; i++) {
        if (g_census[i].src == src && g_census[i].event_id == event_id) {
            g_census[i].count++;
            return;
        }
    }
    if (n < CENSUS_CAP) {
        g_census[n].src      = src;
        g_census[n].event_id = event_id;
        g_census[n].count    = 1U;
        __asm__ volatile("" ::: "memory");
        g_census_n = n + 1U;
    }
}

static void input_reset_shared(void)
{
    for (int i = 0; i < 3; i++) {
        g_bank_now[i] = 0; g_prev_banks[i] = 0; g_consume_bank[i] = 0;
        g_route_latched[i] = 0; g_route_consume[i] = 0;
        g_bank_ring_last[i] = 0;
    }
    g_bank_ring_head = 0; g_bank_ring_tail = 0;
    g_bank_ring_dropped = 0; g_bank_ring_overflow = 0;
    g_rec_prev = false;
    g_learn_state = 0U;
    g_census_on = 0U;
}

void kern_input_raw_banks(uint32_t out[3])
{
    if (!out) return;
    out[0] = g_bank_now[0]; out[1] = g_bank_now[1]; out[2] = g_bank_now[2];
}

int kern_input_set_rec_button(uint8_t bank, uint32_t mask)
{
    static const uint32_t known[3] = { KNOWN_B0, 0U, KNOWN_B2 };
    if (bank > 2U || mask == 0U || (mask & (mask - 1U)) != 0U || (mask & known[bank]))
        return -1;
    g_rec_bank = bank;
    g_rec_mask = mask;
    g_rec_prev = false;
    return 0;
}

void kern_input_get_rec_button(uint8_t *bank, uint32_t *mask)
{
    if (bank) *bank = g_rec_bank;
    if (mask) *mask = g_rec_mask;
}

void kern_input_learn_rec_start(void)
{
    g_learn_base[0] = g_bank_now[0];
    g_learn_base[1] = g_bank_now[1];
    g_learn_base[2] = g_bank_now[2];
    g_learn_mask  = 0U;
    g_learn_bank  = 0U;
    g_census_n    = 0U;
    g_census_on   = 1U;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    g_learn_state = 1U;
}

int kern_input_learn_rec_state(uint8_t *bank, uint32_t *mask)
{
    uint8_t st = g_learn_state;
    if (st == 2U) {
        if (bank) *bank = g_learn_bank;
        if (mask) *mask = g_learn_mask;
        return 2;
    }
    return st == 0U ? 0 : 1;
}

void kern_input_learn_rec_stop(void)
{
    g_learn_state = 0U;
    g_census_on   = 0U;
    g_rec_prev    = ((g_rec_bank == 0U ? g_bank_now[0] : g_rec_bank == 1U ? g_bank_now[1]
                                                                          : g_bank_now[2]) & g_rec_mask) != 0U;
}

uint32_t kern_input_census(lantern_input_census_t *out, uint32_t cap)
{
    uint32_t n = g_census_n;
    if (out) {
        for (uint32_t i = 0; i < n && i < cap; i++)
            out[i] = g_census[i];
    }
    return n;
}

/* Decide, per bank bit, what the stock side may see of this packet.
 *
 * Desired routing: while the OS menu is visible (suppress) everything is
 * consumed except bank 1, which carries dial/switch *position* bits and
 * must never be zeroed (the stock side would read a dial leaving its
 * position); only a REC bit learned in bank 1 is consumed there. While keys
 * pass through, g_consume_bank drops the Live HUD's own navigation bits.
 *
 * The routing latch then overrides the desired routing for bits already
 * down: the owner chosen at the press edge keeps the bit through its
 * release packet, whatever the consume mask does in between. */
static void note_keys(const uint32_t cur[3], const uint32_t press[3], const uint32_t rel[3],
                      bool suppress, uint32_t now_ms, uint32_t keep[3])
{
    uint32_t prev[3] = { g_bank_now[0], g_bank_now[1], g_bank_now[2] };

    /* Q opens the Live HUD control centre, but g_open (and with it the open
     * consume mask) only flips on the next shell tick. A navigation key
     * pressed in that window would both leak to the stock side (AF point
     * moves) and queue for the menu: one action, two owners. Pre-arm the
     * open mask here, in the packet path; the tick re-applies the mask from
     * g_open, so a lost Q event self-heals on the next tick. Directions
     * themselves pass through while closed (no UP consume any more). */
    uint32_t q_rise = (press[0] | (cur[0] & ~prev[0])) & 0x00002000U;
    if (!suppress && q_rise != 0U)
        kern_live_hud_prearm_open();

    uint32_t want[3];
    if (suppress) {
        want[0] = 0xffffffffU;
        want[1] = (g_rec_bank == 1U) ? g_rec_mask : 0U;
        want[2] = 0xffffffffU;
    } else {
        want[0] = __atomic_load_n(&g_consume_bank[0], __ATOMIC_ACQUIRE);
        want[1] = __atomic_load_n(&g_consume_bank[1], __ATOMIC_ACQUIRE);
        want[2] = __atomic_load_n(&g_consume_bank[2], __ATOMIC_ACQUIRE);
    }

    for (int i = 0; i < 3; i++) {
        /* A press edge for a bit that was up last packet is a fresh decision,
         * even if the previous release's latch has not been cleared yet. */
        uint32_t fresh = press[i] & ~prev[i];
        g_route_latched[i] &= ~fresh;
        g_route_consume[i] &= ~fresh;
        uint32_t rise = fresh | (cur[i] & ~prev[i]);
        uint32_t decide = rise & ~g_route_latched[i];
        g_route_latched[i] |= decide;
        g_route_consume[i] |= decide & want[i];
        uint32_t eff = (want[i] & ~g_route_latched[i]) | g_route_consume[i];
        keep[i] = ~eff;
        /* The latch outlives the release packet, then clears on the first
         * packet where the bit is neither down, pressing nor releasing. */
        g_route_latched[i] &= cur[i] | press[i] | rel[i];
        g_route_consume[i] &= g_route_latched[i];
    }
    banks_note(cur, now_ms);
}

void kern_input_set_consume(uint32_t bank0_mask, uint32_t bank1_mask, uint32_t bank2_mask)
{
    __atomic_store_n(&g_consume_bank[0], bank0_mask, __ATOMIC_RELEASE);
    __atomic_store_n(&g_consume_bank[1], bank1_mask, __ATOMIC_RELEASE);
    __atomic_store_n(&g_consume_bank[2], bank2_mask & ~AFON_BIT, __ATOMIC_RELEASE);
}

#ifndef LANTERN_HOST_TEST

typedef uint32_t (*tsk4302_prefilter_fn)(const uint32_t *msg);
typedef int32_t  (*tk_slp_tsk_fn)(int32_t tmout);

static volatile uint32_t g_hook_active   = 0;
static volatile uint32_t g_suppress_ui   = 1;
static volatile int32_t  g_in_hook       = 0;
static volatile uint32_t g_cam_b0_held   = 0;
static volatile uint32_t g_cam_b1_held   = 0;
static volatile uint32_t g_cam_b2_held   = 0;
static volatile uint32_t g_k19_hits      = 0;
static volatile uint32_t g_suppressed    = 0;
static bool              g_hooked        = false;
static bool              g_btn_boot_armed = false;

static uint32_t lantern_tsk4302_hook(const uint32_t *msg)
{
    __atomic_fetch_add(&g_in_hook, 1, __ATOMIC_ACQ_REL);
    bool suppress = false;
    bool masked = false;
    bool is_k19 = false;
    volatile uint32_t *p = NULL;
    uint32_t saved[12];
    uint32_t keep[3] = { 0xffffffffU, 0xffffffffU, 0xffffffffU };

    if (g_hook_active && msg) {
        uint32_t src_tsk  = msg[1];
        uint32_t event_id = msg[2];
        uint64_t param    = *(const uint64_t *)(msg + 4);
        if (src_tsk == 0x0013U && event_id == 0x0011F001U &&
            param >= 0x100000000UL && param < 0x1E0000000UL && (param & 3UL) == 0) {
            /* Capture before broker work, which can sleep for an SD write or display switch. */
            is_k19 = true;
            uint32_t packet_ms = kern_time_ms();
            suppress = kern_input_get_suppress();
            p = (volatile uint32_t *)(uintptr_t)param;
            uint32_t b0_held = p[0], b0_press = p[1], b0_rel = p[3];
            uint32_t b1_held = p[4], b1_press = p[5], b1_rel = p[7];
            uint32_t b2_held = p[8], b2_press = p[9], b2_rel = p[11];

            uint32_t cur_b0 = (b0_held | b0_press) & ~b0_rel;
            uint32_t cur_b1 = (b1_held | b1_press) & ~b1_rel;
            uint32_t cur_b2 = (b2_held | b2_press) & ~b2_rel;
            g_cam_b0_held = cur_b0;
            g_cam_b1_held = cur_b1;
            g_cam_b2_held = cur_b2;
            const uint32_t cur[3]   = { cur_b0, cur_b1, cur_b2 };
            const uint32_t press[3] = { b0_press, b1_press, b2_press };
            const uint32_t rel[3]   = { b0_rel, b1_rel, b2_rel };
            note_keys(cur, press, rel, suppress, packet_ms, keep);
            __asm__ volatile("dmb ishst" ::: "memory");
            __atomic_fetch_add(&g_k19_hits, 1, __ATOMIC_RELAXED);
            bool need_mask = (keep[0] != 0xffffffffU) || (keep[1] != 0xffffffffU) ||
                             (keep[2] != 0xffffffffU);
            if (need_mask) {
                for (int i = 0; i < 12; i++) {
                    saved[i] = p[i];
                    uint32_t mask = keep[i >> 2];
                    if (mask != 0xffffffffU) p[i] = saved[i] & mask;
                }
                __asm__ volatile("dmb ishst" ::: "memory");
                masked = true;
            }
        } else {
            if (g_census_on) census_note(src_tsk, event_id);
            shadow_note(src_tsk, event_id, param, kern_time_ms());
            kern_osal_osal_poll_once();
        }
    }

    tsk4302_prefilter_fn orig = (tsk4302_prefilter_fn)S5II_TSK4302_ORIG_IN_VA;
    uint32_t rc = orig(msg);

    if (masked) {
        for (int i = 0; i < 12; i++)
            p[i] = saved[i];
        __asm__ volatile("dmb ishst" ::: "memory");
        __atomic_fetch_add(&g_suppressed, 1, __ATOMIC_RELAXED);
    }
    if (suppress) rc = 1;
    if (g_hook_active) {
        if (is_k19) kern_osal_osal_poll_once();
        kern_osal_osal_enforce_gr1_fast();
    }

    __atomic_fetch_sub(&g_in_hook, 1, __ATOMIC_ACQ_REL);
    return rc;
}

void kern_input_init(uint64_t param0)
{
    g_ev_head          = 0;
    g_ev_tail          = 0;
    g_held_mask        = 0;
    input_reset_shared();
    g_q_press_start_ms = 0;
    g_q_held           = false;
    g_chord_latched    = false;
    g_home_chord       = false;
    __atomic_store_n(&g_toggle, LTOGGLE_AFON_HOLD, __ATOMIC_RELEASE);
    g_hooked           = false;

    if (param0 & LANTERN_PARAM_NO_NATIVE_KEY) {
        lantern_log_printf("INPUT: TSK4302 hook disabled by param0\n");
        return;
    }

    volatile uint32_t *site = (volatile uint32_t *)S5II_TSK4302_IN_VA;
    volatile uint32_t *cave = (volatile uint32_t *)S5II_CAVE_TRAMP_IN_VA;
    if (*site != S5II_TSK4302_IN_STOCK) {
        lantern_log_printf("INPUT: TSK4302 skipped (site=0x%08x != stock)\n", (unsigned)*site);
        return;
    }
    for (int i = 0; i < 4; i++) {
        if (cave[i] != 0) {
            lantern_log_printf("INPUT: TSK4302 skipped (cave+%d=0x%08x busy)\n", i * 4, (unsigned)cave[i]);
            return;
        }
    }

    g_cam_b0_held = 0;
    g_cam_b1_held = 0;
    g_cam_b2_held = 0;
    g_k19_hits    = 0;
    g_suppressed  = 0;
    g_in_hook     = 0;
    g_suppress_ui = (param0 & LANTERN_PARAM_NO_SUPPRESS) ? 0U : 1U;

    volatile uint64_t *cave64 = (volatile uint64_t *)(S5II_CAVE_TRAMP_IN_VA + 8);
    cave[0]   = 0x58000050U;
    cave[1]   = 0xD61F0200U;
    cave64[0] = (uint64_t)(uintptr_t)&lantern_tsk4302_hook;
    lantern_flush_code_smp(S5II_CAVE_TRAMP_IN_VA, 16);

    g_hook_active = 1;
    __asm__ volatile("dmb ish" ::: "memory");

    int64_t delta = (int64_t)S5II_CAVE_TRAMP_IN_VA - (int64_t)S5II_TSK4302_IN_VA;
    uint32_t bl_insn = 0x94000000U | (((uint32_t)(delta >> 2)) & 0x03FFFFFFU);
    *site = bl_insn;
    lantern_flush_code_smp(S5II_TSK4302_IN_VA, 4);

    g_hooked = true;
    lantern_log_printf("INPUT: TSK4302 hooked (suppress=%u)\n", (unsigned)g_suppress_ui);
}

void kern_input_shutdown(bool is_bg_task)
{
    if (!g_hooked)
        return;

    g_hook_active = 0;
    __asm__ volatile("dmb ish" ::: "memory");

    volatile uint32_t *site = (volatile uint32_t *)S5II_TSK4302_IN_VA;
    *site = S5II_TSK4302_IN_STOCK;
    lantern_flush_code_smp(S5II_TSK4302_IN_VA, 4);

    uint64_t deadline = lantern_cntvct() + 2000UL * S5II_TICKS_PER_MS;
    while (g_in_hook > 0 && lantern_cntvct() < deadline) {}
    if (is_bg_task) {
        tk_slp_tsk_fn slp = (tk_slp_tsk_fn)S5II_TK_SLP_TSK_VA;
        (void)slp(150);
    } else {
        uint64_t end = lantern_cntvct() + 150UL * S5II_TICKS_PER_MS;
        while (lantern_cntvct() < end) {}
    }

    volatile uint32_t *cave = (volatile uint32_t *)S5II_CAVE_TRAMP_IN_VA;
    for (int i = 0; i < 4; i++)
        cave[i] = 0;
    lantern_flush_code_smp(S5II_CAVE_TRAMP_IN_VA, 16);

    /* Ensure Site B and op 0x66 are also stock and scrub any stale boot-hook magic */
    volatile uint32_t *site_b = (volatile uint32_t *)S5II_TSK4302_SITE_B_VA;
    if (*site_b != S5II_TSK4302_SITE_B_STOCK) {
        *site_b = S5II_TSK4302_SITE_B_STOCK;
        lantern_flush_code_smp(S5II_TSK4302_SITE_B_VA, 4);
    }
    volatile uint32_t *op66 = (volatile uint32_t *)S5II_OP66_HANDLER_VA;
    if (*op66 != S5II_OP66_HANDLER_STOCK) {
        *op66 = S5II_OP66_HANDLER_STOCK;
        lantern_flush_code_smp(S5II_OP66_HANDLER_VA, 4);
    }
    *(volatile uint32_t *)S5II_CAVE_BTN_BUSY_VA  = 0U;
    *(volatile uint32_t *)S5II_CAVE_BTN_MAGIC_VA = 0U;
    lantern_dc_cvac_range(S5II_CAVE_BTN_BUSY_VA, 32U);

    g_hooked = false;
    g_btn_boot_armed = false;
    lantern_log_printf("INPUT: TSK4302 cleanly unhooked & stock anchors verified (k19=%u suppressed=%u)\n",
                       (unsigned)g_k19_hits, (unsigned)g_suppressed);
}

void kern_input_install_btn_boot_hook(void)
{
    /* Disabled for safety: Lightbulb OS always cleanly unhooks TSK4302 on exit
     * and never leaves a persistent/boot hook armed in code cave or TSK4302. */
    g_btn_boot_armed = false;
    lantern_log_printf("INPUT: boot hook disabled (safe clean-unload mode)\n");
}

bool kern_input_btn_boot_hook_armed(void) { return g_btn_boot_armed; }

void kern_input_set_suppress(bool suppress)
{
    __atomic_store_n(&g_suppress_ui, suppress ? 1U : 0U, __ATOMIC_RELEASE);
}

bool kern_input_get_suppress(void)
{
    return __atomic_load_n(&g_suppress_ui, __ATOMIC_ACQUIRE) != 0U;
}

void kern_input_poll_hw(void)
{
    if (!g_hooked)
        return;
    __asm__ volatile("dmb ishld" ::: "memory");
    process_banks(kern_time_ms());
}

bool kern_input_is_hooked(void) { return g_hooked; }

#else /* LANTERN_HOST_TEST */

static bool g_host_hooked   = false;
static bool g_host_suppress = true;
static bool g_host_btn_boot = false;

void kern_input_init(uint64_t param0)
{
    g_ev_head       = 0;
    g_ev_tail       = 0;
    g_held_mask     = 0;
    g_home_chord    = false;
    g_chord_latched = false;
    __atomic_store_n(&g_toggle, LTOGGLE_AFON_HOLD, __ATOMIC_RELEASE);
    g_host_hooked   = (param0 & LANTERN_PARAM_NO_NATIVE_KEY) == 0;
    g_host_btn_boot = false;
    input_reset_shared();
    g_host_suppress = (param0 & LANTERN_PARAM_NO_SUPPRESS) ? false : true;
}

void kern_input_shutdown(bool is_bg_task) { (void)is_bg_task; g_host_hooked = false; g_host_btn_boot = false; }
void kern_input_install_btn_boot_hook(void) { g_host_btn_boot = false; }
bool kern_input_btn_boot_hook_armed(void) { return g_host_btn_boot; }
void kern_input_poll_hw(void) { if (g_host_hooked) process_banks(kern_time_ms()); }

/* Host tests: what the TSK4302 hook would see in one k19 packet. The host
 * API passes held banks only, so press/release words are synthesized from
 * the previous packet. */
static void host_note(uint32_t b0, uint32_t b1, uint32_t b2, uint32_t keep[3])
{
    const uint32_t cur[3] = { b0, b1, b2 };
    uint32_t press[3], rel[3];
    for (int i = 0; i < 3; i++) {
        press[i] = cur[i] & ~g_bank_now[i];
        rel[i]   = g_bank_now[i] & ~cur[i];
    }
    note_keys(cur, press, rel, g_host_suppress, kern_time_ms(), keep);
}
uint32_t kern_input_host_banks(uint32_t b0, uint32_t b1, uint32_t b2)
{
    uint32_t keep[3] = { 0xffffffffU, 0xffffffffU, 0xffffffffU };
    if (!g_host_hooked) return 0xffffffffU;
    host_note(b0, b1, b2, keep);
    return keep[2];
}
uint32_t kern_input_host_keep_bank(uint32_t bank, uint32_t b0, uint32_t b1, uint32_t b2)
{
    uint32_t keep[3] = { 0xffffffffU, 0xffffffffU, 0xffffffffU };
    if (bank > 2U || !g_host_hooked) return 0xffffffffU;
    host_note(b0, b1, b2, keep);
    return keep[bank];
}
void kern_input_host_shadow_msg(uint32_t src, uint32_t event_id, uint64_t param)
{
    shadow_note(src, event_id, param, kern_time_ms());
}
bool kern_input_is_hooked(void) { return g_host_hooked; }
void kern_input_set_suppress(bool suppress) { g_host_suppress = suppress; }
bool kern_input_get_suppress(void) { return g_host_suppress; }

#endif

void kern_input_inject(lantern_btn_t btn, bool pressed)
{
    push_ev(btn, pressed, kern_time_ms());
}

int kern_input_pop(lantern_input_ev_t *ev_out)
{
    if (g_ev_tail == g_ev_head)
        return 0;
    lantern_input_ev_t ev = g_ev_q[g_ev_tail & (INPUT_Q_CAP - 1U)];
    g_ev_tail++;
    if (ev_out)
        *ev_out = ev;
    return 1;
}

uint32_t kern_input_held_mask(void) { return g_held_mask; }

void kern_input_flush(void)
{
    g_ev_tail   = g_ev_head;
    g_held_mask = 0;
    /* 待排空的键位快照一并忘掉并同步 prev，否则 flush 后旧边沿
     * 会在下一轮重放。 */
    g_bank_ring_tail = __atomic_load_n(&g_bank_ring_head, __ATOMIC_ACQUIRE);
    g_prev_banks[0] = g_bank_now[0];
    g_prev_banks[1] = g_bank_now[1];
    g_prev_banks[2] = g_bank_now[2];
    g_bank_ring_last[0] = g_bank_now[0];
    g_bank_ring_last[1] = g_bank_now[1];
    g_bank_ring_last[2] = g_bank_now[2];
    /* A flush happens with the exiting key still down (Q leaving
     * Settings, SET launching a module): the queue forgets the press,
     * so the hold trackers must forget it too, or the same hold keeps
     * timing in the next screen and fires the toggle / Home chord
     * there. Latch a still-down toggle combination as already-fired
     * until its release packet clears it; a released one just clears. */
    g_q_held        = false;
    g_home_chord    = false;
    if (g_bank_now[0] & 0x00002000U)
        g_chord_latched = true;   /* Q still down: no chord from this hold */
    else
        g_chord_latched = false;
    uint64_t t    = __atomic_load_n(&g_toggle, __ATOMIC_ACQUIRE);
    uint32_t hold = 0;
    bool active   = toggle_active((uint8_t)t, g_bank_now[0], g_bank_now[2], &hold);
    __atomic_store_n(&g_toggle,
                     (t & TOG_MODE) | (active ? (TOG_DOWN | TOG_FIRED) : 0U),
                     __ATOMIC_RELEASE);
}

bool kern_input_home_chord_triggered(void) { return g_home_chord; }
void kern_input_clear_home_chord(void)     { g_home_chord = false; }
bool kern_input_toggle_triggered(void)
{
    return (__atomic_load_n(&g_toggle, __ATOMIC_ACQUIRE) & TOG_PENDING) != 0;
}

bool kern_input_take_toggle(void)
{
    uint64_t t = __atomic_load_n(&g_toggle, __ATOMIC_ACQUIRE);
    if (!(t & TOG_PENDING)) return false;
    /* AF-ON release guard (P0 2026-12-18): never switch modes while the
     * AF-ON hold that fired the toggle is still down. Switching under a
     * held button raced the stock menu/plane votes on the real camera;
     * the pending toggle survives and is taken on the release edge. */
    if ((t & TOG_MODE) == LTOGGLE_AFON_HOLD && (t & TOG_DOWN)) return false;
    return (__atomic_fetch_and(&g_toggle, ~TOG_PENDING, __ATOMIC_ACQ_REL) & TOG_PENDING) != 0;
}
