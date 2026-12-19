/*
 * RTX Analyzer - UI themes: Modern (navy, Inter + JetBrains Mono, default),
 * Turbo+ (DOS blue) and Phosphor+ (CRT green). All three share one layout;
 * a theme is a palette plus a set of font roles.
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

// Layout of the 320x170 LCD (see the Modern design canvas).
constexpr int kTabBarH = 19;     // tabs, 0..18, rule at 18
constexpr int kHeaderY = 21;     // title row, 20 px tall
constexpr int kContentY = 44;    // screen body
constexpr int kContentBottom = 146;
constexpr int kFooterY = 148;    // key hints, rule at 148
constexpr int kFooterH = 22;
constexpr uint32_t kNone = 0xFFFFFFFFU;

struct Theme {
    core::ThemeId id;
    const char* name;

    // Palette.
    uint32_t bg;         // screen
    uint32_t bar;        // tab bar, footer
    uint32_t border;     // rules, outlines
    uint32_t text;       // primary text
    uint32_t soft;       // footer labels, secondary values
    uint32_t dim;        // labels, subtitles
    uint32_t faint;      // timestamps, counters
    uint32_t muted;      // disabled
    uint32_t accent;     // selection, focus (yellow)
    uint32_t accent_fg;  // text on accent
    uint32_t field;      // cards, segment groups, inputs
    uint32_t field_hi;   // focused card
    uint32_t btn;        // stepper arrows, back button
    uint32_t key_bg;     // key caps, chips
    uint32_t key_fg;
    uint32_t link;       // cyan: inputs, RX, info
    uint32_t out;        // green: outputs, OK, running
    uint32_t in;         // cyan
    uint32_t pwm;        // pink
    uint32_t warn;       // orange
    uint32_t error;      // red / salmon
    uint32_t ok_bg;      // dark green pill
    uint32_t warn_bg;    // dark yellow banner
    uint32_t sim_bg;
    uint32_t sim_fg;
    uint32_t pad_off;    // unused header pad
    uint32_t pad_pwr;    // power pad fill
    uint32_t pad_pwr_bd; // power pad outline
    uint32_t code_bg;    // code / terminal panels
    uint32_t comment;
    // Legacy names still used by a few helpers.
    uint32_t tile;
    uint32_t power_bg;
    uint32_t power_fg;
    uint32_t bus_bg;
    uint32_t bus_fg;

    // Font roles.
    const lv_font_t* tab;      // tab labels, key caps (mono bold 11)
    const lv_font_t* title;    // screen title (sans extra bold 14)
    const lv_font_t* sub;      // subtitle, footer labels (sans semibold 12)
    const lv_font_t* label;    // form labels (sans bold 11)
    const lv_font_t* small;    // notes (sans semibold 11)
    const lv_font_t* font;     // body (sans semibold 12)
    const lv_font_t* value;    // segment / card text (sans bold 13)
    const lv_font_t* strong;   // tile names, list names (sans extra bold 14)
    const lv_font_t* big;      // hero values (sans extra bold 20)
    const lv_font_t* huge;     // battery % (sans extra bold 26)
    const lv_font_t* mono_s;   // chips (mono bold 11)
    const lv_font_t* mono;     // values (mono bold 13)
    const lv_font_t* mono_l;   // stepper values (mono bold 16)
    const lv_font_t* mono_xl;  // big addresses (mono bold 20)
    const lv_font_t* code;     // editor (mono semibold 12)
    const lv_font_t* term[3];  // terminal text S/M/L (mono semibold 11/12/14)
    const lv_font_t* term_compact;  // compact terminal (mono semibold 13)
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
