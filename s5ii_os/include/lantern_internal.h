#ifndef LANTERN_INTERNAL_H
#define LANTERN_INTERNAL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "lantern_mem.h"
#include "lantern_svc.h"
#include "lantern_mod.h"

/* ---------- Assembly / low-level hardware helpers (runtime/crt0.S) ---------- */
#ifndef LANTERN_HOST_TEST
typedef uint64_t lantern_jmp_buf[14];
extern int      lantern_setjmp(lantern_jmp_buf env);
extern void     lantern_longjmp(lantern_jmp_buf env, int val);
extern uint64_t lantern_cntvct(void);
extern void     lantern_dc_ivac_range(uintptr_t addr, size_t len);
extern void     lantern_dc_cvac_range(uintptr_t addr, size_t len);
extern void     lantern_flush_code_smp(uintptr_t addr, size_t len);
extern uint32_t lantern_mmio_read32(uintptr_t addr);
extern void     lantern_mmio_write32(uintptr_t addr, uint32_t val);
#else
#include <setjmp.h>
typedef jmp_buf lantern_jmp_buf;
#define lantern_setjmp(env)      setjmp(env)
#define lantern_longjmp(env, v)  longjmp((env), (v))
uint64_t lantern_cntvct(void);
uint32_t lantern_mmio_read32(uintptr_t addr);
void     lantern_mmio_write32(uintptr_t addr, uint32_t val);
#endif

/* ---------- Dual-allocator & libc hooks (runtime/lantern_libc.c) ---------- */
void     lantern_libc_init(uintptr_t kheap_base, size_t kheap_size,
                           uintptr_t arena_base, size_t arena_size,
                           uintptr_t log_base, size_t log_size);
void    *lantern_kalloc(size_t size);
void     lantern_kfree(void *ptr);
uint32_t lantern_kheap_used(void);
void     lantern_arena_reset(void);
uint32_t lantern_arena_peak(void);
uint32_t lantern_log_length(void);
const char *lantern_log_text(void);   /* the kernel log so far (lantern_log_length bytes) */
uint64_t lantern_log_total(void);     /* bytes logged since boot; RAM keeps only the newest */
/* Copies log text starting at byte `from` (counted since boot). *skipped = bytes
 * that already left RAM. Returns the bytes copied (0 = nothing new). */
size_t   lantern_log_copy_since(uint64_t from, char *dst, size_t cap, uint64_t *skipped);
void     kern_log_open_sd(void);          /* start \DATA\LBLOGn.TXT for this session */
void     kern_log_flush_sd(bool force);   /* append new log text (rate-limited unless force) */
void     lantern_set_exit_jmp(lantern_jmp_buf *env);
int      lantern_last_exit_code(void);
void     lantern_log_printf(const char *fmt, ...);


/* ---------- Kernel Display Owner (kernel/kern_disp.c) ---------- */
void     kern_disp_init(uint8_t *backbuf);
uint8_t *kern_disp_acquire(uint32_t *out_w, uint32_t *out_h);
void     kern_disp_commit(void);
void     kern_disp_release(void);
void     kern_disp_clear(uint8_t color);
void     kern_disp_clear_port2_transparent(void);
void     kern_disp_stage_frame(bool staging);
void     kern_disp_ready_start(void);
void     kern_disp_ready_stop(void);
void     kern_disp_ready_frame(uint64_t addr, const volatile uint32_t *layout);
void     kern_disp_ready_dot(void);
void     kern_disp_invalidate(void);
void     kern_disp_own_prime(void);
/* Display commit probe and the own-GR0 experiment (kernel/kern_disp_own.c) */
bool     kern_disp_own_map(uint64_t addr, uint64_t *out);
int      kern_disp_watch_commits(void);
bool     kern_disp_own_requested(void);
bool     kern_disp_own_effective(void);
void     kern_disp_own_refresh(void);
uint8_t *kern_disp_own_buffer(void);
int      kern_disp_own_probe(lantern_disp_probe_t *out);
int      kern_disp_own_set(bool on);
void     kern_disp_own_shutdown(void);
void     kern_disp_own_log(void);
/* Stable display on plane 0x15 (kernel/kern_disp_plane.c) */
int      kern_disp_plane_set(bool on);
bool     kern_disp_plane_requested(void);
bool     kern_disp_plane_active(void);
bool     kern_disp_plane_stock_blocked(void); /* stock menu vote slot 0 == 0x00 (yield, no repair) */
bool     kern_disp_plane_owns(uint32_t disp);
uint8_t  kern_disp_plane_slot19(uint32_t disp, uint8_t base);
void     kern_disp_plane_commit(const uint8_t *fb, int s0, int s1);
void     kern_disp_plane_commit_rows(const uint8_t *fb, const uint8_t *dirty_rows);
void     kern_disp_plane_set_nonblock(bool nb);
void     kern_disp_plane_tick(const uint8_t *fb);
void     kern_disp_plane_osal_service(void);
void     kern_disp_plane_status(lantern_disp_plane_status_t *out);
/* Graphics-layer mode at plane start: 0 = stock GR0, start normally;
 * 1 = our plane left over from a warm restart (LBLOG1 2026-12-20:
 * mode 1 already, start refused WHY_MODE -> rc=-110 twice), clear the
 * residue back to stock first, then start; anything else: refuse. */
