/*
 * HUD readback provider (kernel/kern_hud_provider.c) -- split out of
 * kern_instruments.c in refactor batch 4 (2026-12-20).  Read-only camera
 * state: exposure trio shadow candidates, WB kelvin, photo style label
 * (single source table below) and shadow-log candidates.  Instruments
 * keeps the research tools (snapshots/probes); page translation stays
 * there as msnap_page().
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"

/* The ISO the camera is set to, from the RTOS exposure state (FW 3.7; found with memory
 * snapshots at ISO 640 / 800 / 1000 / 4000 / 640 on 2026-12-08, tools/memsnap_diff.py):
 * the ISO twice at 0x1_15CA_5EAC / 5EB0, once more at 0x1_15CA_B704, and at 0x1_15CA_5EC0 its
 * 1/6-stop index from ISO 40 (= 2 x the ISO model id). Returns 0 unless all four agree on a
 * 1/3-stop ISO (Auto ISO in between steps, another firmware or a moved structure: not trusted). */
/* 1/3-stop ISO series (was the S5RAW2 codec noise-model table; the HUD
 * readback cross-checks and the snapshot ISO labels still need it). */
const uint32_t kern_iso_steps[KERN_ISO_STEPS] = {
    50U, 64U, 80U, 100U, 125U, 160U, 200U, 250U, 320U, 400U, 500U, 640U, 800U,
    1000U, 1250U, 1600U, 2000U, 2500U, 3200U, 4000U, 5000U, 6400U, 8000U, 10000U,
    12800U, 16000U, 20000U, 25600U, 32000U, 40000U, 51200U, 64000U, 80000U,
    102400U, 128000U, 160000U, 204800U
};

uint8_t kern_iso_model_of(uint32_t iso)
{
    if (iso == 0U) return 0U;
    /* Nearest in stops: below the geometric midpoint of two neighbours means the lower one. */
    for (uint32_t i = 0; i + 1U < KERN_ISO_STEPS; i++) {
        if ((uint64_t)iso * iso < (uint64_t)kern_iso_steps[i] * kern_iso_steps[i + 1U])
            return (uint8_t)(i + 1U);
    }
    return (uint8_t)KERN_ISO_STEPS;
}

uint32_t kern_iso_of_model(uint8_t model)
{
    return (model >= 1U && model <= KERN_ISO_STEPS) ? kern_iso_steps[model - 1U] : 0U;
}

#define CAM_ISO_VA_A   0x115CA5EACULL
#define CAM_ISO_VA_B   0x115CA5EB0ULL
#define CAM_ISO_VA_C   0x115CAB704ULL
#define CAM_ISO_VA_IDX 0x115CA5EC0ULL

static bool cam_read_u32(uint64_t va, uint32_t *out)
{
    const uint8_t *page = msnap_page(va & ~0xFFFULL);
    if (!page) return false;
    const volatile uint32_t *p = (const volatile uint32_t *)(const void *)(page + (va & 0xFFFULL));
    *out = *p;
    return true;
}

uint32_t kern_inst_camera_iso(void)
{
    uint32_t a = 0, b = 0, c = 0, idx = 0;
    if (!cam_read_u32(CAM_ISO_VA_A, &a) || !cam_read_u32(CAM_ISO_VA_B, &b) ||
        !cam_read_u32(CAM_ISO_VA_C, &c) || !cam_read_u32(CAM_ISO_VA_IDX, &idx))
        return 0U;
    if (a != b || a != c) return 0U;
    uint8_t m = kern_iso_model_of(a);
    if (m == 0U || kern_iso_of_model(m) != a || idx != 2U * m) return 0U;
    return a;
}

/* Aperture SHADOW candidate (FW 3.7, clue-level, UNVERIFIED): a single
 * isolated bss word at 0x1_172B_6F94 holding f-number x10 (28/40/56/80 for
 * f/2.8/4.0/5.6/8.0 in snapshot diffs). One candidate, no cross-check, below
 * the adoption threshold: read-only shadow display only, labelled as such,
 * never written, no setter. Returns x10 in 7..640 (f/0.7..f/64), else 0. */
