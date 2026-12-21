#ifndef LANTERN_SVC_H
#define LANTERN_SVC_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* ============================================================================
 * Lumix Lightbulb OS v0.4 — Internal Service ABI v0 & Instrument Contracts
 *
 * A1: Versioned internal service ABI (no fixed public jump-table). Modules
 *     declare min_abi_major/minor and required_svc_mask; missing service fails
 *     BEFORE focus/display grab. Zero module-facing MMIO.
 * ============================================================================ */

#define LANTERN_SVC_ABI_MAJOR   0U
#define LANTERN_SVC_ABI_MINOR   15U

#define LANTERN_SVC_DISP        (1U << 0)
#define LANTERN_SVC_INPUT       (1U << 1)
/* bit 2 was LANTERN_SVC_AUDIO, retired in strip batch C */
#define LANTERN_SVC_FILE_READ   (1U << 3)
#define LANTERN_SVC_FILE_WRITE  (1U << 4)
#define LANTERN_SVC_CAPTURE     (1U << 5)
/* bit 6 was LANTERN_SVC_DATASET, retired in strip batch D */
#define LANTERN_SVC_JOBS        (1U << 7)
#define LANTERN_SVC_SETTINGS    (1U << 8)
#define LANTERN_SVC_ALL_KNOWN   (((1U << 9) - 1U) & ~((1U << 2) | (1U << 6)))

/* Hardware-Verified S5 II Port-2 CLUT8 Palette Indices (0x1_1E8A_0640 / 0x1_16DF_9848)
 * Every solid color below is verified A=0xFF (live A=64, 100% opaque — zero live-view bleed!).
 * Translucent dark shades (0xFC/0xE6/0x8F) are provided for customizable background opacity. */
#define LCOL_BLACK              0x01U  /* A=0xFF RGB=(  1,  1,  1) Pure opaque black */
#define LCOL_PANEL              0x0EU  /* A=0xFF RGB=( 26, 26, 26) Opaque dark charcoal */
#define LCOL_DKGRAY             0x16U  /* A=0xFF RGB=( 49, 52, 55) Opaque dark slate */
#define LCOL_MIDGRAY            0x19U  /* A=0xFF RGB=( 60, 60, 60) Opaque mid-dark gray */
#define LCOL_GRAY               0x37U  /* A=0xFF RGB=( 93,105,136) Opaque steel gray */
#define LCOL_LTGRAY             0xB8U  /* A=0xFF RGB=(208,208,208) Opaque light gray */
#define LCOL_WHITE              0x02U  /* A=0xFF RGB=(255,255,255) Opaque pure white */
#define LCOL_YELLOW             0x06U  /* A=0xFF RGB=(255,179, 22) Opaque gold yellow */
#define LCOL_ORANGE             0x83U  /* A=0xFF RGB=(240,110,  0) Opaque orange */
#define LCOL_RED                0x24U  /* A=0xFF RGB=(242,  5,  5) Opaque red */
#define LCOL_DARKRED            0x17U  /* A=0xFF RGB=(125, 27, 19) Opaque dark red */
#define LCOL_GREEN              0x07U  /* A=0xFF RGB=( 28,215, 24) Opaque bright green */
#define LCOL_DARKGREEN          0x80U  /* A=0xFF RGB=( 40, 70, 40) Opaque forest green */
#define LCOL_CYAN               0x08U  /* A=0xFF RGB=( 71,193,216) Opaque cyan */
#define LCOL_BLUE               0x14U  /* A=0xFF RGB=(  2,  3,242) Opaque royal blue */
#define LCOL_NAVY               0x10U  /* A=0xFF RGB=(  6, 47, 64) Opaque deep navy */
/* Refined cinema-grade opaque CLUT8 palette (verified A=0xFF from 0x1_1E8A_0640) */
#define LCOL_SUBTLE             0x1EU  /* A=0xFF RGB=( 68, 71, 73) Hairline AMOLED border */
#define LCOL_BORDER_SOFT        0x32U  /* A=0xFF RGB=( 93, 96, 97) Neutral soft border */
#define LCOL_DIM_GRAY           0x98U  /* A=0xFF RGB=(143,143,143) Muted secondary text */
#define LCOL_OFFWHITE           0xC8U  /* A=0xFF RGB=(222,222,222) Soft clean white */
#define LCOL_ICE                0x69U  /* A=0xFF RGB=(161,200,238) Mild cinema ice-blue */
#define LCOL_SAGE               0x59U  /* A=0xFF RGB=(136,181,173) Muted sage teal */
#define LCOL_TEAL_DARK          0x30U  /* A=0xFF RGB=( 54,104,133) Cinema dark slate-teal */
#define LCOL_MINT               0xE8U  /* A=0xFF RGB=( 95,192,134) Soft mint OK */
#define LCOL_PALE_MINT          0xEAU  /* A=0xFF RGB=(204,236,217) Pale forest text */
#define LCOL_PINE               0x25U  /* A=0xFF RGB=( 44, 99, 70) Deep pine selection */
#define LCOL_SAND               0xC4U  /* A=0xFF RGB=(254,220,124) Mild warm sand warn */
#define LCOL_PEACH              0x66U  /* A=0xFF RGB=(243,172,124) Warm tungsten accent */
#define LCOL_CREAM              0xD3U  /* A=0xFF RGB=(255,239,181) Soft warm off-white */
#define LCOL_BRONZE             0x82U  /* A=0xFF RGB=( 90, 80, 50) Dark bronze selection */
#define LCOL_CRIMSON            0x2FU  /* A=0xFF RGB=(196, 46, 41) Muted cinema crimson */
#define LCOL_WINE               0x13U  /* A=0xFF RGB=(111, 19, 16) Deep dark wine */
#define LCOL_ROSEWOOD           0x84U  /* A=0xFF RGB=( 90, 40, 40) Muted rosewood selection */
#define LCOL_CORAL              0x62U  /* A=0xFF RGB=(218,168,157) Soft astro-red accent */
#define LCOL_SHADE70            0xFCU  /* A=0xB3 RGB=(  1,  1,  1) 70% dark tint */
#define LCOL_SHADE50            0xE6U  /* A=0x80 RGB=(  1,  1,  1) 50% dark tint */
#define LCOL_SHADE35            0x8FU  /* A=0x58 RGB=(  1,  1,  1) 35% dark tint */
#define LCOL_TRANSP             0xFAU  /* A=0x00 100% transparent */

