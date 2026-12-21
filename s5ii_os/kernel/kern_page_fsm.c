/*
 * Lumix Lightbulb OS — page state machine skeleton (kernel/kern_page_fsm.c)
 *
 * Level 1 of the playback info-layer gates (2026-12-19): eight states,
 * transition table, LBLOG record of every transition. The input layer is
 * the single owner (it alone sees PLAY / half-press / shutter / REC / DISP);
 * plane yield/reclaim will be ordered only from here, drawing layers only
 * answer "draw / don't draw + which layer". No page code votes on its own.
 *
 * Event caliber aligned with the manual (DVQP2839ZD, checked 2026-12-19):
 * - DISP cycles playback info levels, default 3 (info / detail / no-info),
 *   4 with the no-blink highlight level enabled (p.88). Whether the level
 *   is remembered across sessions is undocumented, so entering playback
 *   starts unknown and yields until calibrated; presses are counted but
 *   the phase stays unknown, so counting alone never claims no-info.
 * - Zoom and thumbnails share the control dial (pp.473-477): right steps
 *   zoom 2x/4x/8x/16x, left steps back down and on into thumbnails
 *   12/30/calendar, right steps back out. Front/rear dials flip images,
 *   including while zoomed; they never zoom or exit zoom.
 * - Multi-select delete: DISP executes the delete (pp.480-481); where the
 *   confirm screen returns to is undocumented, so it yields (inferred).
 * Still inferred (undocumented, default yield, LBLOG marks infer=1):
 * DISP level memory, PLAY switching card slot instead of exiting on dual
 * card (p.462), delete-confirm destination, REC during playback.
 * Unknown events never lose the current state.
 *
 * Skeleton only: no real values wired, no drawing yet.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "lantern_internal.h"

static uint8_t g_state = LPAGE_SHOOTING;
static uint8_t g_disp_level = LPAGE_DISP_UNKNOWN;
static uint8_t g_disp_cycle = 3;      /* 3 default, 4 with highlight */
static uint8_t g_zoom_level;          /* 0=off, 1..4 = 2x/4x/8x/16x */
static uint8_t g_thumb_level;         /* 0=off, 1..3 = 12/30/calendar */

static const char *const k_state_names[LPAGE_COUNT] = {
    "shooting", "dropdown", "stock-menu",
    "pb-noinfo", "pb-stock-info", "pb-zoom", "pb-thumb", "pb-delete",
};
static const char *const k_event_names[LPAGE_EV_COUNT] = {
    "pulldown-open", "pulldown-close", "menu", "menu-close", "play",
    "disp", "shutter-half", "rec", "ctrl-dial-right", "ctrl-dial-left",
    "flip-next", "flip-prev", "select", "delete", "confirm", "cancel",
    "uncertain",
};

const char *kern_page_fsm_state_name(uint8_t state)
{
    return state < LPAGE_COUNT ? k_state_names[state] : "?";
}

const char *kern_page_fsm_event_name(uint8_t ev)
{
    return ev < LPAGE_EV_COUNT ? k_event_names[ev] : "?";
}

uint8_t kern_page_fsm_state(void) { return g_state; }
uint8_t kern_page_fsm_disp_level(void) { return g_disp_level; }
uint8_t kern_page_fsm_zoom_level(void) { return g_zoom_level; }
uint8_t kern_page_fsm_thumb_level(void) { return g_thumb_level; }

void kern_page_fsm_reset(void)
{
    g_state = LPAGE_SHOOTING;
    g_disp_level = LPAGE_DISP_UNKNOWN;
    g_zoom_level = 0;
    g_thumb_level = 0;
}

void kern_page_fsm_set_disp_cycle(uint8_t steps)
{
    if (steps == 3 || steps == 4) g_disp_cycle = steps;
}

/* Anchor the DISP phase to a known screen (real-device calibration).
 * Only then may the no-info level become the self-draw stage. */
void kern_page_fsm_calibrate_disp(uint8_t level)
{
    if (level < g_disp_cycle) g_disp_level = level;
}

/* Draw decision for the self-drawn layer: shooting / dropdown / playback
 * no-info level are our stage; stock menu and the other playback sub-states
 * always yield. */
bool kern_page_fsm_self_draw(void)
{
    return g_state == LPAGE_SHOOTING || g_state == LPAGE_DROPDOWN ||
           g_state == LPAGE_PB_NOINFO;
}

static bool is_playback(uint8_t s)
{
    return s >= LPAGE_PB_NOINFO && s < LPAGE_COUNT;
}

/* Base playback state for the current DISP level: self-draw only on the
 * calibrated no-info level, yield on info/detail/highlight/unknown. */
static uint8_t pb_base(void)
{
    return g_disp_level == LPAGE_DISP_NOINFO ? LPAGE_PB_NOINFO
                                              : LPAGE_PB_STOCK_INFO;
}

static uint8_t enter_playback(void)
{
    g_disp_level = LPAGE_DISP_UNKNOWN;  /* memory undocumented: yield */
    g_zoom_level = 0;
    g_thumb_level = 0;
    return LPAGE_PB_STOCK_INFO;
}

static uint8_t exit_playback(void)
{
    g_disp_level = LPAGE_DISP_UNKNOWN;
    g_zoom_level = 0;
    g_thumb_level = 0;
    return LPAGE_SHOOTING;
}