#define CAM_APERTURE_SHADOW_VA 0x1172B6F94ULL
/* 20版日志定性: 半按起高16位置标志(0x001C001C), 低16位仍是
 * 光圈x10真值跟随拨轮; 整字校验误判出界显--。取低16位校验,
 * 高位单独记日志。低位=10 疑似让出后哨兵(误显F1.0)拦截显--,
 * yun镜头最快F2.8不误伤; 换F1.0镜头须复核此拦截。 */
uint32_t kern_inst_aperture_decode(uint32_t raw)
{
    uint32_t v = raw & 0xFFFFU;
    if (v == 10U) return 0U;
    if (v < 7U || v > 640U) return 0U;
    return v;
}
uint32_t kern_inst_camera_aperture_x10_shadow(void)
{
    uint32_t v = 0;
    if (!cam_read_u32(CAM_APERTURE_SHADOW_VA, &v)) return 0U;
    return kern_inst_aperture_decode(v);
}

/* Raw candidate word, unfiltered, for the shadow change log only: on the
 * real camera the value went out of range after switching to A mode and
 * did not recover back in M (2026-12-19), so the next dial test needs the
 * actual word (cleared? sentinel?) rather than the filtered 0. Display
 * still uses the range-checked reader above; this never feeds the HUD. */
uint32_t kern_inst_camera_aperture_x10_shadow_raw(void)
{
    uint32_t v = 0;
    if (!cam_read_u32(CAM_APERTURE_SHADOW_VA, &v)) return 0U;
    return v;
}

/* Shutter SHADOW candidate (FW 3.7, UNVERIFIED): bss word at 0x1_15CA_5D00
 * holding the shutter denominator x10 (600/1250/2500/5000 for 1/60, 1/125,
 * 1/250, 1/500 in snapshot diffs; same struct as the ISO candidate below).
 * Read-only shadow display only, labelled, never written, no setter.
 *
 * 长曝扩展（2026-12-21，yun 反馈 1 秒以上显 --）：按分母x10 延展
 * 名义表，1 秒=10，1.3/1.6/2/2.5/3.2/4/5/6/8/10/13/15/20/25/30/60
 * 秒取分母x10 四舍五入值 8/6/5/4/3/3/2/2/1/1/1/1/1/0/0/0。
 * 编码未经真机验证，明标：raw 3/2/1 各对应多档（3=3.2或4秒、
 * 2=5或6秒、1=8/10/13/15/20秒），整数分母x10 本身分辨不了，
 * 表中取每组第一档作暂定显示，25 秒以上 raw 取整为 0 与未知
 * 同值、保持 --；BULB 无证据保持 --。原始值变化日志保留
 * （kern_live_hud.c 记 raw 不记过滤值），真机逐档对号后以日志
 * 原始值为准修正本表，暂定显示与原厂不一致不作定版依据。
 * 素材字形已核查：快门槽含引号/小数点/数字（lbui_glyphs_shutter
 * 0x22/0x2E），长曝显 1"、2.5" 格式。 */
