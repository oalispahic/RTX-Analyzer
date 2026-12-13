/*
 * RTX Analyzer - drawing helpers for the 320x170 pixel-exact layouts.
 *
 * Screens are rebuilt from scratch whenever their state changes; these
 * helpers create plain absolutely positioned LVGL objects.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "theme.h"

#include "lvgl.h"

#include <functional>
#include <string>
#include <vector>

namespace ui {

lv_obj_t* box(lv_obj_t* parent, int x, int y, int w, int h, uint32_t bg, uint32_t border = kNone, int radius = 0);
lv_obj_t* text(lv_obj_t* parent,
               int x,
               int y,
               const std::string& value,
               uint32_t color,
               const lv_font_t* font = nullptr,
               int width = 0,
               lv_text_align_t align = LV_TEXT_ALIGN_LEFT);
int text_width(const std::string& value, const lv_font_t* font = nullptr);
int line_height(const lv_font_t* font = nullptr);

// Filled label, returns its width.
int chip(lv_obj_t* parent,
         int x,
         int y,
         const std::string& value,
         uint32_t bg,
         uint32_t fg,
         const lv_font_t* font = nullptr,
         int pad = 3,
         int height = 0,
         int min_width = 0);

// Polyline in screen coordinates.
void polyline(lv_obj_t* parent, const std::vector<lv_point_precise_t>& points, uint32_t color, int width = 1);

struct Hint {
    std::string key;
    std::string label;
    bool primary{false};
};

void draw_footer(lv_obj_t* parent, const std::vector<Hint>& hints);
void draw_tab_bar(lv_obj_t* parent, const std::vector<std::string>& tabs, int active, const std::string& right);

// Colors of one cell of the EXT header strip.
struct PinStyle {
    uint32_t bg;
    uint32_t fg;
};

// Default colors for a header pin (power, bus, free GPIO).
PinStyle default_pin_style(int header_number);
void draw_pin_strip(lv_obj_t* parent, const std::function<PinStyle(int header_number)>& style);
void draw_grove(lv_obj_t* parent, bool left, const std::vector<std::pair<std::string, PinStyle>>& cells);

// Horizontal segmented control. Returns the x after the last segment.
int segments(lv_obj_t* parent,
             int x,
             int y,
             const std::vector<std::string>& options,
             int selected,
             bool focused,
             int height = 12);

// A form row model shared by the setup pages.
struct Field {
    std::string label;
    std::string value;                  // shown when there are no options
    std::vector<std::string> options;   // segmented choices
    int selected{-1};
    bool enabled{true};
    std::string note;                   // dim text after the value
    std::function<void(int)> change;    // left/right
    std::function<void()> activate;     // enter
};

// Draws visible rows of a form starting at `scroll`.
void draw_form(lv_obj_t* parent,
               int x,
               int y,
               int width,
               int label_width,
               int visible_rows,
               const std::vector<Field>& fields,
               int focus,
               int scroll,
               int row_h = 13);

int clamp_scroll(int focus, int scroll, int visible, int count);

std::string hex_byte(unsigned value);
std::string hex_bytes(const std::vector<uint8_t>& data, size_t max = 64);
bool parse_hex_bytes(const std::string& text, std::vector<uint8_t>& out, std::string& error);
std::string human_hz(uint32_t hz);

} // namespace ui