/* Transition table: returns the next state, or the current state when the
 * event does not apply here (unknown events never lose state).
 * *inferred marks undocumented behaviour modelled as default yield. */
static uint8_t next_state(uint8_t s, uint8_t ev, bool *inferred)
{
    *inferred = false;
    if (ev >= LPAGE_EV_COUNT) return s;             /* unknown: keep */
    if (ev == LPAGE_EV_UNCERTAIN) {
        *inferred = true;
        return is_playback(s) ? LPAGE_PB_STOCK_INFO : s;  /* default yield */
    }
    switch (s) {
    case LPAGE_SHOOTING:
        if (ev == LPAGE_EV_PULLDOWN_OPEN) return LPAGE_DROPDOWN;
        if (ev == LPAGE_EV_MENU) return LPAGE_STOCK_MENU;
        if (ev == LPAGE_EV_PLAY) { *inferred = true; return enter_playback(); }
        return s;
    case LPAGE_DROPDOWN:
        if (ev == LPAGE_EV_PULLDOWN_CLOSE || ev == LPAGE_EV_SHUTTER_HALF ||
            ev == LPAGE_EV_REC) return LPAGE_SHOOTING;
        if (ev == LPAGE_EV_MENU) return LPAGE_STOCK_MENU;
        if (ev == LPAGE_EV_PLAY) { *inferred = true; return enter_playback(); }
        return s;
    case LPAGE_STOCK_MENU:
        if (ev == LPAGE_EV_MENU_CLOSE || ev == LPAGE_EV_SHUTTER_HALF)
            return LPAGE_SHOOTING;
        if (ev == LPAGE_EV_PLAY) { *inferred = true; return enter_playback(); }
        return s;
    default:
        if (!is_playback(s)) return LPAGE_SHOOTING;  /* corrupt: safe state */
        break;
    }
    /* Playback states. */
    if (ev == LPAGE_EV_SHUTTER_HALF) return exit_playback();
    if (ev == LPAGE_EV_PLAY) {
        /* Dual card: PLAY may switch slot instead of exiting (inferred).
         * Default yield: stay in playback on the stock-info level. */
        *inferred = true;
        g_zoom_level = 0;
        g_thumb_level = 0;
        return LPAGE_PB_STOCK_INFO;
    }
    if (ev == LPAGE_EV_REC) {
        /* REC during playback undocumented: yield, keep delete confirm. */
        *inferred = true;
        return s == LPAGE_PB_DELETE ? s : LPAGE_PB_STOCK_INFO;
    }
    if (s == LPAGE_PB_DELETE) {
        /* DISP executes multi-select delete; confirm/cancel destination
         * undocumented: all yield to stock info (inferred). */
        if (ev == LPAGE_EV_DISP || ev == LPAGE_EV_CONFIRM ||
            ev == LPAGE_EV_CANCEL) {
            *inferred = true;
            return LPAGE_PB_STOCK_INFO;
        }
        return s;
    }
    if (ev == LPAGE_EV_DELETE) return LPAGE_PB_DELETE;
    if (ev == LPAGE_EV_FLIP_NEXT || ev == LPAGE_EV_FLIP_PREV)
        return s;   /* front/rear dials flip images, even zoomed */
    if (ev == LPAGE_EV_CTRL_DIAL_RIGHT) {
        if (s == LPAGE_PB_THUMB) {
            if (--g_thumb_level == 0) return pb_base();
            return s;
        }
        if (g_zoom_level < 4) g_zoom_level++;
        return LPAGE_PB_ZOOM;
    }
    if (ev == LPAGE_EV_CTRL_DIAL_LEFT) {
        if (s == LPAGE_PB_ZOOM) {
            if (--g_zoom_level == 0) return pb_base();
            return s;
        }
        if (g_thumb_level < 3) g_thumb_level++;
        return LPAGE_PB_THUMB;
    }
    if (s == LPAGE_PB_THUMB && ev == LPAGE_EV_SELECT) {
        g_thumb_level = 0;
        return pb_base();
    }
    if (ev == LPAGE_EV_DISP && (s == LPAGE_PB_NOINFO ||
                                s == LPAGE_PB_STOCK_INFO)) {
        if (g_disp_level == LPAGE_DISP_UNKNOWN) {
            /* Counted, but phase unknown until calibrated: keep yielding. */
            *inferred = true;
            return LPAGE_PB_STOCK_INFO;
        }
        g_disp_level = (uint8_t)((g_disp_level + 1) % g_disp_cycle);
        return pb_base();
    }
    return s;
}

uint8_t kern_page_fsm_event(uint8_t ev)
{
    uint8_t from = g_state;
    bool inferred;
    uint8_t to = next_state(from, ev, &inferred);
    if (to != from || inferred) {
        g_state = to;
        lantern_log_printf("PAGEFSM from=%s to=%s ev=%s draw=%u infer=%u "
                           "disp=%u zoom=%u thumb=%u\n",
                           kern_page_fsm_state_name(from),
                           kern_page_fsm_state_name(to),
                           kern_page_fsm_event_name(ev),
                           kern_page_fsm_self_draw() ? 1U : 0U,
                           inferred ? 1U : 0U,
                           (unsigned)g_disp_level,
                           (unsigned)g_zoom_level,
                           (unsigned)g_thumb_level);
    }
    return g_state;
}