typedef struct { uint32_t raw_x10; const char *long_label; } shutter_step_t;
static const shutter_step_t k_shutter_steps[] = {
    /* 长曝暂定（raw 升序，碰撞组取第一档，见上） */
    { 1U, "8\"" }, { 2U, "5\"" }, { 3U, "3.2\"" }, { 4U, "2.5\"" },
    { 5U, "2\"" }, { 6U, "1.6\"" }, { 8U, "1.3\"" }, { 10U, "1\"" },
    /* 分数档（分母x10，long_label=NULL 走 1/n 格式）；
     * 13/16 为 1/1.3、1/1.6，补齐 1 秒与 1/2 之间空档。 */
    { 13U, NULL }, { 16U, NULL },
    { 20U, NULL }, { 25U, NULL }, { 32U, NULL }, { 40U, NULL },
    { 50U, NULL }, { 60U, NULL }, { 80U, NULL }, { 100U, NULL },
    { 130U, NULL }, { 150U, NULL }, { 200U, NULL }, { 250U, NULL },
    { 300U, NULL }, { 400U, NULL }, { 500U, NULL }, { 600U, NULL },
    { 800U, NULL }, { 1000U, NULL }, { 1250U, NULL }, { 1600U, NULL },
    { 2000U, NULL }, { 2500U, NULL }, { 3200U, NULL }, { 4000U, NULL },
    { 5000U, NULL }, { 6400U, NULL }, { 8000U, NULL }, { 10000U, NULL },
    { 12500U, NULL }, { 16000U, NULL }, { 20000U, NULL }, { 25000U, NULL },
    { 32000U, NULL }, { 40000U, NULL }, { 50000U, NULL }, { 64000U, NULL },
    { 80000U, NULL }, { 100000U, NULL }, { 128000U, NULL },
    { 160000U, NULL },
};
static const shutter_step_t *shutter_step_of(uint32_t raw_x10)
{
    if (raw_x10 == 0U) return NULL;
    for (size_t i = 0; i < sizeof(k_shutter_steps) / sizeof(k_shutter_steps[0]); i++) {
        uint32_t n = k_shutter_steps[i].raw_x10;
        /* Within 3% of a nominal step (128 vs nominal 125): snap to it.
         * Anything between steps is not a shutter speed we can name.
         * Small long-exposure raws are integers, so 3% admits exact
         * values only (raw 7/9/11/12 stay unknown, never guessed). */
        if ((uint64_t)raw_x10 * 100U >= (uint64_t)n * 97U &&
            (uint64_t)raw_x10 * 100U <= (uint64_t)n * 103U)
            return &k_shutter_steps[i];
    }
    return NULL;
}
uint32_t kern_inst_shutter_snap_x10(uint32_t raw_x10)
{
    const shutter_step_t *st = shutter_step_of(raw_x10);
    return st ? st->raw_x10 : 0U;
}
/* 快门显示格式化（纯函数，host 可测）：长曝 1"/2.5"，分数档
 * 1/60、1/2.5，未知/范围外返回 false 且 out="--"。 */
bool kern_inst_shutter_format(uint32_t raw_x10, char *out, size_t cap)
{
    if (!out || cap == 0U) return false;
    const shutter_step_t *st = shutter_step_of(raw_x10);
    if (!st) {
        snprintf(out, cap, "--");
        return false;
    }
    if (st->long_label) {
        snprintf(out, cap, "%s", st->long_label);
    } else if (st->raw_x10 % 10U == 0U) {
        snprintf(out, cap, "1/%u", (unsigned)(st->raw_x10 / 10U));
    } else {
        snprintf(out, cap, "1/%u.%u", (unsigned)(st->raw_x10 / 10U),
                 (unsigned)(st->raw_x10 % 10U));
    }
    return true;
}
#define CAM_SHUTTER_SHADOW_VA 0x115CA5D00ULL
uint32_t kern_inst_camera_shutter_x10_shadow(void)
{
    uint32_t v = 0;
    if (!cam_read_u32(CAM_SHUTTER_SHADOW_VA, &v)) return 0U;
    return kern_inst_shutter_snap_x10(v) ? v : 0U;
}
/* 原始候选字（未过滤，只供变化日志真机对号）：长曝编码未验证，
 * 过滤值会把范围外原始值吞成 0，逐档对号必须看原始值。 */
uint32_t kern_inst_camera_shutter_x10_shadow_raw(void)
{
    uint32_t v = 0;
    if (!cam_read_u32(CAM_SHUTTER_SHADOW_VA, &v)) return 0U;
    return v;
}

/* ISO SHADOW candidate (FW 3.7, UNVERIFIED): bss word at 0x1_15CA_5D4C
 * holding the set ISO directly (same struct as the shutter candidate,
 * +0x4C), cross-voted against the known copy at CAM_ISO_VA_A. Displayed
 * only when both agree on a 1/3-stop step; disagreement shows --. When the
 * candidate is a valid step but the known copy differs, the camera is
 * taken to be in Auto ISO (set vs actual diverge; the actual value is not
 * located yet): iso_auto_out is set and 0 returned, so the HUD shows --
 * with the AUTO tag instead of passing the set value off as actual.
 * Heap candidates from the same captures are capture residue: not used.
 * Read-only, never written, no setter. */