#define LPLANE_MODE_START   0U
#define LPLANE_MODE_RESIDUE 1U
#define LPLANE_MODE_REFUSE  2U
uint32_t kern_disp_plane_mode_action(uint32_t mode);
int      kern_disp_plane_variant(int v);
void     kern_disp_plane_log(void);
void     kern_disp_plane_shutdown(void);
void     kern_disp_plane_scale_rows(uint32_t *dst, size_t pitch_words, const uint8_t *fb, int s0, int s1,
                                    bool clean);
void     kern_disp_repaint_port2_all(void);
void     kern_disp_fill_rect(int x, int y, int w, int h, uint8_t color);
void     kern_disp_draw_rect(int x, int y, int w, int h, uint8_t color);
void     kern_disp_draw_text(int x, int y, const char *s, uint8_t fg, uint8_t bg, int scale);
void     kern_disp_draw_text_ex(int x, int y, const char *s, uint8_t fg, uint8_t bg, int sx, int sy);
int      kern_disp_ui_measure(const char *s, uint8_t font_id);
void     kern_disp_ui_text(int x, int y, const char *s, uint8_t fg, uint8_t font_id);
void     kern_disp_hud_text(int x, int y, const char *s, uint8_t fg, uint8_t font_id, uint8_t bg);
/* 临时快照卡标记用：取小号中文字形位图（24 行 2bit/像素），无字返回 NULL。 */
const uint64_t *kern_disp_zh_sm_glyph(uint32_t cp, int *xoff, int *width, int *advance);
void     kern_disp_ui_text_right(int rx, int y, const char *s, uint8_t fg, uint8_t font_id);
void     kern_disp_ui_icon(int x, int y, uint8_t icon_id, uint8_t fg);
void     kern_disp_anti_clear_tick(void);
void     kern_disp_anti_clear_rec_hud(void);
void     kern_disp_anti_clear_rec_idle(void);
bool     kern_disp_is_full_mode(void);
void     kern_disp_set_force_full(bool full);
const uint8_t *kern_disp_get_backbuf(void);
uint32_t kern_disp_last_commit_us(void);
uint32_t kern_disp_commit_count(void);
uint32_t kern_disp_full_commit_count(void);

/* ---------- Kernel Input Manager (kernel/kern_input.c) ---------- */
void     kern_input_init(uint64_t param0);
void     kern_input_shutdown(bool is_bg_task);
void     kern_input_poll_hw(void);
void     kern_input_log_drain(void);   /* main loop: KEY lines into LBLOG */
void     kern_input_set_shadow(bool on); /* touch/EV shadow log, default off, read-only */
/* 临时触摸反馈脉冲（影子门控，定位后移除）：非按键事件被影子日志
 * 记录时亮约 400 ms，只证明事件到达，不代表已定位触摸通道。 */