typedef struct {
    uint8_t bg;
    uint8_t header_bg;
    uint8_t panel_bg;
    uint8_t card_bg;
    uint8_t sel_bg;
    uint8_t sel_fg;
    uint8_t border;
    uint8_t sel_border;
    uint8_t fg;
    uint8_t fg_dim;
    uint8_t accent;
    uint8_t ok;
    uint8_t warn;
    uint8_t err;
} lantern_theme_t;

typedef enum {
    LTHEME_MIDNIGHT      = 0,
    LTHEME_HIGH_CONTRAST = 1,
    LTHEME_AMBER_NIGHT   = 2,
    LTHEME_MATRIX_GREEN  = 3,
    LTHEME_SLATE_MONO    = 4,
    LTHEME_CRIMSON_DARK  = 5,
    LTHEME_COUNT         = 6,
} lantern_theme_id_t;

typedef enum {
    LBG_SOLID_BLACK = 0,  /* 0x01 (100% opaque black — zero live-view bleed) */
    LBG_TINT_70     = 1,  /* 0xFC (70% dark translucent HUD) */
    LBG_TINT_50     = 2,  /* 0xE6 (50% dark translucent HUD) */
    LBG_TINT_35     = 3,  /* 0x8F (35% dark translucent HUD) */
    LBG_CLEAR       = 4,  /* 0xFA (0% clear floating overlay) */
    LBG_COUNT       = 5,
} lantern_bg_mode_t;

typedef enum {
    LACCENT_DEFAULT = 0,
    LACCENT_CYAN    = 1,
    LACCENT_YELLOW  = 2,
    LACCENT_GREEN   = 3,
    LACCENT_ORANGE  = 4,
    LACCENT_RED     = 5,
    LACCENT_WHITE   = 6,
    LACCENT_COUNT   = 7,
} lantern_accent_id_t;

typedef enum {
    LTOGGLE_AFON_HOLD = 0,  /* Hold AF-ON >= 500 ms (default: dedicated thumb button!) */
    LTOGGLE_DISP_Q    = 1,  /* Simultaneous DISP + Q chord */
    LTOGGLE_Q_HOLD    = 2,  /* Hold Q >= 600 ms */
    LTOGGLE_DISP_HOLD = 3,  /* Hold DISP >= 600 ms */
    LTOGGLE_AFON_DISP = 4,  /* Simultaneous AF-ON + DISP chord */
    LTOGGLE_PLAY_HOLD = 5,  /* Hold PLAY >= 600 ms */
    LTOGGLE_SET_HOLD  = 6,  /* Hold MENU/SET >= 600 ms */
    LTOGGLE_COUNT     = 7,
} lantern_toggle_mode_t;

typedef enum {
    LCHORD_BOTH       = 0,
    LCHORD_DISPQ_ONLY = 1,
    LCHORD_QHOLD_ONLY = 2,
    LCHORD_COUNT      = 3,
} lantern_chord_mode_t;

typedef struct {
    uint8_t hide_gr1;
    uint8_t ui_large_font;
    uint8_t theme_id;
    uint8_t home_chord_mode;
    uint8_t auto_shutdown_min;
    uint8_t bg_mode;           /* lantern_bg_mode_t (default LBG_SOLID_BLACK) */
    uint8_t accent_override;   /* lantern_accent_id_t */
    uint8_t toggle_hotkey;     /* lantern_toggle_mode_t (default LTOGGLE_PLAY_HOLD) */
    uint8_t keep_boot_hook;           /* 1 = arm volatile AF-ON+DISP SD boot hook on OS exit */
    /* The camera's REC button as a k19 bank bit, learned in Settings > REC Button */
    uint8_t  rec_bank;                /* 0..2 */
    uint32_t rec_mask;                /* one bit; 0x800 in bank 0 until learned */
    uint8_t  stable_display;          /* 1 = Lightbulb on display plane 0x15 (kern_disp_plane.c) */
    uint8_t  live_hud;                /* 1 = camera passthrough draws the Live HUD on plane 0x15 */
    uint8_t  hud_lang;                /* lantern_hud_lang_t: 0 auto, 1 English, 2 Chinese */
    uint8_t  hud_theme;               /* placeholder: legacy 0..2 still parsed/saved, no effect (always reference) */
    uint8_t  background_diag;         /* bit 0 skips ready dot, bit 1 defers periodic SD logging */
    uint8_t  input_shadow;            /* 1 = touch/EV shadow log to LBLOG (default 0, short-test only) */
} lantern_settings_t;