#define CAM_ISO_SHADOW_VA 0x115CA5D4CULL
uint32_t kern_inst_camera_iso_shadow(uint8_t *iso_auto_out)
{
    if (iso_auto_out) *iso_auto_out = 0U;
    uint32_t cand = 0, known = 0;
    if (!cam_read_u32(CAM_ISO_SHADOW_VA, &cand) ||
        !cam_read_u32(CAM_ISO_VA_A, &known))
        return 0U;
    uint8_t m = kern_iso_model_of(cand);
    if (m == 0U || kern_iso_of_model(m) != cand) return 0U;
    if (cand != known) {
        if (iso_auto_out) *iso_auto_out = 1U;
        return 0U;
    }
    return cand;
}

/* Effective white-balance kelvin (FW 3.7): camera state object
 * 0x115CA5BC0 (same object as shutter +0x140 / ISO +0x18C), WB area
 * +0x1E4..+0x218 written by init fn 0x11CE70594; +0x1F4 u16 is the
 * effective kelvin (= base K at +0x218 + trim +0x1F2 x 50, formula
 * closed in struct-map analysis 2026-12-19, init writes 5000).
 * Located then but never wired to the HUD (audit 2026-12-20); wired
 * now. In AWB this is the computed effective value, in K mode the set
 * value; WB mode enum itself is still unlocated, so only the kelvin
 * number is shown. Out of 2000..12000 -> 0 (unknown, "--"). */
#define CAM_WB_KELVIN_VA 0x115CA5DB4ULL /* 0x115CA5BC0 + 0x1F4 */
uint32_t kern_inst_wb_kelvin(void)
{
    uint32_t v = 0;
    if (!cam_read_u32(CAM_WB_KELVIN_VA & ~3ULL, &v)) return 0U;
    v = (CAM_WB_KELVIN_VA & 3ULL) ? (v >> 16) : (v & 0xFFFFU);
    if (v < 2000U || v > 12000U) return 0U;
    return v;
}

/* WB raw shadow log (21): WB mode enum offset is unlocated (+0x1F0/+0x1F1
 * layout inference only). Log the raw word at +0x1F0 (mode bytes + trim
 * s16 at +0x1F2) and base kelvin +0x218 on change so the next run can
 * anchor AWB/AWBc/daylight/K against psm values. Log only, never shown. */
uint32_t kern_inst_wb_raw(uint32_t *base_k_out)
{
    uint32_t raw = 0, base = 0;
    if (!cam_read_u32(0x115CA5BC0ULL + 0x1F0U, &raw)) return 0U;
    if (cam_read_u32(0x115CA5BC0ULL + 0x218U, &base) && base_k_out)
        *base_k_out = base & 0xFFFFU;
    return raw;
}

/* Current Photo Style name when it can be read safely (FW 3.7 UI state):
 * UI + 0xE0C is the active style ID (10 = V-Log, 0x24..0x2D = My Photo Style slots 0..9,
 * whose 46-byte UTF-16LE names live at UI + 0x51D0 + 46*slot). Other built-in IDs are
 * resolved at runtime through the firmware's own style/tag table (see below), so no
 * ID->name mapping is guessed here. */


/* Firmware 3.7, stock Photo Style routing. Use only fixed, mapped normal
 * memory and copy individual bytes, including names spanning two pages.
 * No firmware setters, writes to the settings shadow, or file operations. */
static bool style_read(uintptr_t va, uint8_t *dst, size_t count)
{
    while (count) {
        size_t offset = va & 4095U;
        const volatile uint8_t *page = msnap_page(va - offset);
        if (!page) return false;
        size_t n = 4096U - offset;
        if (n > count) n = count;
        for (size_t j = 0; j < n; ++j) *dst++ = page[offset+j];
        count -= n;
        va += n;
    }
    return true;
}

