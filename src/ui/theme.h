/*
 * RTX Analyzer - UI themes: Turbo+ (DOS blue, default) and Phosphor+ (CRT green).
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "settings.h"

#include "lvgl.h"

#include <cstdint>

namespace ui {

constexpr int kScreenW = 320;
constexpr int kScreenH = 170;
constexpr int kTabH = 14;
constexpr int kFooterY = 156;
constexpr int kFooterH = 14;
constexpr uint32_t kNone = 0xFFFFFFFFU;

struct Theme {
    core::ThemeId id;
    const char* name;
    uint32_t bg;
    uint32_t text;
    uint32_t dim;        // labels
    uint32_t muted;      // hints, disabled
    uint32_t accent;     // selection background
    uint32_t accent_fg;  // text on accent
    uint32_t field;      // input / segmented button background
    uint32_t tile;       // tiles, pins
    uint32_t border;
    uint32_t bar;        // footer background
    uint32_t tab_bar;
    uint32_t tab_fg;
    uint32_t tab_active_bg;
    uint32_t tab_active_fg;
    uint32_t key_bg;
    uint32_t key_fg;
    uint32_t key_primary_bg;
    uint32_t link;
    uint32_t out;
    uint32_t in;
    uint32_t pwm;
    uint32_t warn;
    uint32_t power_bg;
    uint32_t power_fg;
    uint32_t bus_bg;
    uint32_t bus_fg;
    uint32_t code_bg;
    uint32_t comment;
    bool tab_underline;  // phosphor draws a rule under the tab bar
    const lv_font_t* font;
    const lv_font_t* small;
    const lv_font_t* big;
    int row_h;
};

void load_fonts(void* asset_manager);
void set_theme(core::ThemeId id);
const Theme& theme();

} // namespace ui

// Used by the desktop simulator frame.
namespace view {
constexpr int kScreenWidth = ui::kScreenW;
constexpr int kScreenHeight = ui::kScreenH;
} // namespace view