typedef enum {
    LHUD_LANG_AUTO = 0,   /* follow the camera language ID when readable, else English */
    LHUD_LANG_EN   = 1,
    LHUD_LANG_ZH   = 2,
    LHUD_LANG_COUNT = 3,
} lantern_hud_lang_t;

typedef enum {
    LHUD_THEME_REF = 0,
    /* 1 and 2 are legacy stored values: accepted so old configs load,
     * but the placeholder in kern_live_hud.c ignores them. */
    LHUD_THEME_COUNT = 3,
} lantern_hud_theme_t;

/* Live HUD shooting overlay (kernel/kern_live_hud.c).  Strings are already formatted for the
 * 720x480 UI font; the camera provider fills them from readouts, the host test can inject a
 * complete state. */
typedef struct {
    char     mode[6];          /* "M", "P", "S", "A", ... */
    char     lens[12];         /* "f/2.8" */
    char     shutter[12];      /* "1/60" or "250" */
    char     iso[10];          /* "400" (value only) */
    char     wb[8];            /* "AWB" */
    char     focus[8];         /* "AFC" */
    char     detect[12];       /* detected subject kind, "--" until located */
    char     style[32];        /* "STD", "V-LOG", ... */
    char     shots[10];        /* stills remaining, e.g. "3999" */
    char     remaining[12];    /* clip time remaining, e.g. "4m43s" */
    int16_t  ev_x10;           /* derived from ev_thirds, legacy x10 view */
    int16_t  ev_thirds;        /* scale value in 1/3 EV steps (comp or MM) */
    uint8_t  ev_kind;          /* lantern_hud_ev_kind_t: comp vs MM, exclusive */
    uint8_t  ev_comp_medium;   /* lantern_hud_ev_medium_t: stills/video cap */
    uint8_t  iso_auto;         /* 1 = show amber AUTO tag by ISO */
    uint8_t  battery_pct;      /* 0..100, 0xFF = unknown */
    uint8_t  battery_bars;     /* lantern_hud_battery_t, manual 5-bar + red blink */
    uint8_t  battery_blink_on; /* red-blink phase, 1 = lit (approx 1 Hz) */
    uint8_t  card_present;     /* 1 = card ready, 0 = no card, 2 = unknown (show --) */
    uint8_t  recording;        /* 1 = REC indicator / timer */
    uint32_t rec_ms;           /* elapsed recording time */
    uint8_t  grid;             /* 1 = 3x3 guide grid */
    uint8_t  safe_frame;       /* 1 = centre AF frame corners */
    uint8_t  details;          /* 1 = full top strip */
    uint8_t  ev_valid;     /* 1 = ev_thirds is a real readout, 0 = show -- */
    uint8_t  aperture_shadow;  /* 1 = lens from unverified shadow candidate: label it */
    uint8_t  shutter_shadow;   /* 1 = shutter from unverified shadow candidate */
    uint8_t  iso_shadow;       /* 1 = ISO from unverified shadow candidate */
} lantern_live_hud_state_t;

/* Basic-info model shared by the shooting HUD and the playback info layer
 * (yun 2026-12-19: one data model, not per-page patches). Every field has
 * an explicit unknown value; unlocated readouts stay unknown and render
 * "--", never a sample value. The provider in kern_live_hud.c is the single
 * wiring point as fields get located. */
typedef enum {
    LHUD_MODE_UNKNOWN = 0, LHUD_MODE_P, LHUD_MODE_A, LHUD_MODE_S, LHUD_MODE_M,
    LHUD_MODE_AUTO, LHUD_MODE_COUNT
} lantern_hud_mode_t;
typedef enum {
    LHUD_AF_UNKNOWN = 0, LHUD_AF_C, LHUD_AF_S, LHUD_AF_MF, LHUD_AF_A,
    LHUD_AF_COUNT
} lantern_hud_af_t;
/* Subject-detection kinds follow the S5II manual's six classes:
 * human / animal / car / motorcycle / train / airplane. */
typedef enum {
    LHUD_DETECT_UNKNOWN = 0, LHUD_DETECT_NONE, LHUD_DETECT_HUMAN,
    LHUD_DETECT_ANIMAL, LHUD_DETECT_CAR, LHUD_DETECT_MOTORCYCLE,
    LHUD_DETECT_TRAIN, LHUD_DETECT_PLANE,
    LHUD_DETECT_COUNT
} lantern_hud_detect_t;
#define LHUD_BATTERY_UNKNOWN 0xFFU
#define LHUD_SHOTS_UNKNOWN   0xFFFFFFFFU
/* Manual battery display: five bars (1 bar = <=19%) plus a red-blinking
 * state below it; the red-blink threshold is not in the manual and stays
 * unverified. Bars are primary: never reverse a percentage from bars. */