static bool style_lut_name(const uint8_t *utf16)
{
    static const char expected[] = "VLOGC3.CUBE";
    for (size_t i = 0; i < sizeof(expected); ++i) {
        unsigned ch = utf16[i*2];
        if (utf16[i*2+1]) return false;
        if (!ch && i == 6) return true;  /* extension omitted by camera */
        if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
        if (ch != (unsigned)expected[i]) return false;
    }
    return true;
}

/* Stock UI reads the name from 0x11D05A83C and checks the corresponding
 * enable byte at 0x11CFA2698. Never call the persistent name writer. */
#define STYLE_NAME_BYTES 46U
#define STYLE_NAMES (S5II_UI_CONFIG_VA + 0x51D0U)
#define STYLE_FLAGS (S5II_UI_CONFIG_VA + 0x4F01U + 0x24U)
/* Single source for style labels: firmware tag -> baked whole-word name.
 * Tag spellings are Panasonic's published #LUMIXPHOTOSTYLE list; names
 * must match the LBUI baked tables.  Do not duplicate this mapping. */
static const struct { const char *tag; const char *name; } k_style_tags[] = {
    { "STD", "标准" }, { "VIVD", "生动" }, { "NAT", "自然" },
    { "LCLASN", "L.新经典" }, { "FLAT", "平直" },
    { "LAND", "风景画" }, { "PORT", "肖像" },
    { "MONO", "单色" }, { "LMONO", "L.单色" },
    { "LMONOD", "L.单色 D" }, { "LMONOS", "L.单色 S" },
    { "CNED2", "电影模式动态范围2" },
    { "CNEV2", "电影模式视频2" }, { "709L", "Like709" },
    { "VLOG", "V-Log" }, { "2100HLG", "Like2100(HLG)" },
    { "HLG", "Like2100(HLG)" },
    { "2100HLGF", "Like2100(HLG) 全范围" },
};
static const char *style_tag_name(const char *tag)
{
    for (unsigned j = 0; j < sizeof(k_style_tags) / sizeof(k_style_tags[0]); j++)
        if (!strcmp(tag, k_style_tags[j].tag)) return k_style_tags[j].name;
    return NULL;
}

bool kern_inst_photo_style(char *out, size_t cap)
{
    if (!out || cap < 2U) return false;
    uint8_t active = 0;
    if (!style_read(S5II_UI_CONFIG_VA + 0xe0cU, &active, 1U)) return false;
    static uint8_t last_active = 0xFFU;
    bool changed = active != last_active;
    if (changed) {
        last_active = active;
        lantern_log_printf("STYLE enum=%u\n", (unsigned)active);
    }
    if (active == 35U) {
        /* 实时 LUT: direct mapping anchored by the 21版 real-camera
         * log (enum=35 while Real-time LUT was selected; the ID is
         * not in the firmware tag table below).  Whole word matches
         * the baked LBUI style/CC tables. */
        snprintf(out, cap, "实时LUT");
        return true;
    }
    if (active == 10U) {
        snprintf(out, cap, "%s", style_tag_name("VLOG"));
        return true;
    }
    if (active >= 0x24U && active <= 0x2dU) {
        /* Baked whole-word table has MY PHOTO STYLE 1-10; custom names
         * are not in the table and would fall back to -- (20版回归). */
        snprintf(out, cap, "MY PHOTO STYLE %u", (unsigned)(active - 0x23U));
        return true;
    }
    /* Built-in styles: the firmware itself carries the ID->tag table at
     * 0x11E749B18 (evm_filmmode, FW 3.7; tools/verify_recording_paths.py
     * checks 20 entries of 16 bytes {u16 id, u64 tag ptr at +8}, entry 20
     * is the terminator id 46, and id 10 maps to "VLOG" -- the same ID
     * namespace as UI + 0xE0C). Read it live instead of hard-coding IDs:
     * active ID -> firmware tag -> manual whole-word name. Tag spellings
     * are Panasonic's published #LUMIXPHOTOSTYLE list. An ID/tag we do
     * not recognise is logged and shown as --, never guessed. */
    {
        uint8_t term[2];
        if (!style_read(0x11E749B18ULL + 20U * 16U, term, 2U) ||
            (uint16_t)(term[0] | (term[1] << 8)) != 46U)
            return false;   /* not the FW 3.7 table layout: do not trust it */
        for (unsigned i = 0; i < 20U; i++) {
            uint8_t ent[16];
            if (!style_read(0x11E749B18ULL + i * 16U, ent, sizeof(ent)))
                return false;
            if ((uint16_t)(ent[0] | (ent[1] << 8)) != active) continue;
            uint64_t ptr = 0;
            for (int b = 7; b >= 0; b--) ptr = (ptr << 8) | ent[8 + b];
            char tag[16];
            if (!style_read((uintptr_t)ptr, (uint8_t *)tag, sizeof(tag)))
                return false;
            tag[sizeof(tag) - 1] = '\0';
            const char *name = style_tag_name(tag);
            if (name) {
                snprintf(out, cap, "%s", name);
                return true;
            }
            if (changed)
                lantern_log_printf("STYLE enum=%u tag=%s unknown\n",
                                   (unsigned)active, tag);
            return false;
        }
        if (changed)
            lantern_log_printf("STYLE enum=%u not in firmware table\n",
                               (unsigned)active);
    }
    return false;
}

