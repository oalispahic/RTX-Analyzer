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

} // namespace

lv_obj_t* box(lv_obj_t* parent, int x, int y, int w, int h, uint32_t bg, uint32_t border, int radius) {
    lv_obj_t* obj = plain(parent);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    if (bg != kNone) {
        lv_obj_set_style_bg_color(obj, lv_color_hex(bg), 0);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    }
    if (border != kNone) {
        lv_obj_set_style_border_color(obj, lv_color_hex(border), 0);
        lv_obj_set_style_border_width(obj, 1, 0);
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
         int min_width) {
    const lv_font_t* f = font ? font : theme().font;
    const int h = height > 0 ? height : line_height(f);
    const int w = std::max(text_width(value, f) + pad * 2, min_width);
    box(parent, x, y, w, h, bg, kNone, 1);
    const int lh = line_height(f);
    text(parent, x, y + (h - lh) / 2, value, fg, f, w, LV_TEXT_ALIGN_CENTER);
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
    lv_obj_set_pos(line, 0, 0);
    lv_obj_add_event_cb(
        line,
        [](lv_event_t* event) {
            delete static_cast<std::vector<lv_point_precise_t>*>(lv_event_get_user_data(event));
        },
        LV_EVENT_DELETE,
        stored);
}

void draw_footer(lv_obj_t* parent, const std::vector<Hint>& hints) {
    const auto& t = theme();
    box(parent, 0, kFooterY, kScreenW, kFooterH, t.bar);
    if (t.tab_underline) {
        box(parent, 0, kFooterY, kScreenW, 1, t.border);
    }
    const lv_font_t* f = t.small;
    const int lh = line_height(f);
    int x = 4;
    int right_x = kScreenW - 4;
    // The last hint whose key is "Esc" goes right aligned.
    for (size_t i = 0; i < hints.size(); ++i) {
        const auto& hint = hints[i];
        const bool right = hint.key == "Esc" && i + 1 == hints.size();
        const int kw = text_width(hint.key, f) + 4;
        const int lw = hint.label.empty() ? 0 : text_width(hint.label, f) + 3;
        int at = x;
        if (right) {
            at = right_x - kw - lw;
            if (at < x) {
                break;
            }
        } else if (x + kw + lw > right_x) {
            break;
        }
        const uint32_t kbg = hint.primary ? t.key_primary_bg : t.key_bg;
        const uint32_t kfg = hint.primary ? 0x000000 : t.key_fg;
        box(parent, at, kFooterY + 2, kw, kFooterH - 4, kbg, kNone, 2);
        text(parent, at, kFooterY + (kFooterH - lh) / 2, hint.key, kfg, f, kw, LV_TEXT_ALIGN_CENTER);
        if (!hint.label.empty()) {
            text(parent, at + kw + 2, kFooterY + (kFooterH - lh) / 2, hint.label, t.text, f);
        }
        if (!right) {
            x += kw + lw + 6;
        }
    }
}

void draw_tab_bar(lv_obj_t* parent, const std::vector<std::string>& tabs, int active, const std::string& right) {
    const auto& t = theme();
    box(parent, 0, 0, kScreenW, kTabH, t.tab_bar);
    if (t.tab_underline) {
        box(parent, 0, kTabH - 1, kScreenW, 1, t.border);
    }
    const lv_font_t* f = t.font;
    const int lh = line_height(f);
    int x = 4;
    for (size_t i = 0; i < tabs.size(); ++i) {
        const int w = text_width(tabs[i], f) + 10;
        const bool on = static_cast<int>(i) == active;
        if (on) {
            if (t.tab_underline) {
                box(parent, x, 1, w, kTabH - 2, t.tab_active_bg);
            } else {
                box(parent, x, 2, w, kTabH - 2, t.tab_active_bg, kNone, 2);
            }
        }
        text(parent, x, (kTabH - lh) / 2 + (t.tab_underline ? 0 : 1), tabs[i], on ? t.tab_active_fg : t.tab_fg, f, w,
             LV_TEXT_ALIGN_CENTER);
        x += w + 1;
    }
    if (!right.empty()) {
        const int w = text_width(right, t.small);
        text(parent, kScreenW - 4 - w, (kTabH - line_height(t.small)) / 2 + 1, right,
             t.tab_underline ? t.dim : 0x333344, t.small);
    }
}

PinStyle default_pin_style(int header_number) {
    const auto& t = theme();
    const auto& pins = hw::ext_header();
    const auto& pin = pins[static_cast<size_t>(header_number - 1)];
    if (pin.kind != hw::PinKind::Gpio) {
        return {t.power_bg, t.power_fg};
    }
    if (pin.gpio == hw::kI2cSdaGpio || pin.gpio == hw::kI2cSclGpio) {
        return {t.bus_bg, t.bus_fg};
    }
    return {t.tile, t.dim};
}

void draw_pin_strip(lv_obj_t* parent, const std::function<PinStyle(int)>& style) {
    const auto& t = theme();
    const lv_font_t* f = t.small;
    text(parent, 6, 17, "EXT", t.dim, f);
    text(parent, 6, 27, "14P", t.dim, f);
    const auto& order = hw::ext_header_display_order();
    const auto& pins = hw::ext_header();
    constexpr int kX = 36;
    constexpr int kCellW = 35;
    constexpr int kCellH = 10;
    const int lh = line_height(f);
    for (size_t i = 0; i < order.size(); ++i) {
        const int number = order[i];
        const int col = static_cast<int>(i % 7);
        const int row = static_cast<int>(i / 7);
        const int x = kX + col * (kCellW + 1);
        const int y = 17 + row * (kCellH + 2);
        const PinStyle s = style ? style(number) : default_pin_style(number);
        box(parent, x, y, kCellW, kCellH, s.bg, kNone, 1);
        const auto& pin = pins[static_cast<size_t>(number - 1)];
        const std::string label = std::to_string(number) + " " + pin.name;
        text(parent, x, y + (kCellH - lh) / 2, label, s.fg, f, kCellW, LV_TEXT_ALIGN_CENTER);
    }
}

void draw_grove(lv_obj_t* parent, bool left, const std::vector<std::pair<std::string, PinStyle>>& cells) {
    const auto& t = theme();
    const lv_font_t* f = t.small;
    const int x = left ? 0 : 304;
    const int top = 42;
    const int total = 110;
    const int n = static_cast<int>(cells.size());
    if (n == 0) {
        return;
    }
    const int cell_h = (total - (n - 1) * 2) / n;
    const int lh = line_height(f);
    for (int i = 0; i < n; ++i) {
        const int y = top + i * (cell_h + 2);
        box(parent, x, y, 16, cell_h, cells[static_cast<size_t>(i)].second.bg, kNone, 1);
        const std::string& label = cells[static_cast<size_t>(i)].first;
        if (label.size() > 2) {
            // Stack longer labels vertically to fit the 16 px column.
            const int lines = static_cast<int>(label.size());
            const int start = y + (cell_h - lines * (lh - 2)) / 2;
            for (int c = 0; c < lines; ++c) {
                text(parent, x, start + c * (lh - 2), std::string(1, label[static_cast<size_t>(c)]),
                     cells[static_cast<size_t>(i)].second.fg, f, 16, LV_TEXT_ALIGN_CENTER);
            }
        } else {
            text(parent, x, y + (cell_h - lh) / 2, label, cells[static_cast<size_t>(i)].second.fg, f, 16,
                 LV_TEXT_ALIGN_CENTER);
        }
    }
    (void)t;
}

int segments(lv_obj_t* parent,
             int x,
             int y,
             const std::vector<std::string>& options,
             int selected,
             bool focused,
             int height) {
    const auto& t = theme();
    const lv_font_t* f = t.font;
    const int lh = line_height(f);
    for (size_t i = 0; i < options.size(); ++i) {
        const bool on = static_cast<int>(i) == selected;
        const int w = text_width(options[i], f) + 8;
        const uint32_t bg = on ? t.accent : t.field;
        const uint32_t fg = on ? t.accent_fg : t.text;
        box(parent, x, y, w, height, bg, focused && !on ? t.border : t.border);
        text(parent, x, y + (height - lh) / 2, options[i], fg, f, w, LV_TEXT_ALIGN_CENTER);
        x += w - 1;
    }
    return x + 1;
}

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
    const lv_font_t* f = t.font;
    const int lh = line_height(f);
    const int count = static_cast<int>(fields.size());
    for (int row = 0; row < visible_rows && scroll + row < count; ++row) {
        const int index = scroll + row;
        const Field& field = fields[static_cast<size_t>(index)];
        const int ry = y + row * row_h;
        const bool on = index == focus;
        if (on) {
            box(parent, x, ry, label_width - 2, row_h - 1, t.accent, kNone, 1);
        }
        text(parent, x + 2, ry + (row_h - 1 - lh) / 2, field.label, on ? t.accent_fg : (field.enabled ? t.dim : t.muted),
             f, label_width - 4);
        int vx = x + label_width;
        const int max_x = x + width;
        if (!field.options.empty()) {
            int total = 0;
            for (const auto& o : field.options) {
                total += text_width(o, f) + 7;
            }
            if (vx + total <= max_x) {
                vx = segments(parent, vx, ry, field.options, field.selected, on, row_h - 1);
            } else {
                const std::string& value = field.selected >= 0 && field.selected < static_cast<int>(field.options.size())
                                               ? field.options[static_cast<size_t>(field.selected)]
                                               : field.value;
                const std::string shown = on ? std::string(LV_SYMBOL_LEFT " ") + value + " " LV_SYMBOL_RIGHT : value;
                const int w = std::min(text_width(shown, f) + 8, max_x - vx);
                box(parent, vx, ry, w, row_h - 1, t.field);
                box(parent, vx, ry + row_h - 2, w, 1, t.link);
                text(parent, vx + 4, ry + (row_h - 1 - lh) / 2, shown, t.text, f, w - 4);
                vx += w;
            }
        } else {
            const std::string shown = field.value;
            const uint32_t color = field.enabled ? t.text : t.muted;
            const bool fieldish = static_cast<bool>(field.change) || static_cast<bool>(field.activate);
            if (fieldish) {
                const std::string display =
                    on && field.change ? std::string(LV_SYMBOL_LEFT " ") + shown + " " LV_SYMBOL_RIGHT : shown;
                const int w = std::min(text_width(display, f) + 8, max_x - vx);
                box(parent, vx, ry, w, row_h - 1, t.field);
                box(parent, vx, ry + row_h - 2, w, 1, on ? t.accent : t.link);
                text(parent, vx + 4, ry + (row_h - 1 - lh) / 2, display, color, f, w - 4);
                vx += w;
            } else {
                text(parent, vx, ry + (row_h - 1 - lh) / 2, shown, field.enabled ? t.link : t.muted, f, max_x - vx);
                vx = max_x;
            }
        }
        if (!field.note.empty() && vx + 6 < max_x) {
            text(parent, vx + 5, ry + (row_h - 1 - line_height(t.small)) / 2, field.note, t.muted, t.small,
                 max_x - vx - 5);
        }
    }
    if (count > visible_rows) {
        // Scroll bar.
        const int h = visible_rows * row_h - 1;
        const int bar_h = std::max(6, h * visible_rows / count);
        const int bar_y = y + (h - bar_h) * scroll / std::max(1, count - visible_rows);
        box(parent, x + width + 1, y, 2, h, t.field);
        box(parent, x + width + 1, bar_y, 2, bar_h, t.dim);
    }
}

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