typedef enum {
    LHUD_BATT_UNKNOWN = 0, LHUD_BATT_1, LHUD_BATT_2, LHUD_BATT_3,
    LHUD_BATT_4, LHUD_BATT_5, LHUD_BATT_RED_BLINK, LHUD_BATT_COUNT
} lantern_hud_battery_t;
/* Detect slot: longest label (motorcycle) reserved width, left aligned so
 * kind switches never shift the layout. */
#define LHUD_DETECT_SLOT_W 63
/* Exposure scale semantics (manual, spec 2026-12-19): compensation and
 * manual-exposure assist MM are different fields and mutually exclusive
 * on screen. MM shows only in M mode with manual ISO; compensation in
 * P/A/S and M with auto ISO. Unknown mode/ISO state shows neither ("--"),
 * never a marker parked at 0. Compensation range: stills +/-5 EV,
 * video +/-3 EV, 1/3 steps; MM range/step/overflow are not in the manual
 * and stay unverified, so MM values are stored unclamped and only the
 * scale marker caps at +/-3 EV with an overflow triangle. */
typedef enum {
    LHUD_EV_UNKNOWN = 0, LHUD_EV_COMP, LHUD_EV_MM, LHUD_EV_COUNT
} lantern_hud_ev_kind_t;
/* Compensation cap depends on medium (manual): stills +/-5 EV, video
 * +/-3 EV. Reserved in the model now; the provider must set this before
 * wiring a real compensation readout so video values are not validated
 * against the stills cap. Unknown medium keeps the stills cap only as a
 * pre-provider placeholder. */
typedef enum {
    LHUD_EV_MEDIUM_UNKNOWN = 0, LHUD_EV_MEDIUM_STILLS, LHUD_EV_MEDIUM_VIDEO,
    LHUD_EV_MEDIUM_COUNT
} lantern_hud_ev_medium_t;
typedef enum {
    LHUD_ISO_AUTO_UNKNOWN = 0, LHUD_ISO_MANUAL, LHUD_ISO_AUTO,
    LHUD_ISO_AUTO_COUNT
} lantern_hud_iso_auto_t;
#define LHUD_EV_COMP_MAX_THIRDS 15   /* +/-5 EV stills, in 1/3 steps */
#define LHUD_EV_COMP_VIDEO_MAX_THIRDS 9   /* +/-3 EV video, in 1/3 steps */
#define LHUD_EV_SCALE_MAX_THIRDS 9   /* scale spans -3..+3 EV */
typedef struct {
    uint8_t  mode;         /* lantern_hud_mode_t */
    uint8_t  af;           /* lantern_hud_af_t */
    uint8_t  battery_pct;  /* 0..100, LHUD_BATTERY_UNKNOWN */
    uint8_t  battery_bars; /* lantern_hud_battery_t */
    uint32_t shots;        /* stills remaining, LHUD_SHOTS_UNKNOWN */
    uint8_t  detect;       /* lantern_hud_detect_t */
    uint8_t  iso_auto_state; /* lantern_hud_iso_auto_t */
    int16_t  ev_comp_thirds; /* compensation setting, 1/3 EV steps */
    uint8_t  ev_comp_valid;
    uint8_t  ev_comp_medium; /* lantern_hud_ev_medium_t: cap selection */
    int16_t  mm_thirds;      /* MM metering deviation, 1/3 EV steps */
    uint8_t  mm_valid;
} lantern_hud_info_t;

/* Page state machine (kernel/kern_page_fsm.c, level-1 skeleton): eight
 * states owned by the input layer; playback sub-states inferred from keys,
 * uncertain inference defaults to yield. */
typedef enum {
    LPAGE_SHOOTING = 0, LPAGE_DROPDOWN, LPAGE_STOCK_MENU,
    LPAGE_PB_NOINFO, LPAGE_PB_STOCK_INFO, LPAGE_PB_ZOOM,
    LPAGE_PB_THUMB, LPAGE_PB_DELETE, LPAGE_COUNT
} lantern_page_state_t;
typedef enum {
    LPAGE_EV_PULLDOWN_OPEN = 0, LPAGE_EV_PULLDOWN_CLOSE, LPAGE_EV_MENU,
    LPAGE_EV_MENU_CLOSE, LPAGE_EV_PLAY, LPAGE_EV_DISP,
    LPAGE_EV_SHUTTER_HALF, LPAGE_EV_REC,
    /* Playback zoom/thumbnail share the control dial (manual pp.473-477):
     * right steps zoom 2x/4x/8x/16x, left steps back and on into
     * thumbnails 12/30/calendar. Front/rear dials flip images, including
     * while zoomed; they never zoom or exit zoom. */
    LPAGE_EV_CTRL_DIAL_RIGHT, LPAGE_EV_CTRL_DIAL_LEFT,
    LPAGE_EV_FLIP_NEXT, LPAGE_EV_FLIP_PREV,
    LPAGE_EV_SELECT, LPAGE_EV_DELETE,
    LPAGE_EV_CONFIRM, LPAGE_EV_CANCEL, LPAGE_EV_UNCERTAIN, LPAGE_EV_COUNT
} lantern_page_event_t;
/* Playback DISP info levels (manual p.88): default 3-step cycle
 * info -> detail -> no-info; the no-blink highlight level makes 4 when
 * enabled in settings. Initial level on entering playback is unknown
 * (cross-session memory undocumented): yield until calibrated. */