/* ---- 3.0 shadow logs (read-only, never displayed) ----
 * Candidates from the local-agent research overview 2026-12-20
 * (static/snapshot evidence, not yet real-camera follow-verified):
 *   OSD_ST display model 0x12131B978: batch 3 logs every u16 change
 *     at +0x00..+0x90 as one diff line "+0x3a=22->23 ..." (first
 *     successful read is the silent baseline), so one short test
 *     switching AF mode/area, detection, drive, dial, metering and
 *     EV compensation labels each field by the offset that moves;
 *   battery level state byte 0x115D07EAA / 0x10F819216 + raw ADC
 *     u16 0x115D07EB0 (level only, no percentage is shown anywhere;
 *     2026-12-21 logs: state byte = 3 in both slots, ADC u16 ~763
 *     jittering -- the old u16/u32 reads duplicated each field);
 *   exposure-mode candidate A+0x227 u8, A = 0x115CA5BC0 (the current
 *     exposure struct base: shutter A+0x140, ISO A+0x18C, WB K
 *     A+0x1F4 all verified in this file).
 * 候选对号（2026-12-21 降耗回传单轮证据，只接影子日志不上屏）：
 *   OSD +0x60 跟随 ISO 400->800->400，与现有 ISO 直读重复，
 *     不重复接显示，只记 OSD_CAND iso60 与直读日志对时核对；
 *   OSD +0x54 随 EV/调整键 0<->1，作调整态候选记 OSD_CAND
 *     adj54，EV 数值字段未定位、曝光补偿保持 -- 不造假；
 *   电量 state 3->4 与掉 1 格同轮，作掉格候选只记 BATT 日志，
 *     单轮不足以定格数映射，电量格/百分比不上屏不反推；
 *   曝光模式拨盘档位未定位（该轮转过头作废），档位保持 --，
 *     MODE 候选继续只记影子日志。
 * One line each, logged only on change (>=200 ms apart, a change
 * inside the window logs its final value on a later tick); BATT
 * logs on state change plus a 60 s ADC sample, so ADC jitter alone
 * never spams the log.  Safe
 * reads only (style_read/msnap_page translation check): an
 * unreadable address logs one "fail" line per transition, never
 * crashes, and nothing here feeds the HUD display. */
#define SHADOW_OSD_VA   0x12131B978ULL
#define SHADOW_BATT_VA  0x115D07EAAULL
#define SHADOW_BATT2_VA 0x10F819216ULL
#define SHADOW_ADC_VA   0x115D07EB0ULL
#define SHADOW_MODE_VA  (0x115CA5BC0ULL + 0x227U)   /* A+0x227 */
#define SHADOW_MIN_MS   200U
#define SHADOW_OSD_FIELDS 73U   /* u16 offsets +0x00, +0x02, ..., +0x90 */