bool     kern_input_shadow_pulse_active(void);
void     kern_input_inject(lantern_btn_t btn, bool pressed);
int      kern_input_pop(lantern_input_ev_t *ev_out);
uint32_t kern_input_held_mask(void);
void     kern_input_flush(void);
bool     kern_input_home_chord_triggered(void);
void     kern_input_clear_home_chord(void);
bool     kern_input_toggle_triggered(void);
bool     kern_input_take_toggle(void);
bool     kern_input_is_hooked(void);
void     kern_input_set_chord_mode(uint8_t mode);
void     kern_input_set_toggle_mode(uint8_t mode);
void     kern_input_set_suppress(bool suppress);
bool     kern_input_get_suppress(void);
/* Bits kept away from the camera while keys pass through (Live HUD navigation). */
void     kern_input_set_consume(uint32_t bank0_mask, uint32_t bank1_mask, uint32_t bank2_mask);

/* ---------- Live HUD shooting overlay (kernel/kern_live_hud.c) ---------- */
void     kern_live_hud_enter(void);
void     kern_live_hud_exit(void);
void     kern_live_hud_tick(void);
bool     kern_live_hud_aperture_redraw_due(const char *drawn, const char *lens,
                                           uint32_t ms_since_draw);
/* 降耗第一步（2026-12-21）：全状态签名。拍摄态去掉每秒无条件全帧
 * 重绘，签名不变不提交，变化 50 ms 节流。签名含全部读数字段（录制
 * 时间按秒量化，显示本就到秒）与页/选中/开关/脉冲/语言/EV 展开帧/
 * 快照页状态；闪烁相位在 state.battery_blink_on 内。 */
typedef struct {
    lantern_live_hud_state_t st;
    uint32_t open, page, sel, pulse, lang_zh, ev_frames;
    uint32_t snap_field, snap_value, snap_saved;
    char     snap_msg[80];
} lantern_hud_signature_t;
void     kern_live_hud_signature_build(lantern_hud_signature_t *sig,
                                       const lantern_live_hud_state_t *st,
                                       bool pulse);
bool     kern_live_hud_signature_due(const lantern_hud_signature_t *drawn,
                                     const lantern_hud_signature_t *cur,
                                     bool drawn_valid, uint32_t ms_since_draw);
void     kern_live_hud_render(void);
bool     kern_live_hud_active(void);
bool     kern_live_hud_control_open(void);
void     kern_live_hud_prearm_open(void); /* packet path: arm open consume mask on Q edge */
uint8_t  kern_live_hud_page(void);
uint8_t  kern_live_hud_selection(void);
uint32_t kern_live_hud_snap_field(void);
uint32_t kern_live_hud_snap_value(void);
const char *kern_live_hud_snap_msg(void);
uint32_t kern_live_hud_snap_saved(void);
bool     kern_live_hud_grid_on(void);
bool     kern_live_hud_af_frame_on(void);
bool     kern_live_hud_details_on(void);
bool     kern_live_hud_lang_zh(void);
/* GPT D baked-asset HUD (kernel/kern_hud_lbui.c): assets on card
 * \DATA\LBUI.BIN, loaded whole into RAM on HUD entry, blitted into
 * the 960x640 ARGB plane (direct draw device-verified over many
 * rounds, builds 20/21); missing/mismatched file degrades to the
 * stock UI (HUD does not enter, GR1 restored).  This is the only
 * HUD draw route (3.0 batch 3 deleted the embedded-atlas route). */
void     kern_hud_lbui_try_load(void);
bool     kern_hud_lbui_loaded(void);
bool     kern_hud_lbui_applies(void); /* loaded + HUD active + new UI (not stock) + page 0/1 */
void     kern_hud_lbui_draw(uint32_t *dst, int pitch_words);
void     kern_hud_lbui_ev_expand(void);   /* EV调整态展开长弧±5 */
bool     kern_hud_lbui_ev_expanded(void);
int      kern_hud_lbui_ev_frames(void); /* 展开剩余帧，进签名驱动动画 */
#ifdef LANTERN_HOST_TEST
void     kern_hud_lbui_host_set_loaded(int loaded); /* test seam: -1 clear, see kern_hud_lbui.c */
void     kern_hud_lbui_host_install_pack(const uint8_t *pack, size_t len); /* host帧对比 seam */
void     kern_hud_lbui_host_uninstall_pack(void);
bool     kern_hud_lbui_host_blit(uint32_t *dst, int pitch_words, uint16_t id,
                                 int ox, int oy, int alpha);
