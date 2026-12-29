/* SPDX-License-Identifier: GPL-3.0-only */

/* Clicker Modes. Settings > Clicker cycles Off, Speaker, Headphones and Both
 * instead of Off and On. Apple's click engine already routes all four values
 * of its Clicker preference; only the Settings row offers two of them, and its
 * labels for Speaker and Headphones are swapped.
 *
 * Adapted from the core's payload/clicker.c (565dfe0, d48e7c4, c997a51) by
 * Alex Ball (alexballvideos-netizen) and lgreitis. */

#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_system.h"
#include "rv_ui.h"

static rv_extension_handle self;

/* The values of RV_STOCK_SETTING_CLICKER. */
enum { OFF, SPEAKER, HEADPHONES, BOTH };

static uint32_t on_action(uint32_t controller, uint32_t name, uint32_t argument,
                          const void *next)
{
    int32_t value;
    if (!name || strcmp((const char *)name, "ToggleSetting_Clicker") ||
        rv_stock_setting_get(RV_STOCK_SETTING_CLICKER, &value) != RV_OK)
        return rv_hook_next(next, controller, name, argument, 0, 0, 0);
    if (argument == ActionSupportQuery)
        return 1;
    /* The set notifies the row, the description and the picture. */
    rv_stock_setting_set(self, RV_STOCK_SETTING_CLICKER,
                         value == BOTH ? OFF : value + 1);
    return 1;
}

static uint32_t on_property(uint32_t model, uint32_t type, uint32_t property,
                            uint32_t out, const void *next)
{
    int image = property == SettingsProperty_ClickerImage && type == Resource_BMap;
    int row = property == SettingsProperty_ClickerValue;
    int32_t value;
    if ((!image && !((row || property == SettingsProperty_ClickerDescription) &&
                     type == Property_String)) ||
        rv_stock_setting_get(RV_STOCK_SETTING_CLICKER, &value) != RV_OK)
        return rv_hook_next(next, model, type, property, out, 0, 0);
    void *service = UI_GetResourceService();
    if (image) {
        /* Apple's picks the picture by the speaker bit alone. */
        *(uintptr_t *)out =
            (uintptr_t)rv_stock_bitmap(value == OFF ? RES_Settings_ClickerOff_Image
                                                    : RES_Settings_ClickerOn_Image);
        return 1;
    }
    uint32_t id;
    switch (value) {
    case OFF:
        id = row ? RES_Settings_Off_String : RES_Settings_ClickerOff_Description;
        break;
    case SPEAKER:
        id =
            row ? RES_Settings_Speaker_String : RES_Settings_ClickerSpeaker_Description;
        break;
    case HEADPHONES:
        id = row ? RES_Settings_Headphones_String
                 : RES_Settings_ClickerHeadphones_Description;
        break;
    default:
        id = row ? RES_Settings_Both_String : RES_Settings_ClickerBoth_Description;
        break;
    }
    *(uintptr_t *)out = (uintptr_t)ResourceService_GetString(service, id);
    return 1;
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_Settings_Action_slot, on_action),
    RV_HOOK_FILTER(RV_SITE_Settings_Property_slot, on_property),
};

RV_DESCRIPTOR(extension, RV_HOOKS(hooks));

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &extension;
}