typedef struct { bool started; bool ok; uint32_t ms; } shadow_gate_t;
static bool shadow_gate_due(shadow_gate_t *g, bool ok, bool changed)
{
    if (g->started && ok == g->ok && !changed) return false;
    if (g->started && (int32_t)(kern_time_ms() - g->ms) < (int32_t)SHADOW_MIN_MS)
        return false;   /* retry next tick with the final value */
    g->started = true;
    g->ok = ok;
    g->ms = kern_time_ms();
    return true;
}
static uint16_t shadow_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

/* "+0x02=0->7 +0x3a=22->23" for the fields that moved; returns the
 * changed count.  Pure, so host tests pin the format exactly. */
int kern_inst_osd_shadow_diff(const uint16_t *oldv, const uint16_t *newv,
                              char *out, size_t cap)
{
    int changed = 0;
    size_t n = 0;
    if (cap) out[0] = '\0';
    for (uint32_t i = 0; i < SHADOW_OSD_FIELDS; i++) {
        if (oldv[i] == newv[i]) continue;
        changed++;
        if (n + 1U < cap)
            n += (size_t)snprintf(out + n, cap - n, "%s+0x%02x=%u->%u",
                                  n ? " " : "", (unsigned)(i * 2U),
                                  (unsigned)oldv[i], (unsigned)newv[i]);
    }
    return changed;
}