typedef enum {
    LPAGE_DISP_INFO = 0, LPAGE_DISP_DETAIL, LPAGE_DISP_NOINFO,
    LPAGE_DISP_HIGHLIGHT, LPAGE_DISP_UNKNOWN = 0xFF
} lantern_page_disp_level_t;

#define LBG_NO_DOT 1U
#define LBG_DEFER_LOG 2U

typedef enum {
    LBTN_NONE       = 0,
    LBTN_LEFT       = 1,
    LBTN_RIGHT      = 2,
    LBTN_UP         = 3,
    LBTN_DOWN       = 4,
    LBTN_SET        = 5,
    LBTN_PLAY       = 6,
    LBTN_DISP       = 7,
    LBTN_Q          = 8,
    LBTN_REC        = 9,
    LBTN_SHUTTER    = 10,
    LBTN_AFON       = 11,
    LBTN_JOY_PRESS  = 12,
    LBTN_HOME_CHORD = 13,
    LBTN_TOGGLE_OS  = 14,
    LBTN_COUNT
} lantern_btn_t;

typedef struct {
    uint8_t  btn;
    uint8_t  pressed;
    uint16_t _pad;
    uint32_t time_ms;
} lantern_input_ev_t;

/* Display Probe: what goes through the firmware's GR plane commit (see kern_disp_own.c). */
typedef struct {
    uint32_t hits;
    uint32_t last_ms;
    uint64_t addr;            /* buffer address the firmware asked for */
    uint32_t stride, w, h;    /* descriptor words +8/+0xC/+0x10 (set-descriptor calls only) */
    uint32_t caller;          /* low 32 bits of the call site */
} lantern_disp_plane_t;

typedef struct {
    int32_t  hook_rc;         /* 0 hooked; <0 why not (signature, cave busy, host) */
    uint8_t  hooked;
    uint8_t  own_on;          /* experiment requested */
    uint8_t  own_effective;   /* a GR0 address register points at the private buffer */
    uint8_t  pipes_seen;      /* bit per pipe with a GR0 commit */
    uint32_t site_hits[4];    /* desc@3B7D0, desc@4E950, addr@3B7B4, addr@4E964 */
    uint32_t redirected;      /* GR0 commits rewritten to the private buffer */
    uint32_t unmapped;        /* GR0 commits while on that were not a Port-2 buffer */
    uint32_t forced;          /* commits Lightbulb made itself to switch at once */
    uint32_t uptime_ms;
    uint64_t own_addr;        /* private buffer address as handed to the firmware */
    lantern_disp_plane_t plane[4][2];   /* [pipe][0 = GR0, 1 = GR1] */
    uint32_t gr0_reg[4];      /* GR0 address register (pipes seen, and pipe 1) */
    uint32_t shadow_plane[4];
    uint64_t shadow_addr[4];
    uint64_t committed[4][2]; /* first 16 bytes of the committed descriptor */
} lantern_disp_probe_t;

/* Stable display: Lightbulb's picture on display plane 0x15 (see kern_disp_plane.c). */
typedef enum {
    LPLANE_OFF      = 0,  /* Lightbulb draws in the stock GR0 buffers */
    LPLANE_STARTING = 1,
    LPLANE_ON       = 2,  /* plane 0x15 shows Lightbulb's private buffers, GR0 is hidden */
    LPLANE_LOSING   = 3,  /* giving the screen back to GR0 after the firmware took the plane */
    LPLANE_LOST     = 4,  /* stopped by itself; stays off until switched off and on again */
    LPLANE_FAILED   = 5,  /* could not start (stop_reason / last_rc say why) */
} lantern_plane_state_t;

typedef enum {
    LPLANE_WHY_NONE      = 0,
    LPLANE_WHY_FIRMWARE  = 1,  /* a firmware function did not match FW 3.7 */
    LPLANE_WHY_OUTPUT    = 2,  /* the picture goes to an output other than the LCD */
    LPLANE_WHY_DESC      = 3,  /* the firmware refused or changed the plane descriptor */
    LPLANE_WHY_VOTE      = 4,  /* another vote slot keeps plane 0x15 off */
    LPLANE_WHY_BUSY      = 5,  /* the own GR0 experiment is on */
    LPLANE_WHY_TIMEOUT   = 6,  /* the firmware context did not answer */
    LPLANE_WHY_TAKEN     = 7,  /* the firmware put its own image on plane 0x15 */
    LPLANE_WHY_VOTES_CHG = 8,  /* the layer votes kept changing back */
    LPLANE_WHY_HOST      = 9,  /* host build: no display */
    LPLANE_WHY_MODE      = 10, /* the LCD's graphics layer could not be switched to the plane, or was switched back */
    LPLANE_WHY_STOCK_MENU = 11, /* stock menu voted slot 0 = 0x00: yield at once, never repair against it */
} lantern_plane_why_t;