#endif
/* Basic-info provider + formatters (mode/AF/battery/shots/detect).
 * Unknown or out-of-range always formats "--". */
void     kern_hud_info_provider(lantern_hud_info_t *out);
void     kern_hud_info_format_mode(uint8_t mode, char *out, size_t cap);
void     kern_hud_info_format_af(uint8_t af, char *out, size_t cap);
void     kern_hud_info_format_battery(uint8_t pct, char *out, size_t cap);
void     kern_hud_info_format_shots(uint32_t shots, char *out, size_t cap);
void     kern_hud_info_format_detect(uint8_t detect, char *out, size_t cap);
/* Exposure scale: comp/MM mutual exclusion by mode + ISO-auto state.
 * Unknown kind or invalid/out-of-range value formats "--" and draws no
 * marker; the marker caps at +/-3 EV with an overflow flag. */
uint8_t  kern_hud_info_ev_scale_kind(const lantern_hud_info_t *info);
bool     kern_hud_info_ev_scale_value(const lantern_hud_info_t *info,
                                      int16_t *thirds_out);
void     kern_hud_info_format_ev_scale(const lantern_hud_info_t *info,
                                       char *out, size_t cap);
void     kern_live_hud_ev_scale_text(const lantern_live_hud_state_t *st,
                                     char *out, size_t cap);
int16_t  kern_live_hud_ev_scale_clamp_thirds(int16_t thirds, bool *overflow);
uint8_t  kern_live_hud_ev_scale_color(bool valid, int16_t thirds);
/* Playback info layer shares the shooting model: one formatted line. */
void     kern_live_hud_playback_info_line(const lantern_hud_info_t *info,
                                          char *out, size_t cap);
/* Page state machine skeleton: transitions log to LBLOG, unknown events
 * keep state, uncertain playback inference yields to stock info. */
uint8_t  kern_page_fsm_state(void);
uint8_t  kern_page_fsm_event(uint8_t ev);
void     kern_page_fsm_reset(void);
/* DISP cycle: 3 default, 4 with highlight level enabled. Level stays
 * LPAGE_DISP_UNKNOWN (yield) until calibrated against a known screen. */
void     kern_page_fsm_set_disp_cycle(uint8_t steps);
void     kern_page_fsm_calibrate_disp(uint8_t level);
uint8_t  kern_page_fsm_disp_level(void);
uint8_t  kern_page_fsm_zoom_level(void);   /* 0=off, 1..4 = 2x/4x/8x/16x */
uint8_t  kern_page_fsm_thumb_level(void);  /* 0=off, 1..3 = 12/30/calendar */
bool     kern_page_fsm_self_draw(void);
const char *kern_page_fsm_state_name(uint8_t state);
const char *kern_page_fsm_event_name(uint8_t ev);
/* Exposure shadow label (dynamic per present field) + value colour:
 * amber shadow, white formal, gray "--". */
void     kern_live_hud_shadow_label(const lantern_live_hud_state_t *st,
                                    char *out, size_t cap);
uint8_t  kern_live_hud_shadow_value_color(uint8_t shadow, const char *value);
/* Battery bars (manual 5-bar + red blink): segment count, colour (amber
 * 1-bar, red only for red blink, gray unknown) and approx 1 Hz phase. */