void kern_inst_shadow_log_tick(void)
{
    /* OSD_ST +0x00..+0x90 all-u16 diff (batch 3) */
    {
        static shadow_gate_t gate;
        static uint16_t baseline[SHADOW_OSD_FIELDS];
        static bool have_baseline;
        uint8_t raw[SHADOW_OSD_FIELDS * 2U];
        uint16_t cur[SHADOW_OSD_FIELDS];
        bool ok = style_read(SHADOW_OSD_VA, raw, sizeof(raw));
        if (ok)
            for (uint32_t i = 0; i < SHADOW_OSD_FIELDS; i++)
                cur[i] = shadow_u16(raw + i * 2U);
        static uint32_t changed_total;
        static uint32_t last_alive_ms;
        static bool alive_started;
        if (ok && !have_baseline) {
            /* first read: baseline line only, never a 73-field dump */
            memcpy(baseline, cur, sizeof(baseline));
            have_baseline = true;
            gate.started = true;
            gate.ok = true;
            gate.ms = kern_time_ms();
            last_alive_ms = kern_time_ms();
            alive_started = true;
            uint32_t cks = 0;
            for (uint32_t i = 0; i < SHADOW_OSD_FIELDS; i++)
                cks = cks * 33U + cur[i];
            lantern_log_printf("OSD baseline checksum=%08x t=%ums\n",
                               (unsigned)cks, (unsigned)kern_time_ms());
        } else if (!ok) {
            if (shadow_gate_due(&gate, false, false))
                lantern_log_printf("OSD shadow fail t=%ums\n",
                                   (unsigned)kern_time_ms());
            /* baseline kept: recovery diffs against pre-fail values */
        } else {
            static char list[SHADOW_OSD_FIELDS * 20U]; /* off stack */
            int changed = kern_inst_osd_shadow_diff(baseline, cur,
                                                    list, sizeof(list));
            if (changed && shadow_gate_due(&gate, true, true)) {
                /* 整行一次输出，日志原子化后不与影子行撕裂。 */
                changed_total += (uint32_t)changed;
                lantern_log_printf("OSD shadow %s t=%ums\n", list,
                                   (unsigned)kern_time_ms());
                memcpy(baseline, cur, sizeof(baseline));
            }
            /* changed inside the rate window: baseline stays, the
             * final diff logs on a later tick */
        }
        /* 候选显式行（只日志不上屏）：+0x54 调整态、+0x60 ISO
         * 重复字段，与差分行同源同采样，判读免从整组差分里挑。 */
        {
            static bool cand_have;
            static uint16_t cand_adj54, cand_iso60;
            if (ok) {
                uint16_t adj54 = cur[0x54U / 2U];
                uint16_t iso60 = cur[0x60U / 2U];
                if (cand_have && adj54 != cand_adj54)
                    lantern_log_printf("OSD_CAND adj54=%u->%u t=%ums\n",
                                       (unsigned)cand_adj54,
                                       (unsigned)adj54,
                                       (unsigned)kern_time_ms());
                if (cand_have && iso60 != cand_iso60)
                    lantern_log_printf("OSD_CAND iso60=%u->%u t=%ums\n",
                                       (unsigned)cand_iso60,
                                       (unsigned)iso60,
                                       (unsigned)kern_time_ms());
                cand_adj54 = adj54;
                cand_iso60 = iso60;
                cand_have = true;
            }
        }
        if (alive_started &&
            (int32_t)(kern_time_ms() - last_alive_ms) >= 15000) {
            last_alive_ms = kern_time_ms();
            uint32_t cks = 0;
            if (ok)
                for (uint32_t i = 0; i < SHADOW_OSD_FIELDS; i++)
                    cks = cks * 33U + cur[i];
            lantern_log_printf("OSD alive ok=%u changed_total=%u checksum=%08x t=%ums\n",
                               ok ? 1U : 0U, (unsigned)changed_total,
                               (unsigned)cks, (unsigned)kern_time_ms());
        }
    }
    /* Battery level state byte + raw ADC u16 (log only, no % display,
     * bars not wired until a level-drop cross-check).  Logged on
     * state change, plus one ADC sample every 60 s; ADC jitter
     * inside the window stays silent. */
    {
        static bool have_logged, fail_logged;
        static uint16_t logged_state, logged_state2;
        static uint32_t last_log_ms;
        uint8_t b[2];
        uint16_t state = 0, state2 = 0, adc = 0;
        bool ok = style_read(SHADOW_BATT_VA, b, 1U);
        if (ok) { state = b[0]; ok = style_read(SHADOW_BATT2_VA, b, 2U); }
        if (ok) { state2 = shadow_u16(b); ok = style_read(SHADOW_ADC_VA, b, 2U); }
        if (ok) adc = shadow_u16(b);
        uint32_t now = kern_time_ms();
        bool min_gap = !have_logged ||
                       (int32_t)(now - last_log_ms) >= (int32_t)SHADOW_MIN_MS;
        if (!ok) {
            if (!fail_logged && min_gap) {
                fail_logged = true;
                have_logged = true;
                last_log_ms = now;
                lantern_log_printf("BATT shadow fail t=%ums\n",
                                   (unsigned)now);
            }
        } else {
            bool state_changed = fail_logged || !have_logged ||
                                 state != logged_state ||
                                 state2 != logged_state2;
            bool sample_due = have_logged && !fail_logged &&
                              (int32_t)(now - last_log_ms) >= 60000;
            if ((state_changed || sample_due) && min_gap) {
                fail_logged = false;
                have_logged = true;
                logged_state = state; logged_state2 = state2;
                last_log_ms = now;
                lantern_log_printf("BATT shadow state=%u state2=%u adc=%u t=%ums\n",
                                   (unsigned)state, (unsigned)state2,
                                   (unsigned)adc, (unsigned)now);
            }
            /* state change inside the rate window: logged_* stays,
             * the final value logs on a later tick */
        }
    }
    /* Exposure-mode candidate A+0x227 u8 */
    {
        static shadow_gate_t gate;
        static uint8_t logged_mode;
        uint8_t mode = 0;
        bool ok = style_read(SHADOW_MODE_VA, &mode, 1U);
        bool changed = ok && mode != logged_mode;
        if (shadow_gate_due(&gate, ok, changed)) {
            if (!ok) {
                lantern_log_printf("MODE shadow fail t=%ums\n",
                                   (unsigned)kern_time_ms());
            } else {
                logged_mode = mode;
                lantern_log_printf("MODE shadow cand=%u t=%ums\n",
                                   (unsigned)mode, (unsigned)kern_time_ms());
            }
        }
    }
}