typedef struct {
    uint8_t  requested;       /* stable display wanted */
    uint8_t  state;           /* lantern_plane_state_t */
    uint8_t  stop_reason;     /* lantern_plane_why_t */
    int8_t   front;           /* buffer on screen, -1 none */
    int32_t  last_rc;         /* last firmware return code that was not 0 */
    uint32_t flips;           /* buffers put on screen */
    uint32_t recasts;         /* votes put back after the firmware changed them */
    uint32_t waits;           /* commits that waited for a buffer to leave the screen */
    uint32_t deferred;        /* commits left for the next tick (no buffer free in time) */
    uint32_t render_us;       /* last frame conversion */
    uint32_t hide_patched;    /* stock slot 9 writes patched to keep the plane bit (2 = both) */
    uint8_t  votes[20];       /* layer votes of the LCD now */
    uint8_t  and_vote;        /* their AND */
    uint8_t  saved[4];        /* slots 9, 16, 18, 19 before the start */
    uint8_t  variant;         /* test variant: bit 0 alpha inverted, bit 1 video off */
    uint8_t  pad[2];
    uint32_t layer_mask;      /* requested layer mask of the LCD pipe */
    uint64_t desc_addr;       /* plane 0x15 descriptor address in the firmware table */
    uint32_t desc_plane, desc_pitch, desc_w, desc_h;
    uint64_t buf_addr[3];     /* our buffers as handed to the firmware */
    /* what the checks found (shown by Display Probe, so a fall-back can be read off the screen) */
    uint32_t bad_slots;       /* bit per vote slot ever found blocking GR2 (bit 19: slot 19 changed) */
    uint8_t  bad_vals[20];    /* the value each of those slots had when found */
    uint32_t desc_shared;     /* checks that found another plane (0xF..0x11) in the shared table entry */
    uint32_t lost_ms;         /* uptime when the plane let go */
    uint8_t  lost_votes[20];  /* the LCD's votes at that moment */
    uint8_t  lost_and;
    uint32_t lost_plane;      /* the table entry at that moment */
    uint64_t lost_addr;
} lantern_disp_plane_status_t;

/* A TSK4302 message kind seen while learning the REC button (not a k19 button packet). */
typedef struct {
    uint32_t src;
    uint32_t event_id;
    uint32_t count;
} lantern_input_census_t;

typedef void (*lantern_progress_cb_t)(size_t bytes_done, size_t max_bytes, void *ctx);

/* P0: Streaming/append SD file modes */
typedef enum {
    LANTERN_FMODE_READ   = 0,
    LANTERN_FMODE_WRITE  = 1,
    LANTERN_FMODE_APPEND = 2,
} lantern_file_mode_t;

/* ============================================================================
 * Instrument Service Types: memory snapshot / jobs (strip batch D kept only
 * these; regsnap/regdiff/frame-probe/timing/sd-bench/linux-dump types retired)
 * ============================================================================ */
#define LANTERN_MAX_JOBS        32

/* Memory snapshot (ISO probe): RTOS settings, program data, bss, heap and app memory to
 * \DATA\MEMSNnn.BIN + .TXT, labelled with the ISO the camera was set to. Read-only. */
typedef struct {
    uint32_t index;              /* nn of MEMSNnn */
    uint32_t iso_label;          /* ISO the user set on the camera before this snapshot */
    uint32_t total_bytes;
    uint32_t zero_pages;         /* 4 KiB pages that were not readable, written as zeros */
    uint32_t total_ms;
    char     out_path[64];
    char     detail[64];
} lantern_memsnap_result_t;

typedef enum {
    LANTERN_JOB_QUEUED    = 0,
    LANTERN_JOB_RUNNING   = 1,
    LANTERN_JOB_DONE      = 2,
    LANTERN_JOB_FAILED    = 3,
    LANTERN_JOB_CANCELLED = 4,
} lantern_job_state_t;

typedef enum {
    /* 1/2/3/4/7/11 were regsnap/export/health/frame/sd-bench/linux-dump,
     * retired in strip batch D; values not reused. */
    LANTERN_JOB_KIND_MEMSNAP    = 12,
} lantern_job_kind_t;

/* B8: First-class result vocabulary (unknown is NEVER zero!) */
typedef enum {
    LANTERN_RES_OK                     = 0,
    LANTERN_RES_UNAVAILABLE            = 1,
    LANTERN_RES_SENSOR_REJECT          = 2,
    LANTERN_RES_PIPELINE_ERROR         = 3,
    LANTERN_RES_INDETERMINATE          = 4,
    LANTERN_RES_UNSUPPORTED_TRANSITION = 5,
} lantern_result_vocab_t;

/* B5: Export semantics ("captured, not exported" is first-class) */
typedef enum {
    LANTERN_EXPORT_NONE                   = 0,
    LANTERN_EXPORT_CAPTURED_NOT_EXPORTED  = 1,
    LANTERN_EXPORT_DONE                   = 2,
    LANTERN_EXPORT_FAILED                 = 3,
} lantern_export_state_t;