uint8_t  kern_live_hud_battery_segments(uint8_t bars);
uint8_t  kern_live_hud_battery_color(uint8_t bars, uint8_t blink_on);
bool     kern_live_hud_battery_blink_on(uint32_t ms);
void     kern_live_hud_get_state(lantern_live_hud_state_t *out);
void     kern_live_hud_set_state(const lantern_live_hud_state_t *st);
void     kern_live_hud_set_lang(int lang);
void     kern_live_hud_set_theme(int theme); /* placeholder: any value stays reference */
uint8_t  kern_live_hud_theme(void);
bool     kern_live_hud_stock_shown(void); /* DISP two-state: pure stock shown persistently */
bool     kern_inst_photo_style(char *out, size_t cap);
void     kern_input_install_btn_boot_hook(void);
bool     kern_input_btn_boot_hook_armed(void);
/* Raw k19 button banks (0 = keys, 1 = dials/switches, 2 = joystick/AF-ON) and the REC button. */
void     kern_input_raw_banks(uint32_t out[3]);
int      kern_input_set_rec_button(uint8_t bank, uint32_t mask);
void     kern_input_get_rec_button(uint8_t *bank, uint32_t *mask);
void     kern_input_learn_rec_start(void);
int      kern_input_learn_rec_state(uint8_t *bank, uint32_t *mask); /* 0 off, 1 waiting, 2 found */
void     kern_input_learn_rec_stop(void);
uint32_t kern_input_census(lantern_input_census_t *out, uint32_t cap);
#ifdef LANTERN_HOST_TEST
uint32_t kern_input_host_banks(uint32_t b0, uint32_t b1, uint32_t b2);
void     kern_input_host_shadow_msg(uint32_t src, uint32_t event_id, uint64_t param);
#endif

/* ---------- OSAL 通道（kernel/kern_osal.c）：文件/GR1/CRUS 请求在
 * OSAL 上下文执行；音频 broker 已于剥离批C 删除。 ---------- */
void     kern_osal_init(bool bg_mode);
void     kern_osal_osal_poll_once(void);
void     kern_osal_osal_enforce_gr1_fast(void);
int      kern_osal_disp_hide_gr1(void);
int      kern_osal_disp_restore_gr1(void);
void     kern_osal_disp_keep_gr1_hidden(void);
uint8_t  kern_osal_gr1_slot19_base(void);
void     kern_osal_osal_kick(void);
bool     kern_osal_is_gr1_hidden(void);
int      kern_osal_read_at(const char *path, uint64_t off, void *dst, size_t cap, size_t *got);
int      kern_osal_file_read(const char *path, void *dst, size_t max_bytes, size_t *out_bytes);
int      kern_osal_file_read_prog(const char *path, void *dst, size_t max_bytes, size_t *out_bytes,
                                    lantern_progress_cb_t cb, void *ctx);
int      kern_osal_file_write(const char *path, const void *src, size_t bytes,
                                char *actual_path_out, size_t actual_path_cap);
int      kern_osal_file_open(const char *path, uint32_t mode,
                               char *actual_path_out, size_t actual_path_cap);
int      kern_osal_file_write_fd(int fd, const void *src, size_t bytes, size_t *out_written);
int      kern_osal_file_write_fd_chunk(int fd, const void *src, size_t bytes,
                                         uint32_t dfs_chunk_bytes, size_t *out_written);
int      kern_osal_file_write_fd_async_start(int fd, const void *src, size_t bytes,
                                               uint32_t dfs_chunk_bytes);
bool     kern_osal_file_write_fd_async_busy(void);
int      kern_osal_file_write_fd_async_wait(size_t *out_written);
int      kern_osal_file_seek(int fd, uint64_t offset);
int      kern_osal_file_sync(int fd);
int      kern_osal_file_close(int fd);
int      kern_osal_file_append(const char *path, const void *src, size_t bytes);
int      kern_osal_file_has_size(const char *path, uint64_t min_bytes, bool *exists_ok);
void     kern_osal_file_close_all(void);
int      kern_osal_crus_read(uint32_t reg, uint32_t *val_out);
void     kern_osal_set_inject_export_fail(bool enable);
bool     kern_osal_get_inject_export_fail(void);

/* ---------- Kernel Instruments: Memory Snapshot & Jobs (kernel/kern_instruments.c) ---------- */
void     kern_inst_init(void *dataset_mem, size_t dataset_bytes,
                        void *export_mem, size_t export_bytes,
                        void *frame_pool, size_t frame_pool_bytes);
