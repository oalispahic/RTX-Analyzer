/*
 * RTX Analyzer - drawing helpers.
 *
 * SPDX-License-Identifier: MIT
 */

#include "draw.h"

#include "board.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <memory>

namespace ui {

namespace {

lv_obj_t* plain(lv_obj_t* parent) {
    lv_obj_t* obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

// Header pins in display order, front view: even row (14..2) over odd row (13..1).
constexpr int kPadOrder[14] = {14, 12, 10, 8, 6, 4, 2, 13, 11, 9, 7, 5, 3, 1};  // front view, see hw::ext_header_display_order

bool is_power_pin(int number) {
    const auto& pin = hw::ext_header()[static_cast<size_t>(number - 1)];
    return pin.kind != hw::PinKind::Gpio;
}

void house_icon(lv_obj_t* parent, int x, int y, uint32_t color) {
    // 11x11 outline house from the design's SVG.
    polyline(parent, {{x + 1.5f, y + 5.6f}, {x + 5.5f, y + 1.8f}, {x + 9.5f, y + 5.6f}}, color, 2);
    polyline(parent, {{x + 2.8f, y + 4.5f}, {x + 2.8f, y + 9.4f}, {x + 8.2f, y + 9.4f}, {x + 8.2f, y + 4.5f}}, color,
             2);
}

} // namespace

std::string upper(std::string s) {
    for (auto& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

lv_obj_t* box(lv_obj_t* parent, int x, int y, int w, int h, uint32_t bg, uint32_t border, int radius,
              int border_width) {
    lv_obj_t* obj = plain(parent);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    if (bg != kNone) {
        lv_obj_set_style_bg_color(obj, lv_color_hex(bg), 0);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    }
    if (border != kNone) {
        lv_obj_set_style_border_color(obj, lv_color_hex(border), 0);
        lv_obj_set_style_border_width(obj, border_width, 0);
        lv_obj_set_style_border_opa(obj, LV_OPA_COVER, 0);
    }
    if (radius) {
        lv_obj_set_style_radius(obj, radius, 0);
    }
    return obj;
}

lv_obj_t* text(lv_obj_t* parent,
               int x,
               int y,
               const std::string& value,
               uint32_t color,
               const lv_font_t* font,
               int width,
               lv_text_align_t align) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_remove_style_all(label);
    lv_obj_set_style_text_font(label, font ? font : theme().font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_line_space(label, 0, 0);
    lv_label_set_text(label, value.c_str());
    if (width > 0) {
        lv_obj_set_width(label, width);
        lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_CLIP);
        lv_obj_set_style_text_align(label, align, 0);
    }
    lv_obj_set_pos(label, x, y);
    return label;
}

lv_obj_t* text_mid(lv_obj_t* parent,
                   int x,
                   int y,
                   int h,
                   const std::string& value,
                   uint32_t color,
                   const lv_font_t* font,
                   int width,
                   lv_text_align_t align) {
    const lv_font_t* f = font ? font : theme().font;
    lv_obj_t* label = text(parent, x, y + (h - line_height(f)) / 2, value, color, f, width, align);
    if (width > 0 && value.find('\n') == std::string::npos) {
        lv_obj_set_height(label, line_height(f));  // one line, clipped
    }
    return label;
}

lv_obj_t* text_dots(lv_obj_t* parent, int x, int y, const std::string& value, uint32_t color, const lv_font_t* font,
                    int width) {
    lv_obj_t* label = text(parent, x, y, value, color, font, 0);
    if (width > 0 && text_width(value, font) > width) {
        lv_obj_set_width(label, width);
        lv_obj_set_height(label, line_height(font ? font : theme().font));
        lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    }
    return label;
}

int text_width(const std::string& value, const lv_font_t* font) {
    const lv_font_t* f = font ? font : theme().font;
    lv_point_t size{};
    lv_text_get_size(&size, value.c_str(), f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

int line_height(const lv_font_t* font) {
    return lv_font_get_line_height(font ? font : theme().font);
}

int chip(lv_obj_t* parent,
         int x,
         int y,
         const std::string& value,
         uint32_t bg,
         uint32_t fg,
         const lv_font_t* font,
         int pad,
         int height,
         int min_width,
         int radius) {
    const lv_font_t* f = font ? font : theme().mono_s;
    const int h = height > 0 ? height : line_height(f);
    const int w = std::max(text_width(value, f) + pad * 2, min_width);
    box(parent, x, y, w, h, bg, kNone, radius);
    text(parent, x, y + (h - line_height(f)) / 2, value, fg, f, w, LV_TEXT_ALIGN_CENTER);
    return w;
}

void polyline(lv_obj_t* parent, const std::vector<lv_point_precise_t>& points, uint32_t color, int width) {
    if (points.size() < 2) {
        return;
    }
    // The point array must outlive the line object: keep it in user data and
    // free it when the object is deleted.
    auto* stored = new std::vector<lv_point_precise_t>(points);
    lv_obj_t* line = lv_line_create(parent);
    lv_obj_remove_style_all(line);
    lv_line_set_points(line, stored->data(), static_cast<uint32_t>(stored->size()));
    lv_obj_set_style_line_color(line, lv_color_hex(color), 0);
    lv_obj_set_style_line_width(line, width, 0);
    lv_obj_set_style_line_rounded(line, false, 0);
    lv_obj_set_pos(line, 0, 0);
    lv_obj_add_event_cb(
        line,
        [](lv_event_t* event) {
            delete static_cast<std::vector<lv_point_precise_t>*>(lv_event_get_user_data(event));
        },
        LV_EVENT_DELETE,
        stored);
}

std::vector<lv_point_precise_t> square_wave(int x0, int w, int hi, int lo, int period, int duty_pct, bool start_high) {
    std::vector<lv_point_precise_t> pts;
    int x = 0;
    const int a = start_high ? hi : lo;
    const int b = start_high ? lo : hi;
    period = std::max(period, 2);
    pts.push_back({static_cast<float>(x0), static_cast<float>(b)});
    while (x < w) {
        const int on = std::min(x + period * duty_pct / 100, w);
        pts.push_back({static_cast<float>(x0 + x), static_cast<float>(b)});
        pts.push_back({static_cast<float>(x0 + x), static_cast<float>(a)});
        pts.push_back({static_cast<float>(x0 + on), static_cast<float>(a)});
        pts.push_back({static_cast<float>(x0 + on), static_cast<float>(b)});
        x += period;
        pts.push_back({static_cast<float>(x0 + std::min(x, w)), static_cast<float>(b)});
    }
    return pts;
}

// ----------------------------------------------------------------- widgets
int key_cap(lv_obj_t* parent, int x, int y, const std::string& key, bool primary) {
    const auto& t = theme();
    return chip(parent, x, y, key, primary ? t.accent : t.key_bg, primary ? t.accent_fg : t.key_fg, t.tab, 4, 14, 0, 3);
}

int segments_width(const std::vector<std::string>& options, const lv_font_t* font, int pad) {
    const lv_font_t* f = font ? font : theme().value;
    int w = 4;
    for (const auto& o : options) {
        w += text_width(o, f) + pad * 2 + 2;
    }
    return w - 2;
}

int segments(lv_obj_t* parent,
             int x,
             int y,
             const std::vector<std::string>& options,
             int selected,
             bool focused,
             int height,
             const lv_font_t* font,
             int pad) {
    const auto& t = theme();
    const lv_font_t* f = font ? font : t.value;
    const int w = segments_width(options, f, pad);
    box(parent, x, y, w, height, t.field, focused ? t.accent : kNone, 6);
    int ix = x + 2;
    for (size_t i = 0; i < options.size(); ++i) {
        const bool on = static_cast<int>(i) == selected;
        const int iw = text_width(options[i], f) + pad * 2;
        if (on) {
            box(parent, ix, y + 2, iw, height - 4, t.accent, kNone, 4);
        }
        text_mid(parent, ix, y + 2, height - 4, options[i], on ? t.accent_fg : t.soft, f, iw, LV_TEXT_ALIGN_CENTER);
        ix += iw + 2;
    }
    return x + w;
}

void arrow_button(lv_obj_t* parent, int x, int y, int w, int h, bool left, bool focused) {
    const auto& t = theme();
    box(parent, x, y, w, h, t.btn, kNone, 4);
    text_mid(parent, x, y, h, left ? "\xE2\x80\xB9" : "\xE2\x80\xBA", focused ? t.accent : t.text, t.big, w,
             LV_TEXT_ALIGN_CENTER);
}

int stepper(lv_obj_t* parent,
            int x,
            int y,
            const std::string& value,
            bool focused,
            int height,
            int value_width,
            const lv_font_t* font,
            uint32_t color) {
    const auto& t = theme();
    const lv_font_t* f = font ? font : t.mono_l;
    const int aw = 20;
    arrow_button(parent, x, y, aw, height, true, focused);
    const int vw = value_width > 0 ? value_width : text_width(value, f) + 16;
    text_mid(parent, x + aw, y, height, value, color == kNone ? t.accent : color, f, vw, LV_TEXT_ALIGN_CENTER);
    arrow_button(parent, x + aw + vw, y, aw, height, false, focused);
    return x + aw * 2 + vw;
}

void toggle(lv_obj_t* parent, int x, int y, bool on) {
    const auto& t = theme();
    box(parent, x, y, 28, 15, on ? t.out : t.key_bg, kNone, 8);
    box(parent, x + (on ? 15 : 2), y + 2, 11, 11, t.text, kNone, 6);
}

int button(lv_obj_t* parent, int x, int y, int w, int h, const std::string& label, ButtonKind kind,
           const lv_font_t* font) {
    const auto& t = theme();
    const lv_font_t* f = font ? font : t.strong;
    uint32_t bg = t.accent;
    uint32_t fg = t.accent_fg;
    switch (kind) {
        case ButtonKind::Primary: break;
        case ButtonKind::Secondary: bg = t.field_hi; fg = t.text; break;
        case ButtonKind::Danger: bg = t.error; fg = t.accent_fg; break;
        case ButtonKind::Good: bg = t.out; fg = t.accent_fg; break;
    }
    if (w <= 0) {
        w = text_width(label, f) + 20;
    }
    box(parent, x, y, w, h, bg, kNone, 6);
    text_mid(parent, x, y, h, label, fg, f, w, LV_TEXT_ALIGN_CENTER);
    return w;
}

lv_obj_t* card(lv_obj_t* parent, int x, int y, int w, int h, bool focused, int radius) {
    const auto& t = theme();
    return box(parent, x, y, w, h, focused ? t.field_hi : t.field, focused ? t.accent : kNone, radius, 2);
}

void scroll_bar(lv_obj_t* parent, int x, int y, int h, int first, int visible, int count) {
    const auto& t = theme();
    const bool up = first > 0;
    const bool down = first + visible < count;
    box(parent, x, y, 10, 11, t.field, kNone, 3);
    text_mid(parent, x, y, 11, "\xE2\x96\xB2", up ? t.text : t.muted, t.small, 10, LV_TEXT_ALIGN_CENTER);
    box(parent, x, y + h - 11, 10, 11, t.field, kNone, 3);
    text_mid(parent, x, y + h - 11, 11, "\xE2\x96\xBC", down ? t.text : t.muted, t.small, 10, LV_TEXT_ALIGN_CENTER);
    const int track_y = y + 14;
    const int track_h = h - 28;
    box(parent, x + 4, track_y, 2, track_h, t.field, kNone, 1);
    if (count > visible && track_h > 4) {
        const int thumb = std::max(6, track_h * visible / count);
        const int ty = track_y + (track_h - thumb) * first / std::max(1, count - visible);
        box(parent, x + 3, ty, 4, thumb, t.dim, kNone, 2);
    } else {
        box(parent, x + 3, track_y, 4, track_h, t.dim, kNone, 2);
    }
}

void scroll_thumb(lv_obj_t* parent, int x, int y, int h, int first, int visible, int count) {
    const auto& t = theme();
    if (count <= visible) {
        return;
    }
    const int thumb = std::max(8, h * visible / count);
    const int ty = y + (h - thumb) * first / std::max(1, count - visible);
    box(parent, x, ty, 3, thumb, t.pad_pwr_bd, kNone, 2);
}

void form_label(lv_obj_t* parent, int x, int y, int h, const std::string& label, bool focused, int width) {
    const auto& t = theme();
    if (focused) {
        box(parent, x - 6, y + 3, 3, h - 6, t.accent, kNone, 2);
    }
    text_mid(parent, x, y, h, upper(label), focused ? t.accent : t.dim, t.label, width);
}

// ------------------------------------------------------------------ chrome
void draw_footer(lv_obj_t* parent, const std::vector<Hint>& hints, int y) {
    const auto& t = theme();
    box(parent, 0, y, kScreenW, kScreenH - y, t.bar);
    box(parent, 0, y, kScreenW, 1, t.border);
    const lv_font_t* f = t.sub;
    const int h = kScreenH - y;
    const int ky = y + (h - 14) / 2 + 1;
    int x = 8;
    int right_x = kScreenW - 8;
    // A trailing Esc hint sits at the right edge; the rest fill from the left.
    size_t n = hints.size();
    if (n && hints.back().key == "Esc") {
        const auto& hint = hints.back();
        const int kw = text_width(hint.key, t.tab) + 8;
        const int lw = hint.label.empty() ? 0 : text_width(hint.label, f) + 4;
        const int at = right_x - kw - lw;
        key_cap(parent, at, ky, hint.key, hint.primary);
        if (!hint.label.empty()) {
            text_mid(parent, at + kw + 4, y + 1, h - 1, hint.label, t.soft, f);
        }
        right_x = at - 8;
        --n;
    }
    for (size_t i = 0; i < n; ++i) {
        const auto& hint = hints[i];
        const int kw = text_width(hint.key, t.tab) + 8;
        const int lw = hint.label.empty() ? 0 : text_width(hint.label, f) + 4;
        if (x + kw + lw > right_x) {
            break;
        }
        key_cap(parent, x, ky, hint.key, hint.primary);
        if (!hint.label.empty()) {
            text_mid(parent, x + kw + 4, y + 1, h - 1, hint.label, t.soft, f);
        }
        x += kw + lw + 11;
    }
}

void draw_tab_bar(lv_obj_t* parent, const std::vector<std::string>& tabs, int active) {
    const auto& t = theme();
    box(parent, 0, 0, kScreenW, kTabBarH, t.bar);
    box(parent, 0, kTabBarH - 1, kScreenW, 1, t.border);
    const lv_font_t* f = t.tab;
    std::vector<int> widths;
    int total = 0;
    for (size_t i = 0; i < tabs.size(); ++i) {
        const int w = i == 0 ? 19 : text_width(tabs[i], f) + 8;
        widths.push_back(w);
        total += w;
    }
    const int n = static_cast<int>(tabs.size());
    const int gap = n > 1 ? std::max(0, (kScreenW - 8 - total) / (n - 1)) : 0;
    int x = 4;
    const int y = 2;
    for (int i = 0; i < n; ++i) {
        const bool on = i == active;
        const int w = widths[static_cast<size_t>(i)];
        if (on) {
            box(parent, x, y, w, 14, t.accent, kNone, 3);
        }
        const uint32_t fg = on ? t.accent_fg : t.dim;
        if (i == 0) {
            house_icon(parent, x + 4, y + 1, fg);
        } else {
            text_mid(parent, x, y, 14, tabs[static_cast<size_t>(i)], fg, f, w, LV_TEXT_ALIGN_CENTER);
        }
        x += w + gap;
    }
}

void draw_pad_map(lv_obj_t* parent, int x, int y, const std::function<uint32_t(int)>& pad) {
    const auto& t = theme();
    for (int i = 0; i < 14; ++i) {
        const int number = kPadOrder[i];
        const int cx = x + (i % 7) * 8;
        const int cy = y + (i / 7) * 10;
        const uint32_t c = pad ? pad(number) : kNone;
        if (c != kNone) {
            box(parent, cx, cy, 6, 8, c, kNone, 2);
        } else if (is_power_pin(number)) {
            box(parent, cx, cy, 6, 8, t.pad_pwr, t.pad_pwr_bd, 2);
        } else {
            box(parent, cx, cy, 6, 8, t.pad_off, kNone, 2);
        }
    }
}

void draw_header(lv_obj_t* parent,
                 const std::string& title,
                 const std::string& subtitle,
                 uint32_t subtitle_color,
                 bool simulate,
                 const std::function<uint32_t(int)>& pad) {
    const auto& t = theme();
    const int y = kHeaderY;
    const int h = 20;
    const int map_x = kScreenW - 8 - 54;
    draw_pad_map(parent, map_x, y + 1, pad);
    int right = map_x - 6;
    const int tab_w = text_width("DEL", t.tab) + 8;
    right -= tab_w;
    chip(parent, right, y + 3, "DEL", t.key_bg, t.key_fg, t.tab, 4, 14);
    if (simulate) {
        const int sim_w = text_width("SIM", t.tab) + 8;
        right -= sim_w + 6;
        chip(parent, right, y + 3, "SIM", t.sim_bg, t.sim_fg, t.tab, 4, 14);
    }
    int x = 8;
    text_mid(parent, x, y, h, title, t.text, t.title);
    x += text_width(title, t.title) + 6;
    if (!subtitle.empty() && x < right - 12) {
        text_dots(parent, x, y + (h - line_height(t.sub)) / 2, subtitle, subtitle_color == kNone ? t.dim : subtitle_color,
                  t.sub, right - 6 - x);
    }
}

// ------------------------------------------------------------------- forms
int clamp_scroll(int focus, int scroll, int visible, int count) {
    if (focus < scroll) {
        scroll = focus;
    }
    if (focus >= scroll + visible) {
        scroll = focus - visible + 1;
    }
    return std::clamp(scroll, 0, std::max(0, count - visible));
}

void draw_form(lv_obj_t* parent,
               int x,
               int y,
               int width,
               int label_width,
               int visible_rows,
               const std::vector<Field>& fields,
               int focus,
               int scroll,
               int row_h) {
    const auto& t = theme();
    const int count = static_cast<int>(fields.size());
    const int h = row_h - 3;
    const int max_x = x + width;
    for (int row = 0; row < visible_rows && scroll + row < count; ++row) {
        const int index = scroll + row;
        const Field& field = fields[static_cast<size_t>(index)];
        const int ry = y + row * row_h;
        const bool on = index == focus;
        const bool fieldish = static_cast<bool>(field.change) || static_cast<bool>(field.activate);

        // Action rows without a label are buttons.
        if (field.label.empty() && field.activate && !field.change) {
            const int bw = text_width(field.value, t.strong) + 24;
            if (on) {
                box(parent, x - 6, ry + 3, 3, h - 6, t.accent, kNone, 2);
            }
            button(parent, x, ry, bw, h, field.value, on ? ButtonKind::Primary : ButtonKind::Secondary);
            if (!field.note.empty()) {
                text_dots(parent, x + bw + 8, ry + (h - line_height(t.small)) / 2, field.note, t.dim, t.small,
                          max_x - x - bw - 8);
            }
            continue;
        }

        form_label(parent, x, ry, h, field.label, on, label_width - 4);
        if (!field.enabled) {
            // Disabled rows read as plain text.
        }
        int vx = x + label_width;
        const uint32_t value_color = field.enabled ? t.accent : t.muted;

        if (field.is_switch && !field.options.empty()) {
            toggle(parent, vx, ry + (h - 15) / 2, field.selected == 0);
            vx += 28;
            if (field.selected >= 0 && field.selected < static_cast<int>(field.options.size())) {
                text_mid(parent, vx + 8, ry, h, field.options[static_cast<size_t>(field.selected)], t.dim, t.font);
                vx += 8 + text_width(field.options[static_cast<size_t>(field.selected)], t.font);
            }
        } else if (!field.options.empty()) {
            const int sw = segments_width(field.options, t.value);
            if (vx + sw <= max_x) {
                vx = segments(parent, vx, ry, field.options, field.selected, on && field.enabled, h);
            } else {
                const std::string& value =
                    field.selected >= 0 && field.selected < static_cast<int>(field.options.size())
                        ? field.options[static_cast<size_t>(field.selected)]
                        : field.value;
                vx = stepper(parent, vx, ry, value, on, h, 0, t.value, value_color);
            }
        } else if (field.change) {
            const lv_font_t* f = t.mono_l;
            int vw = text_width(field.value, f) + 16;
            const int room = max_x - vx - 40;
            if (vw > room) {
                f = t.mono;
                vw = std::min(text_width(field.value, f) + 12, room);
            }
            vx = stepper(parent, vx, ry, field.value, on, h, vw, f, value_color);
        } else if (fieldish) {
            const lv_font_t* f = t.mono;
            const std::string shown = field.value;
            const int w = std::min(text_width(shown, f) + 14 + (on ? 14 : 0), max_x - vx);
            box(parent, vx, ry, w, h, t.field, on ? t.accent : kNone, 4);
            text_mid(parent, vx + 7, ry, h, shown, field.enabled ? t.text : t.muted, f, w - 14 - (on ? 14 : 0));
            if (on) {
                text_mid(parent, vx + w - 18, ry, h, "\xE2\x86\xB5", t.accent, t.value, 14, LV_TEXT_ALIGN_CENTER);
            }
            vx += w;
        } else {
            text_dots(parent, vx, ry + (h - line_height(t.value)) / 2, field.value, field.enabled ? t.soft : t.muted,
                      t.value, max_x - vx);
            vx += std::min(text_width(field.value, t.value), max_x - vx);
        }
        if (!field.note.empty() && vx + 10 < max_x) {
            text_dots(parent, vx + 8, ry + (h - line_height(t.font)) / 2, field.note, t.dim, t.font, max_x - vx - 8);
        }
    }
    if (count > visible_rows) {
        scroll_thumb(parent, max_x + 2, y, visible_rows * row_h - 3, scroll, visible_rows, count);
    }
}

// ------------------------------------------------------------------- utils
std::string hex_byte(unsigned value) {
    char buffer[4];
    std::snprintf(buffer, sizeof(buffer), "%02X", value & 0xFF);
    return buffer;
}

std::string hex_bytes(const std::vector<uint8_t>& data, size_t max) {
    std::string out;
    for (size_t i = 0; i < data.size() && i < max; ++i) {
        if (i) {
            out += ' ';
        }
        out += hex_byte(data[i]);
    }
    if (data.size() > max) {
        out += " ..";
    }
    return out;
}

bool parse_hex_bytes(const std::string& input, std::vector<uint8_t>& out, std::string& error) {
    out.clear();
    std::string digits;
    for (size_t i = 0; i < input.size(); ++i) {
        const char c = input[i];
        if (c == '0' && i + 1 < input.size() && (input[i + 1] == 'x' || input[i + 1] == 'X')) {
            ++i;
            continue;
        }
        if (std::isxdigit(static_cast<unsigned char>(c))) {
            digits += c;
        } else if (c == ' ' || c == ',' || c == ':' || c == '-') {
            if (digits.size() % 2 == 1) {
                digits.insert(digits.size() - 1, "0");
            }
        } else {
            error = std::string("not hex: '") + c + "'";
            return false;
        }
    }
    if (digits.size() % 2 == 1) {
        digits.insert(digits.size() - 1, "0");
    }
    for (size_t i = 0; i + 1 < digits.size(); i += 2) {
        out.push_back(static_cast<uint8_t>(std::stoul(digits.substr(i, 2), nullptr, 16)));
    }
    error.clear();
    return true;
}

std::string human_hz(uint32_t hz) {
    char buffer[24];
    if (hz >= 1000000 && hz % 100000 == 0) {
        std::snprintf(buffer, sizeof(buffer), hz % 1000000 ? "%.1f MHz" : "%.0f MHz", hz / 1e6);
    } else if (hz >= 1000 && hz % 100 == 0) {
        std::snprintf(buffer, sizeof(buffer), hz % 1000 ? "%.1f kHz" : "%.0f kHz", hz / 1e3);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%u Hz", hz);
    }
    return buffer;
}

} // namespace ui