typedef struct {
    uint32_t id;
    uint32_t generation_id;  /* A4: monotonic generation for late-completion safety */
    uint32_t owner_view_gen; /* A3/A4: view generation at submission */
    uint8_t  kind;
    uint8_t  state;
    uint8_t  is_capture;
    uint8_t  export_state;   /* lantern_export_state_t */
    uint8_t  result_vocab;   /* lantern_result_vocab_t */
    uint8_t  late_completed; /* 1 if completed after caller view departed */
    uint8_t  _pad[2];
    uint32_t started_ms;
    uint32_t finished_ms;
    int32_t  result_code;
    uint32_t reserved_dataset_id; /* was dataset_id, layout kept */
    uint32_t bytes_written;
    char     detail[64];
} lantern_job_t;

typedef struct {
    const char *fw_id;
    uint32_t    cntvct_hz;
    uint32_t    uptime_ms;
    uint32_t    kheap_used;
    uint32_t    kheap_total;
    uint32_t    arena_peak;
    uint32_t    reserved_dataset_count; /* was dataset_count, layout kept */
    uint32_t    active_jobs;
    uint32_t    last_commit_us;
    uint32_t    home_active_ms;
    uint32_t    home_idle_ms;
    uint32_t    reserved_audio_cb_hits; /* was audio_cb_hits, layout kept */
    uint8_t     anchor_ok;
    uint8_t     gr1_hidden;
    uint8_t     tsk4302_hooked;
    uint8_t     reserved_audio_active; /* was audio_active, layout kept */
    uint8_t     runtime_degraded;
    uint8_t     _pad[3];
} lantern_health_t;

typedef struct lantern_svc_table {
    uint16_t abi_major;      /* A1: LANTERN_SVC_ABI_MAJOR (0) */
    uint16_t abi_minor;      /* A1: LANTERN_SVC_ABI_MINOR (4) */
    uint32_t struct_size;    /* A1: sizeof(lantern_svc_table_t) */
    uint32_t runtime_caps;   /* A1: all capabilities supported by kernel */
    uint32_t granted_mask;   /* A1: capabilities granted to this module */

    uint32_t (*time_ms)(void);
    uint64_t (*cntvct)(void);
    void     (*sleep_ms)(uint32_t ms);
    void     (*log_msg)(const char *fmt, ...);
    void     (*get_health)(lantern_health_t *out);
    const lantern_settings_t *(*get_settings)(void);
    const lantern_theme_t    *(*get_theme)(void);

    /* LANTERN_SVC_DISP */
    uint8_t *(*disp_acquire)(uint32_t *out_w, uint32_t *out_h);
    void     (*disp_commit)(void);
    void     (*disp_release)(void);
    void     (*disp_clear)(uint8_t color);
    void     (*disp_fill_rect)(int x, int y, int w, int h, uint8_t color);
    void     (*disp_draw_rect)(int x, int y, int w, int h, uint8_t color);
    void     (*disp_draw_text)(int x, int y, const char *s, uint8_t fg, uint8_t bg, int scale);
    void     (*disp_draw_text_ex)(int x, int y, const char *s, uint8_t fg, uint8_t bg, int sx, int sy);

    /* LANTERN_SVC_INPUT */
    int      (*input_poll)(lantern_input_ev_t *ev_out);
    uint32_t (*input_held_mask)(void);
    void     (*input_flush)(void);

    /* Retired audio slots (strip batch C), offsets kept. */
    void     (*reserved_audio[3])(void);

    /* LANTERN_SVC_FILE_READ */
    int      (*file_read)(const char *path, void *dst, size_t max_bytes, size_t *out_bytes);
    int      (*file_read_prog)(const char *path, void *dst, size_t max_bytes, size_t *out_bytes,
                               lantern_progress_cb_t cb, void *ctx);

    /* LANTERN_SVC_FILE_WRITE */
    int      (*file_write)(const char *path, const void *src, size_t bytes, char *actual_path_out, size_t actual_path_cap);
    int      (*file_open)(const char *path, uint32_t mode, char *actual_path_out, size_t actual_path_cap);
    int      (*file_write_fd)(int fd, const void *src, size_t bytes, size_t *out_written);
    int      (*file_seek)(int fd, uint64_t offset);
    int      (*file_sync)(int fd);
    int      (*file_close)(int fd);
    int      (*file_append)(const char *path, const void *src, size_t bytes);

    /* Retired capture/dataset probe slots (strip batch D), offsets kept.
     * Live capture entry points are capture_memsnap(_field) below. */
    void     (*reserved_capture_probe[5])(void); /* was regsnap/regdiff/reg-table/timing/frame-probe */
    void     (*reserved_capture_raw_probe)(void); /* retired RAW probe slot, offsets kept */
    void     (*reserved_sd_bench[2])(void);       /* was sd_bench/sd_bench_prog */
    void     (*reserved_capture_raw[4])(void); /* retired RAW tap/fmt/record/audio-probe slots */
    void     (*reserved_dataset[4])(void);     /* was dataset count/get/find/export-diff */

    /* LANTERN_SVC_JOBS */
    uint32_t (*job_count)(void);
    bool     (*job_get)(uint32_t index, lantern_job_t *out);
    bool     (*job_find)(uint32_t job_id, lantern_job_t *out);

    /* LANTERN_SVC_SETTINGS */
    int      (*settings_apply)(const lantern_settings_t *next);
    void     (*reserved_isp_status)(void); /* was get_isp_status, offset kept */
    int      (*settings_save_sd)(void);

    /* Retired ABI 0.7 linux-dump slot (strip batch D), offset kept. */
    void     (*reserved_linux_dump)(void);

    /* LANTERN_SVC_CAPTURE, ABI 0.8 */
    int      (*capture_memsnap)(uint32_t iso_label, lantern_memsnap_result_t *out,
                                lantern_progress_cb_t cb, void *ctx);

    /* LANTERN_SVC_INPUT, ABI 0.9: raw button banks and REC button learning */
    void     (*input_raw_banks)(uint32_t out[3]);
    void     (*input_rec_learn_start)(void);
    int      (*input_rec_learn_state)(uint8_t *bank, uint32_t *mask);
    void     (*input_rec_learn_stop)(void);
    uint32_t (*input_census)(lantern_input_census_t *out, uint32_t cap);

    /* LANTERN_SVC_DISP, ABI 0.9: display commit probe and the own-GR0 experiment */
    int      (*disp_probe)(lantern_disp_probe_t *out);
    int      (*disp_own_set)(bool on);
    void     (*disp_probe_log)(void);

    /* LANTERN_SVC_DISP, ABI 0.10/0.11: stable display on plane 0x15 (variant: 0.11) */
    int      (*disp_plane_set)(bool on);
    void     (*disp_plane_status)(lantern_disp_plane_status_t *out);
    int      (*disp_plane_variant)(int v);   /* v < 0 reads it */

    /* Preserve service offsets after retiring the four Photo Style callbacks. */
    void     (*reserved_photo_style[4])(void);
    void     (*reserved_capture_raw_tap_1x1)(void); /* retired ABI 0.14 SEN pair slot */
    /* LANTERN_SVC_DISP: Studio proportional bitmap typography & pixel icons */
    int      (*disp_ui_measure)(const char *s, uint8_t font_id);
    void     (*disp_ui_text)(int x, int y, const char *s, uint8_t fg, uint8_t font_id);
    void     (*disp_ui_text_right)(int rx, int y, const char *s, uint8_t fg, uint8_t font_id);
    void     (*disp_ui_icon)(int x, int y, uint8_t icon_id, uint8_t fg);
    /* ABI 0.15. Memory snapshot labelled by any setting (FIELD=/VALUE= in the
     * manifest) for tools/memsnap_diff.py --field. field: 0 iso, 1 aperture
     * (f-number x10), 2 shutter (denominator), 3 wb (kelvin), 4 battery (%). */
    int      (*capture_memsnap_field)(uint32_t field, uint32_t value,
                                      lantern_memsnap_result_t *out,
                                      lantern_progress_cb_t cb, void *ctx);
} lantern_svc_table_t;