typedef struct { const char *name; uint64_t va; uint32_t len; } lantern_memsnap_region_t;
int      kern_inst_memsnap_field(uint32_t field, uint32_t value, lantern_memsnap_result_t *out,
                                lantern_progress_cb_t cb, void *ctx);
int      kern_inst_memsnap(uint32_t iso_label, lantern_memsnap_result_t *out, lantern_progress_cb_t cb, void *ctx);
const uint8_t *msnap_page(uint64_t page_va); /* page translation, kern_instruments.c */
#define KERN_ISO_STEPS 37U
extern const uint32_t kern_iso_steps[KERN_ISO_STEPS]; /* 1/3-stop ISO series, 50..204800 */
uint8_t  kern_iso_model_of(uint32_t iso);  /* 1 + index of nearest step, 0 for iso 0 */
uint32_t kern_iso_of_model(uint8_t model); /* ISO of a model id, 0 if unknown */
uint32_t kern_inst_camera_iso(void);   /* the camera's ISO from RTOS state, 0 = not readable */
uint32_t kern_inst_camera_aperture_x10_shadow(void); /* unverified shadow candidate, x10, 0 = unknown */
uint32_t kern_inst_camera_aperture_x10_shadow_raw(void);
uint32_t kern_inst_aperture_decode(uint32_t raw); /* low16 + sentinel */ /* raw candidate word for logging, 0 = unreadable */
uint32_t kern_inst_shutter_snap_x10(uint32_t raw_x10); /* nominal denominator x10, 0 = no nominal step */
uint32_t kern_inst_camera_shutter_x10_shadow(void); /* unverified shadow candidate, denominator x10, 0 = unknown */
uint32_t kern_inst_camera_shutter_x10_shadow_raw(void); /* raw candidate word, log only */
bool     kern_inst_shutter_format(uint32_t raw_x10, char *out, size_t cap); /* 长曝1"/分数1/60/未知-- */
uint32_t kern_inst_camera_iso_shadow(uint8_t *iso_auto_out); /* unverified shadow candidate, 0 = unknown/auto */
uint32_t kern_inst_wb_kelvin(void); /* effective WB kelvin from state object +0x1F4, 0 = unknown */
void     kern_inst_shadow_log_tick(void); /* OSD diff/battery/mode candidates, log only */
int      kern_inst_osd_shadow_diff(const uint16_t *oldv, const uint16_t *newv,
                                   char *out, size_t cap); /* "+0x3a=22->23 ...", changed count */
uint32_t kern_inst_wb_raw(uint32_t *base_k_out); /* WB area raw word +0x1F0.. for shadow log, 0 = unreadable */
#ifdef LANTERN_HOST_TEST
/* regions NULL: the camera's table again. hole_page_va: one page that reads as unmapped. */
void     kern_inst_memsnap_set_test(const lantern_memsnap_region_t *regions, size_t count,
                                    const uint8_t *img, uint64_t img_va, size_t img_len, uint64_t hole_page_va);
#endif
bool     kern_os_is_visible(void);
/* A3/A4: Async job generation & late-completion isolation */
uint32_t kern_inst_submit_async_job(lantern_job_kind_t kind, bool is_capture,
                                    uint32_t owner_view_gen, void *view_cb_buf,
                                    uint32_t *out_gen_id);
bool     kern_inst_complete_async_job(uint32_t job_id, uint32_t gen_id,
                                      uint32_t current_view_gen, int32_t rc,
                                      lantern_result_vocab_t vocab, const char *detail);

/* A1/A2/A9: ABI validation, view generation, degraded runtime & idle budget */
int      kern_validate_module_contract(const lantern_module_t *m, uint32_t runtime_caps,
                                       char *err_buf, size_t err_cap);
int      kern_launch_module_adhoc(const lantern_module_t *m, uint32_t runtime_caps);
uint32_t kern_view_generation(void);
bool     kern_runtime_is_degraded(void);
void     kern_runtime_clear_degraded(void);
void     kern_home_record_budget(uint32_t dt_ms, bool is_idle);
uint32_t kern_home_active_ms(void);
uint32_t kern_home_idle_ms(void);
uint32_t kern_inst_job_count(void);
bool     kern_inst_job_get(uint32_t index, lantern_job_t *out);
bool     kern_inst_job_find(uint32_t job_id, lantern_job_t *out);
bool     kern_inst_has_active_capture_job(void);
uint32_t kern_inst_active_job_count(void);
void     kern_inst_cancel_pending_jobs(void);

