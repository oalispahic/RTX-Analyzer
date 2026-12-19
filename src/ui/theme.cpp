/*
 * RTX Analyzer - UI themes.
 *
 * SPDX-License-Identifier: MIT
 */

#include "theme.h"

#include "asset_manager.h"

namespace ui {
namespace {

struct FontSet {
    const lv_font_t* tab = &lv_font_montserrat_10;
    const lv_font_t* title = &lv_font_montserrat_14;
    const lv_font_t* sub = &lv_font_montserrat_12;
    const lv_font_t* label = &lv_font_montserrat_10;
    const lv_font_t* small = &lv_font_montserrat_10;
    const lv_font_t* font = &lv_font_montserrat_12;
    const lv_font_t* value = &lv_font_montserrat_12;
    const lv_font_t* strong = &lv_font_montserrat_14;
    const lv_font_t* big = &lv_font_montserrat_20;
    const lv_font_t* huge = &lv_font_montserrat_24;
    const lv_font_t* mono_s = &lv_font_montserrat_10;
    const lv_font_t* mono = &lv_font_montserrat_12;
    const lv_font_t* mono_l = &lv_font_montserrat_16;
    const lv_font_t* mono_xl = &lv_font_montserrat_20;
    const lv_font_t* code = &lv_font_montserrat_12;
    const lv_font_t* term[3] = {&lv_font_montserrat_10, &lv_font_montserrat_12, &lv_font_montserrat_14};
    const lv_font_t* term_compact = &lv_font_montserrat_12;
};

FontSet g_modern;
FontSet g_turbo;
FontSet g_phosphor;
Theme g_theme;
bool g_have_theme = false;

const lv_font_t* builtin(uint32_t size) {
    if (size <= 10) return &lv_font_montserrat_10;
    if (size <= 12) return &lv_font_montserrat_12;
    if (size <= 14) return &lv_font_montserrat_14;
    if (size <= 16) return &lv_font_montserrat_16;
    if (size <= 18) return &lv_font_montserrat_18;
    if (size <= 20) return &lv_font_montserrat_20;
    if (size <= 24) return &lv_font_montserrat_24;
    return &lv_font_montserrat_28;
}

class Loader {
public:
    explicit Loader(app::AssetManager* assets) : assets_(assets) {}

