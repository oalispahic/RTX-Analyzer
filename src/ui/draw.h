/*
 * RTX Analyzer - drawing helpers for the 320x170 pixel-exact layouts.
 *
 * Screens are rebuilt from scratch whenever their state changes; these
 * helpers create plain absolutely positioned LVGL objects in the Modern
 * style: rounded cards, segmented pills, steppers and key caps.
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

// ------------------------------------------------------------- primitives
lv_obj_t* box(lv_obj_t* parent, int x, int y, int w, int h, uint32_t bg, uint32_t border = kNone, int radius = 0,
              int border_width = 1);
lv_obj_t* text(lv_obj_t* parent,
               int x,
               int y,
               const std::string& value,
               uint32_t color,
               const lv_font_t* font = nullptr,
               int width = 0,
               lv_text_align_t align = LV_TEXT_ALIGN_LEFT);
// Text vertically centred in a row of height h; returns the label.
lv_obj_t* text_mid(lv_obj_t* parent,
                   int x,
                   int y,
                   int h,
                   const std::string& value,
                   uint32_t color,
                   const lv_font_t* font = nullptr,
                   int width = 0,
                   lv_text_align_t align = LV_TEXT_ALIGN_LEFT);
// Text clipped with an ellipsis.
lv_obj_t* text_dots(lv_obj_t* parent, int x, int y, const std::string& value, uint32_t color, const lv_font_t* font,
                    int width);
int text_width(const std::string& value, const lv_font_t* font = nullptr);
int line_height(const lv_font_t* font = nullptr);

// Filled rounded label, returns its width.
int chip(lv_obj_t* parent,
         int x,
         int y,
         const std::string& value,
         uint32_t bg,
         uint32_t fg,
         const lv_font_t* font = nullptr,
         int pad = 4,
         int height = 14,
         int min_width = 0,
         int radius = 3);

// Polyline in screen coordinates.
void polyline(lv_obj_t* parent, const std::vector<lv_point_precise_t>& points, uint32_t color, int width = 1);
// Square wave from x0 over w px between y_hi and y_lo.
std::vector<lv_point_precise_t> square_wave(int x0, int w, int y_hi, int y_lo, int period, int duty_pct,
                                            bool start_high = true);

// ---------------------------------------------------------------- widgets
// Key cap: 14 px tall mono label. Returns its width.
int key_cap(lv_obj_t* parent, int x, int y, const std::string& key, bool primary);
// Segmented pill group. Returns the x after the group.
int segments(lv_obj_t* parent,
             int x,
             int y,
             const std::vector<std::string>& options,
             int selected,
             bool focused,
             int height = 22,
             const lv_font_t* font = nullptr,
             int pad = 7);
int segments_width(const std::vector<std::string>& options, const lv_font_t* font = nullptr, int pad = 7);
// ‹ value › stepper. Returns the x after it.
int stepper(lv_obj_t* parent,
            int x,
            int y,
            const std::string& value,
            bool focused,
            int height = 22,
            int value_width = 0,
            const lv_font_t* font = nullptr,
            uint32_t color = kNone);
// Arrow button (‹ or ›) of the stepper.
void arrow_button(lv_obj_t* parent, int x, int y, int w, int h, bool left, bool focused);
// On/off switch, 28x15.
void toggle(lv_obj_t* parent, int x, int y, bool on);
// Rounded button; primary = yellow, danger = red.
enum class ButtonKind { Primary, Secondary, Danger, Good };
int button(lv_obj_t* parent, int x, int y, int w, int h, const std::string& label, ButtonKind kind,
           const lv_font_t* font = nullptr);
// List card with optional focus ring. Returns the card.
lv_obj_t* card(lv_obj_t* parent, int x, int y, int w, int h, bool focused, int radius = 6);
// Vertical scroll bar with ▲ ▼ ends (10 px wide).
void scroll_bar(lv_obj_t* parent, int x, int y, int h, int first, int visible, int count);
// Thin scroll indicator (3 px wide) for terminals.
void scroll_thumb(lv_obj_t* parent, int x, int y, int h, int first, int visible, int count);
// Uppercase form label.
void form_label(lv_obj_t* parent, int x, int y, int h, const std::string& label, bool focused, int width = 0);

// ------------------------------------------------------------------ chrome
struct Hint {
    std::string key;
    std::string label;
    bool primary{false};
};

void draw_footer(lv_obj_t* parent, const std::vector<Hint>& hints, int y = kFooterY);
void draw_tab_bar(lv_obj_t* parent, const std::vector<std::string>& tabs, int active);
// Header row: title, subtitle, SIM badge, TAB key and the pad map.
// pad(header_number) returns a fill colour or kNone for the default look.
void draw_header(lv_obj_t* parent,
                 const std::string& title,
                 const std::string& subtitle,
                 uint32_t subtitle_color,
                 bool simulate,
                 const std::function<uint32_t(int)>& pad);
void draw_pad_map(lv_obj_t* parent, int x, int y, const std::function<uint32_t(int)>& pad);

// --------------------------------------------------------------------- forms
struct Field {
    std::string label;
    std::string value;                  // shown when there are no options
    std::vector<std::string> options;   // segmented choices
    int selected{-1};
    bool enabled{true};
    std::string note;                   // dim text after the value
    std::function<void(int)> change;    // left/right
    std::function<void()> activate;     // enter
    bool primary{false};                // draw an activate-only row as a yellow button
    bool is_switch{false};              // options {"ON","OFF"} drawn as a toggle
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
               int row_h = 25);

int clamp_scroll(int focus, int scroll, int visible, int count);

std::string hex_byte(unsigned value);
std::string hex_bytes(const std::vector<uint8_t>& data, size_t max = 64);
bool parse_hex_bytes(const std::string& text, std::vector<uint8_t>& out, std::string& error);
std::string human_hz(uint32_t hz);
std::string upper(std::string s);

} // namespace ui