/* ---------- Kernel Main / Settings / Lifecycle (kernel/kern_main.c) ---------- */
uint32_t kern_time_ms(void);
void     kern_sleep_ms(uint32_t ms);
void     kern_get_health(lantern_health_t *out);
const lantern_settings_t *kern_get_settings(void);
const lantern_theme_t    *kern_get_theme(void);
int      kern_apply_settings(const lantern_settings_t *next);
int      kern_settings_save_sd(void);
int      kern_settings_load_sd(void);
bool     kern_os_is_visible(void);
void     kern_os_set_visible(bool visible);
const char *kern_toggle_hotkey_label(uint8_t mode);
const char *kern_toggle_hotkey_short_label(uint8_t mode);
uint32_t kern_module_count(void);
const lantern_module_t *kern_module_get(uint32_t idx);
mod_status_t kern_module_status(uint32_t idx);
const char  *kern_module_summary(uint32_t idx);
const char  *kern_module_last_error(uint32_t idx);
int      kern_launch_module(uint32_t idx);
int      kern_stop_active_module(void);
void     kern_request_shutdown(void);
void     kern_request_rec_exit(void);
bool     kern_shutdown_requested(void);
bool     kern_step_once(void);
uint32_t kern_shell_sleep_ms(bool os_visible); /* 拍摄态 50 ms / OS 可见 2 ms */

/* ---------- Home Shell UI (shell/home_ui.c) ---------- */
void     home_ui_init(void);
void     home_ui_set_banner(const char *msg, uint8_t color);
void     home_ui_tick(void);
void     home_ui_render(void);
bool     home_ui_is_idle(void);
uint32_t home_ui_selection(void);

/* ---------- Host-Test HAL ---------- */
#ifdef LANTERN_HOST_TEST
void     kern_disp_plane_host_buffer(uint32_t *first_frame);
void     kern_disp_plane_host_stock_block(bool blocked); /* simulate stock menu slot 0 = 0x00 */
void     kern_disp_plane_host_set_gr_mode(uint32_t mode); /* simulate graphics-layer mode residue */
uint32_t kern_disp_plane_host_gr_mode(void);
uint32_t kern_disp_plane_host_residue_cleanups(void);
lantern_cmd_page_t    *kern_host_cmd_page(void);
lantern_status_page_t *kern_host_status_page(void);
void     host_hal_init(const char *sd_root_dir);
void     host_hal_set_mmio(uint64_t addr, uint32_t val);
void     host_hal_set_crus(uint32_t reg, uint32_t val, int rc);
void     host_hal_advance_ms(uint32_t ms);
int      host_hal_read_at(const char *path, uint64_t off, void *dst, size_t cap, size_t *got);
int      host_hal_file_read(const char *path, void *dst, size_t max_bytes, size_t *out_bytes);
int      host_hal_file_write(const char *path, const void *src, size_t bytes,
                             char *actual_path_out, size_t actual_path_cap);
int      host_hal_file_open(const char *path, uint32_t mode,
                            char *actual_path_out, size_t actual_path_cap);
int      host_hal_file_write_fd(int fd, const void *src, size_t bytes, size_t *out_written);
int      host_hal_file_seek(int fd, uint64_t offset);
int      host_hal_file_sync(int fd);
int      host_hal_file_close(int fd);
int      host_hal_file_has_size(const char *path, uint64_t min_bytes, bool *exists_ok);
void     host_hal_file_close_all(void);
void     host_hal_file_reset_stats(void);
uint32_t host_hal_file_open_count(void);
uint32_t host_hal_file_close_count(void);
uint32_t host_hal_file_sync_count(void);
int      host_hal_crus_read(uint32_t reg, uint32_t *val_out);
#endif

#endif /* LANTERN_INTERNAL_H */