/* Studio proportional UI font & crisp pixel icon IDs */
#define LUI_FONT_LG     0U  /* 20px Inter SemiBold: headers & spacious menu rows */
#define LUI_FONT_SM     1U  /* 16px Inter Medium: compact rows, tabs, sub-bars, footers */
/* Live HUD display faces (Barlow Semi Condensed, lantern_hud_font.h). */
#define LUI_FONT_HUD_BIG 2U /* 40px SemiBold: exposure values, mode, panel values */
#define LUI_FONT_HUD_MID 3U /* 28px SemiBold: panel titles, tile values, EV readout */
#define LUI_FONT_HUD_SM  4U /* 20px Medium: labels, top strip, footers, status rows */
/* GPT D faces (Noto Sans, lantern_d_font.h), hud.js sizes x2/3. */
#define LUI_FONT_D37     5U /* shutter/ISO 55->37 */
#define LUI_FONT_D34     6U /* aperture 51->34 */
#define LUI_FONT_D21     7U /* mode/EV 31->21 */
#define LUI_FONT_D20     8U /* WB/storage 30->20, style 28->19 */
#define LUI_FONT_D18     9U /* AF 27->18, ISO label 26->17 */
#define LUI_FONT_D12    10U /* arc labels 18->12 */

#define LUI_ICON_PTR    0U  /* ► 6x10 active selection pointer */
#define LUI_ICON_DOT    1U  /* ● 8x8 recording status dot */
#define LUI_ICON_WARN   2U  /* ⚠ 13x12 amber warning triangle */
#define LUI_ICON_EXIT   3U  /* ↳ 14x14 door-exit icon */
#define LUI_ICON_LEFT   4U  /* ◀ 6x9 left arrow */
#define LUI_ICON_RIGHT  5U  /* ▶ 6x9 right arrow */
#define LUI_ICON_UP     6U  /* ▲ 9x6 up arrow */
#define LUI_ICON_DOWN   7U  /* ▼ 9x6 down arrow */
#define LUI_ICON_BULLET 8U  /* • 4x4 mid-dot separator */

#endif /* LANTERN_SVC_H */
