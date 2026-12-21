#ifndef LANTERN_ZH_H
#define LANTERN_ZH_H
/* Shared UI language pick for modules: follows hud_lang setting.
 * AUTO defaults to Chinese for module pages (yun full-Chinese request);
 * explicit English keeps English. HUD keeps its camera-language auto. */
#include <stdbool.h>
#include "lantern_svc.h"
static inline bool lantern_ui_zh(const lantern_svc_table_t *svc)
{
    if (!svc || !svc->get_settings) return true;
    return svc->get_settings()->hud_lang != LHUD_LANG_EN;
}
static inline const char *lantern_L(const lantern_svc_table_t *svc,
                                    const char *en, const char *zh)
{
    return lantern_ui_zh(svc) ? zh : en;
}
#endif
