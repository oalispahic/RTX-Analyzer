/*
 * RTX Analyzer - UI themes.
 *
 * SPDX-License-Identifier: MIT
 */

#include "theme.h"

#include "asset_manager.h"

namespace ui {
namespace {

struct Fonts {
    const lv_font_t* turbo = &lv_font_montserrat_12;
    const lv_font_t* turbo_small = &lv_font_montserrat_10;
    const lv_font_t* turbo_big = &lv_font_montserrat_14;
    const lv_font_t* phosphor = &lv_font_montserrat_10;
    const lv_font_t* phosphor_small = &lv_font_montserrat_10;
    const lv_font_t* phosphor_big = &lv_font_montserrat_14;
};

Fonts g_fonts;
Theme g_theme;

const lv_font_t* load(app::AssetManager* assets, const char* file, uint32_t size, const lv_font_t* fallback) {
    if (!assets) {
        return fallback;
    }
    lv_font_t* font = assets->load_font(file, size);
    if (!font) {
        return fallback;
    }
    // Arrows, check marks and other symbols come from the built-in font.
    font->fallback = fallback;
    return font;
}

Theme make_turbo() {
    Theme t{};
    t.id = core::ThemeId::Turbo;
    t.name = "TURBO+ blue";
    t.bg = 0x0F1F8F;
    t.text = 0xF2F2F2;
    t.dim = 0xBFEFF5;
    t.muted = 0xA8A8C0;
    t.accent = 0xFFE45C;
    t.accent_fg = 0x000000;
    t.field = 0x142699;
    t.tile = 0x1B2FB0;
    t.border = 0x2C40C0;
    t.bar = 0x0A156A;
    t.tab_bar = 0xC8C8D0;
    t.tab_fg = 0x111111;
    t.tab_active_bg = 0x0F1F8F;
    t.tab_active_fg = 0xFFE45C;
    t.key_bg = 0xE6E6EE;
    t.key_fg = 0x000000;
    t.key_primary_bg = 0xFFE45C;
    t.link = 0x5FE3F0;
    t.out = 0x7CF29A;
    t.in = 0x5FE3F0;
    t.pwm = 0xFFB3F0;
    t.warn = 0xFF9A7A;
    t.power_bg = 0x0A156A;
    t.power_fg = 0xA8A8C0;
    t.bus_bg = 0x3A3F66;
    t.bus_fg = 0xD0D0E0;
    t.code_bg = 0x0A156A;
    t.comment = 0x9AA3D6;
    t.tab_underline = false;
    t.font = g_fonts.turbo;
    t.small = g_fonts.turbo_small;
    t.big = g_fonts.turbo_big;
    t.row_h = 12;
    return t;
}

Theme make_phosphor() {
    Theme t{};
    t.id = core::ThemeId::Phosphor;
    t.name = "PHOSPHOR+ green";
    t.bg = 0x030C06;
    t.text = 0x4DFF7A;
    t.dim = 0x2BD65A;
    t.muted = 0x1F9E45;
    t.accent = 0x4DFF7A;
    t.accent_fg = 0x000000;
    t.field = 0x0A2412;
    t.tile = 0x103A1C;
    t.border = 0x156B30;
    t.bar = 0x061A0C;
    t.tab_bar = 0x030C06;
    t.tab_fg = 0x2BD65A;
    t.tab_active_bg = 0x4DFF7A;
    t.tab_active_fg = 0x000000;
    t.key_bg = 0x156B30;
    t.key_fg = 0xC8FFD6;
    t.key_primary_bg = 0x4DFF7A;
    t.link = 0xC8FFD6;
    t.out = 0xC8FFD6;
    t.in = 0x4DFF7A;
    t.pwm = 0x9CFFB8;
    t.warn = 0xFFC857;
    t.power_bg = 0x030C06;
    t.power_fg = 0x1F9E45;
    t.bus_bg = 0x0E4A20;
    t.bus_fg = 0x2BD65A;
    t.code_bg = 0x061A0C;
    t.comment = 0x1F9E45;
    t.tab_underline = true;
    t.font = g_fonts.phosphor;
    t.small = g_fonts.phosphor_small;
    t.big = g_fonts.phosphor_big;
    t.row_h = 12;
    return t;
}

} // namespace

void load_fonts(void* asset_manager) {
    auto* assets = static_cast<app::AssetManager*>(asset_manager);
    g_fonts.turbo = load(assets, "VT323-Regular.ttf", 13, &lv_font_montserrat_10);
    g_fonts.turbo_small = load(assets, "VT323-Regular.ttf", 11, &lv_font_montserrat_10);
    g_fonts.turbo_big = load(assets, "VT323-Regular.ttf", 18, &lv_font_montserrat_12);
    g_fonts.phosphor = load(assets, "ShareTechMono-Regular.ttf", 10, &lv_font_montserrat_10);
    g_fonts.phosphor_small = load(assets, "ShareTechMono-Regular.ttf", 9, &lv_font_montserrat_10);
    g_fonts.phosphor_big = load(assets, "ShareTechMono-Regular.ttf", 14, &lv_font_montserrat_12);
}

void set_theme(core::ThemeId id) {
    g_theme = id == core::ThemeId::Phosphor ? make_phosphor() : make_turbo();
}

const Theme& theme() {
    if (!g_theme.font) {
        set_theme(core::ThemeId::Turbo);
    }
    return g_theme;
}

} // namespace ui