    // Loads `file` at `size`; missing glyphs fall back to `fallback`, then
    // to the built-in Montserrat (which carries the LV_SYMBOL icons).
    const lv_font_t* get(const char* file, uint32_t size, const lv_font_t* fallback = nullptr) {
        const lv_font_t* last = builtin(size);
        if (!assets_) {
            return fallback ? fallback : last;
        }
        lv_font_t* font = assets_->load_font(file, size);
        if (!font) {
            return fallback ? fallback : last;
        }
        font->fallback = fallback ? fallback : last;
        return font;
    }

private:
    app::AssetManager* assets_;
};

void fill_modern(Loader& l, FontSet& f) {
    auto inter_sb = [&](uint32_t s) { return l.get("Inter-SemiBold.ttf", s); };
    auto inter_b = [&](uint32_t s) { return l.get("Inter-Bold.ttf", s); };
    auto inter_xb = [&](uint32_t s) { return l.get("Inter-ExtraBold.ttf", s); };
    auto mono_b = [&](uint32_t s) { return l.get("JetBrainsMono-Bold.ttf", s, inter_b(s)); };
    auto mono_sb = [&](uint32_t s) { return l.get("JetBrainsMono-SemiBold.ttf", s, inter_sb(s)); };
    f.tab = mono_b(11);
    f.title = inter_xb(14);
    f.sub = inter_sb(12);
    f.label = inter_b(11);
    f.small = inter_sb(11);
    f.font = inter_sb(12);
    f.value = inter_b(13);
    f.strong = inter_xb(14);
    f.big = inter_xb(20);
    f.huge = inter_xb(26);
    f.mono_s = mono_b(11);
    f.mono = mono_b(13);
    f.mono_l = mono_b(16);
    f.mono_xl = mono_b(20);
    f.code = mono_sb(12);
    f.term[0] = mono_sb(11);
    f.term[1] = mono_sb(12);
    f.term[2] = mono_sb(14);
    f.term_compact = mono_sb(13);
}

// The retro themes use one pixel-style face for every role.
void fill_single(Loader& l, FontSet& f, const char* file, int scale_num, int scale_den, const FontSet& modern) {
    auto at = [&](uint32_t s) {
        const uint32_t px = static_cast<uint32_t>((static_cast<int>(s) * scale_num + scale_den / 2) / scale_den);
        // Symbols (arrows, check marks) come from the Modern sans when the face lacks them.
        return l.get(file, px, l.get("Inter-Bold.ttf", s));
    };
    (void)modern;
    f.tab = at(11);
    f.title = at(14);
    f.sub = at(12);
    f.label = at(11);
    f.small = at(11);
    f.font = at(12);
    f.value = at(13);
    f.strong = at(14);
    f.big = at(20);
    f.huge = at(26);
    f.mono_s = at(11);
    f.mono = at(13);
    f.mono_l = at(16);
    f.mono_xl = at(20);
    f.code = at(12);
    f.term[0] = at(11);
    f.term[1] = at(12);
    f.term[2] = at(14);
    f.term_compact = at(13);
}

void apply_fonts(Theme& t, const FontSet& f) {
    t.tab = f.tab;
    t.title = f.title;
    t.sub = f.sub;
    t.label = f.label;
    t.small = f.small;
    t.font = f.font;
    t.value = f.value;
    t.strong = f.strong;
    t.big = f.big;
    t.huge = f.huge;
    t.mono_s = f.mono_s;
    t.mono = f.mono;
    t.mono_l = f.mono_l;
    t.mono_xl = f.mono_xl;
    t.code = f.code;
    t.term[0] = f.term[0];
    t.term[1] = f.term[1];
    t.term[2] = f.term[2];
    t.term_compact = f.term_compact;
}

Theme make_modern() {
    Theme t{};
    t.id = core::ThemeId::Modern;
    t.name = "Modern";
    t.bg = 0x0D1330;
    t.bar = 0x0A0F28;
    t.border = 0x2E3A75;
    t.text = 0xF4F6FF;
    t.soft = 0xC9D0F0;
    t.dim = 0xA9B3DA;
    t.faint = 0x8F98D0;
    t.muted = 0x6C76A8;
    t.accent = 0xFFD84D;
    t.accent_fg = 0x111111;
    t.field = 0x18214A;
    t.field_hi = 0x1E2858;
    t.btn = 0x222D60;
    t.key_bg = 0x2E3A75;
    t.key_fg = 0xF4F6FF;
    t.link = 0x5CE1F0;
    t.out = 0x6EE7A0;
    t.in = 0x5CE1F0;
    t.pwm = 0xFF9BE6;
    t.warn = 0xFFB86B;
    t.error = 0xFF8A80;
    t.ok_bg = 0x1C3D2C;
    t.warn_bg = 0x3A3416;
    t.sim_bg = 0x3B2A63;
    t.sim_fg = 0xE2C6FF;
    t.pad_off = 0x2A3468;
    t.pad_pwr = 0x151C42;
    t.pad_pwr_bd = 0x3A4680;
    t.code_bg = 0x111A3E;
    t.comment = 0x8F98D0;
    apply_fonts(t, g_modern);
    return t;
}

Theme make_turbo() {
    Theme t{};
    t.id = core::ThemeId::Turbo;
    t.name = "Turbo+";
    t.bg = 0x0F1F8F;
    t.bar = 0x0A156A;
    t.border = 0x2C40C0;
    t.text = 0xE9ECF8;
    t.soft = 0xD8DCF0;
    t.dim = 0xBFEFF5;
    t.faint = 0xA8A8C0;
    t.muted = 0x8A8FC0;
    t.accent = 0xFFE45C;
    t.accent_fg = 0x000000;
    t.field = 0x142699;
    t.field_hi = 0x1B2FB0;
    t.btn = 0x1B2FB0;
    t.key_bg = 0xE6E6EE;
    t.key_fg = 0x000000;
    t.link = 0x5FE3F0;
    t.out = 0x7CF29A;
    t.in = 0x5FE3F0;
    t.pwm = 0xFFB3F0;
    t.warn = 0xFF9A7A;
    t.error = 0xFF8A80;
    t.ok_bg = 0x14603A;
    t.warn_bg = 0x4A4420;
    t.sim_bg = 0x5A2C8A;
    t.sim_fg = 0xF0D8FF;
    t.pad_off = 0x2C40C0;
    t.pad_pwr = 0x0A156A;
    t.pad_pwr_bd = 0x5A6AD0;
    t.code_bg = 0x0A156A;
    t.comment = 0x9AA3D6;
    apply_fonts(t, g_turbo);
    return t;
}

Theme make_phosphor() {
    Theme t{};
    t.id = core::ThemeId::Phosphor;
    t.name = "Phosphor+";
    t.bg = 0x030C06;
    t.bar = 0x061A0C;
    t.border = 0x156B30;
    t.text = 0x7DFF9E;
    t.soft = 0x5FE884;
    t.dim = 0x2BD65A;
    t.faint = 0x22A84A;
    t.muted = 0x1F7E3A;
    t.accent = 0x4DFF7A;
    t.accent_fg = 0x000000;
    t.field = 0x0A2412;
    t.field_hi = 0x103A1C;
    t.btn = 0x103A1C;
    t.key_bg = 0x156B30;
    t.key_fg = 0xC8FFD6;
    t.link = 0xC8FFD6;
    t.out = 0xC8FFD6;
    t.in = 0x9CFFB8;
    t.pwm = 0x9CFFB8;
    t.warn = 0xFFC857;
    t.error = 0xFF8A6A;
    t.ok_bg = 0x0E4A20;
    t.warn_bg = 0x2E2A08;
    t.sim_bg = 0x0E4A20;
    t.sim_fg = 0xC8FFD6;
    t.pad_off = 0x103A1C;
    t.pad_pwr = 0x030C06;
    t.pad_pwr_bd = 0x1F7E3A;
    t.code_bg = 0x061A0C;
    t.comment = 0x1F9E45;
    apply_fonts(t, g_phosphor);
    return t;
}

void finish(Theme& t) {
    t.tile = t.field;
    t.power_bg = t.pad_pwr;
    t.power_fg = t.dim;
    t.bus_bg = t.field_hi;
    t.bus_fg = t.dim;
}

} // namespace

void load_fonts(void* asset_manager) {
    auto* assets = static_cast<app::AssetManager*>(asset_manager);
    Loader loader(assets);
    fill_modern(loader, g_modern);
    // VT323 is a tall, narrow pixel face: 4/3 of the Modern size reads alike.
    fill_single(loader, g_turbo, "VT323-Regular.ttf", 4, 3, g_modern);
    fill_single(loader, g_phosphor, "ShareTechMono-Regular.ttf", 1, 1, g_modern);
    g_have_theme = false;
}

void set_theme(core::ThemeId id) {
    switch (id) {
        case core::ThemeId::Turbo: g_theme = make_turbo(); break;
        case core::ThemeId::Phosphor: g_theme = make_phosphor(); break;
        case core::ThemeId::Modern: g_theme = make_modern(); break;
    }
    finish(g_theme);
    g_have_theme = true;
}

const Theme& theme() {
    if (!g_have_theme) {
        set_theme(core::ThemeId::Modern);
    }
    return g_theme;
}

} // namespace ui
