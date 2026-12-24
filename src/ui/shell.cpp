/*
 * RTX Analyzer - the app shell.
 *
 * SPDX-License-Identifier: MIT
 */

#include "shell.h"

#include "screens/screens.h"
#include "board.h"
#include "script.h"

#include <algorithm>

namespace ui {
namespace {
constexpr uint32_t kCtrlO = 15;  // "Open to SSH"; free of LVGL key codes
} // namespace

void AppContext::save() {
    std::string error;
    if (!core::save_settings(settings_path, settings, error) && shell) {
        shell->toast(error, Tone::Error);
    }
}

uint32_t Screen::pad_color(int header_number) const {
    return usage_color(header_number);
}

void Screen::invalidate() {
    if (ctx_.shell) {
        ctx_.shell->invalidate();
    }
}

void Screen::toast(const std::string& message, Tone tone) {
    if (ctx_.shell) {
        ctx_.shell->toast(message, tone);
    }
}

Shell::Shell(AppContext& ctx) : ctx_(ctx) {
    ctx_.shell = this;
    screens_.push_back(make_home_screen(ctx_));
    screens_.push_back(make_uart_screen(ctx_));
    screens_.push_back(make_i2c_screen(ctx_));
    screens_.push_back(make_spi_screen(ctx_));
    screens_.push_back(make_gpio_screen(ctx_));
    screens_.push_back(make_clock_screen(ctx_));
    screens_.push_back(make_wire_screen(ctx_));
    screens_.push_back(make_power_screen(ctx_));
    screens_.push_back(make_settings_screen(ctx_));
}

Shell::~Shell() {
    if (timer_) {
        lv_timer_delete(timer_);
    }
    screens_.clear();
}

const char* Shell::tab_name(int index) const {
    return screens_[static_cast<size_t>(index)]->tab_name();
}

void Shell::start() {
    root_ = lv_obj_create(nullptr);
    lv_obj_remove_style_all(root_);
    lv_obj_set_size(root_, kScreenW, kScreenH);
    lv_obj_clear_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_screen_load(root_);
    screens_[static_cast<size_t>(tab_)]->on_enter();
    timer_ = lv_timer_create(
        [](lv_timer_t* timer) { static_cast<Shell*>(lv_timer_get_user_data(timer))->tick(); }, 25, this);
    render();
}

void Shell::show_tab(int index) {
    index = ((index % tab_count()) + tab_count()) % tab_count();
    if (index == tab_) {
        return;
    }
    screens_[static_cast<size_t>(tab_)]->on_leave();
    tab_ = index;
    exit_armed_ = false;
    screens_[static_cast<size_t>(tab_)]->on_enter();
    dirty_ = true;
}

void Shell::toast(const std::string& message, Tone tone, uint32_t ms) {
    toast_text_ = message;
    toast_tone_ = tone;
    toast_until_ = lv_tick_get() + ms;
    dirty_ = true;
}

void Shell::prompt(const std::string& title, const std::string& initial, const std::string& help, PromptDone done) {
    prompt_open_ = true;
    prompt_title_ = title;
    prompt_text_ = initial;
    prompt_help_ = help;
    prompt_done_ = std::move(done);
    dirty_ = true;
}

bool Shell::prompt_key(const Key& key) {
    if (key.long_press) {
        return true;
    }
    if (key.code == kKeyEsc) {
        prompt_open_ = false;
    } else if (key.code == kKeyEnter) {
        prompt_open_ = false;
        auto done = std::move(prompt_done_);
        if (done) {
            done(prompt_text_);
        }
    } else if (key.code == kKeyBackspace || key.code == kKeyDelete) {
        if (!prompt_text_.empty()) {
            prompt_text_.pop_back();
        }
    } else if (key.is_char() && prompt_text_.size() < 64) {
        prompt_text_ += key.ch();
    }
    dirty_ = true;
    return true;
}

uint32_t Shell::map_arrow_letters(uint32_t code) const {
    // The CardputerZero prints its arrows on F X Z C. Outside text entry
    // those keys move the cursor; Shift+letter still types the letter.
    if (prompt_open_ || screens_[static_cast<size_t>(tab_)]->captures_keys()) {
        return code;
    }
    switch (code) {
        case 'f': return kKeyUp;
        case 'x': return kKeyDown;
        case 'z': return kKeyLeft;
        case 'c': return kKeyRight;
        default: return code;
    }
}

bool Shell::handle_key(uint32_t code, bool long_press) {
    code = map_arrow_letters(code);
    Key key{code, long_press};
    if (!long_press && !toast_text_.empty() && toast_tone_ != Tone::Warn) {
        toast_text_.clear();  // any key dismisses a toast
        dirty_ = true;
    }
    if (prompt_open_) {
        return prompt_key(key);
    }
    if (pin_map_open_) {
        return pin_map_key(key);
    }
    if (ssh_panel_open_) {
        if (!long_press) {
            if (code == ' ' || code == kKeyEnter) {
                set_live_share(!live::Hub::instance().running());
            } else if (code == kKeyEsc || code == kKeyBackspace || code == kCtrlO) {
                ssh_panel_open_ = false;
                delete_held_ = is_delete(code);  // its auto-repeat must not go back too
            }
            dirty_ = true;
        }
        return true;
    }
    if (code == kCtrlO && !long_press) {
        open_ssh_panel();
        set_live_share(true);
        return true;
    }
    auto& screen = *screens_[static_cast<size_t>(tab_)];
    if (long_press) {
        if (code == kKeyEsc && tab_ == 0 && exit_armed_) {
            quit_ = true;
        }
        // Holding Delete shows the pin map (Tab is held by the OS for lock).
        if (is_delete(code) && back_pending_) {
            back_pending_ = false;
            open_pin_map();
        }
        return true;
    }
    if (!screen.captures_keys()) {
        if (is_delete(code)) {
            // Delete acts on release so a hold can open the pin map instead.
            // Auto-repeat presses while it is held are ignored.
            if (!delete_held_) {
                delete_held_ = true;
                back_pending_ = true;
            }
            return true;
        }
        if (code == kKeyTab) {
            show_tab(tab_ + 1);
            return true;
        }
        if (code == kKeyBackTab) {
            show_tab(tab_ - 1);
            return true;
        }
    }
    return run_key(key);
}

bool Shell::run_key(const Key& key) {
    const uint32_t code = key.code;
    auto& screen = *screens_[static_cast<size_t>(tab_)];
    if (screen.on_key(key)) {
        dirty_ = true;
        return true;
    }
    // Backspace also means back when the screen does not use it.
    if (code == kKeyEsc || code == kKeyBackspace) {
        if (tab_ != 0) {
            show_tab(0);
        } else if (code == kKeyEsc) {
            const uint32_t now = lv_tick_get();
            if (last_home_esc_ != 0 && now - last_home_esc_ < 2000) {
                quit_ = true;
            } else {
                last_home_esc_ = now;
                exit_armed_ = true;
                toast("Esc again to exit", Tone::Warn, 2000);
            }
        }
        return true;
    }
    return true;
}

void Shell::open_ssh_panel() {
    ssh_panel_open_ = true;
    attach_info_ = live::attach_info();
    attach_info_at_ = lv_tick_get();
    dirty_ = true;
}

bool Shell::set_live_share(bool on) {
    auto& hub = live::Hub::instance();
    std::string error;
    if (!on) {
        hub.stop();
    } else if (!hub.start(error)) {
        toast(error, Tone::Error, 4000);
    }
    const bool ok = hub.running() == on;
    if (ok && ctx_.settings.live_share != on) {
        ctx_.settings.live_share = on;
        ctx_.save();
    }
    dirty_ = true;
    return ok;
}

void Shell::open_pin_map() {
    pin_map_open_ = true;
    pin_map_mode_ = screens_[static_cast<size_t>(tab_)]->pin_map_mode();
    // Start on the first pin the mode uses.
    const auto& order = hw::ext_header_display_order();
    pin_map_cursor_ = 2;
    for (size_t i = 0; i < order.size(); ++i) {
        if (pin_map_cell(ctx_, pin_map_mode_, order[i]).state == PinCellState::InUse) {
            pin_map_cursor_ = static_cast<int>(i);
            break;
        }
    }
    dirty_ = true;
}

bool Shell::pin_map_key(const Key& key) {
    if (key.long_press) {
        return true;
    }
    dirty_ = true;
    const int col = pin_map_cursor_ % 7;
    const int row = pin_map_cursor_ / 7;
    switch (key.code) {
        case kKeyEsc:
        case kKeyTab:
        case kKeyBackspace:
        case kKeyDelete:
            if (is_delete(key.code) && delete_held_) {
                return true;  // auto-repeat of the hold that opened the map
            }
            pin_map_open_ = false;
            return true;
        case kKeyLeft:
            pin_map_cursor_ = row * 7 + (col + 6) % 7;
            return true;
        case kKeyRight:
            pin_map_cursor_ = row * 7 + (col + 1) % 7;
            return true;
        case kKeyUp:
        case kKeyDown:
            pin_map_cursor_ = (1 - row) * 7 + col;
            return true;
        case kKeyEnter: {
            static const int tabs[] = {4, 1, 2, 3};
            const int number = hw::ext_header_display_order()[static_cast<size_t>(pin_map_cursor_)];
            const int gpio = hw::ext_header()[static_cast<size_t>(number - 1)].gpio;
            pin_map_open_ = false;
            show_tab(tabs[static_cast<int>(pin_map_mode_)]);
            if (gpio >= 0) {
                screens_[static_cast<size_t>(tab_)]->focus_gpio(gpio);
            }
            return true;
        }
        default:
            break;
    }
    if (key.code == ',' || key.code == '[' || key.code == '<') {
        pin_map_mode_ = static_cast<PinMapMode>((static_cast<int>(pin_map_mode_) + 3) % 4);
    } else if (key.code == '.' || key.code == ']' || key.code == '>') {
        pin_map_mode_ = static_cast<PinMapMode>((static_cast<int>(pin_map_mode_) + 1) % 4);
    }
    return true;
}

void Shell::handle_release(uint32_t key) {
    key = map_arrow_letters(key);
    if (key == kKeyEsc && exit_armed_) {
        exit_armed_ = false;
    }
    if (is_delete(key)) {
        delete_held_ = false;
        if (pin_map_open_) {
            pin_map_open_ = false;
            dirty_ = true;
        } else if (back_pending_) {
            back_pending_ = false;
            run_key(Key{key, false});
        }
    }
}

void Shell::tick() {
    const uint32_t now = lv_tick_get();
    if (now - last_tick_ >= 50) {
        last_tick_ = now;
        engine::ScriptHost::instance().poll();
        screens_[static_cast<size_t>(tab_)]->on_tick();
        if (pin_map_open_ && ++pin_map_ticks_ % 10 == 0) {
            dirty_ = true;
        }
    }
    if (ssh_panel_open_) {
        const int clients = live::Hub::instance().clients();
        if (now - attach_info_at_ > 3000) {  // Wi-Fi may come up while it shows
            attach_info_ = live::attach_info();
            attach_info_at_ = now;
            dirty_ = true;
        }
        if (clients != ssh_clients_) {
            ssh_clients_ = clients;
            dirty_ = true;
        }
    }
    if (!toast_text_.empty() && static_cast<int32_t>(now - toast_until_) >= 0) {
        toast_text_.clear();
        dirty_ = true;
    }
    if (dirty_) {
        render();
    }
}

void Shell::render_now() {
    render();
    lv_refr_now(nullptr);
}

void Shell::render() {
    dirty_ = false;
    if (!root_) {
        return;
    }
    const auto& t = theme();
    lv_obj_clean(root_);
    lv_obj_set_style_bg_color(root_, lv_color_hex(t.bg), 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);

    if (pin_map_open_) {
        draw_pin_map(root_);
        draw_overlays(root_);
        return;
    }

    if (ssh_panel_open_) {
        draw_ssh_panel(root_);
        draw_overlays(root_);
        return;
    }

    auto& screen = *screens_[static_cast<size_t>(tab_)];
    screen.build(root_);
    const Chrome chrome = screen.chrome();
    if (chrome == Chrome::Standard) {
        std::vector<std::string> tabs;
        for (const auto& s : screens_) {
            tabs.emplace_back(s->tab_name());
        }
        draw_tab_bar(root_, tabs, tab_);
        draw_header(root_, screen.title(), screen.subtitle(), screen.subtitle_color(), ctx_.simulate,
                    [&screen](int number) { return screen.pad_color(number); });
    }
    if (chrome != Chrome::None) {
        if (prompt_open_) {
            draw_footer(root_, {{"↵", "OK", true}, {"Bksp", "Delete"}, {"Esc", "Cancel"}});
        } else {
            draw_footer(root_, screen.hints());
        }
    }
    draw_overlays(root_);
}

void Shell::draw_overlays(lv_obj_t* root) {
    const auto& t = theme();
    if (prompt_open_) {
        box(root, 0, 0, kScreenW, kFooterY, t.bar);
        box(root, 8, 30, 304, 92, t.field, t.accent, 8, 2);
        text(root, 18, 38, prompt_title_, t.accent, t.value, 284);
        box(root, 18, 58, 284, 26, t.bg, t.border, 5);
        const std::string shown = prompt_text_;
        const int w = text_width(shown, t.mono);
        const int room = 268;
        lv_obj_t* clip = box(root, 24, 59, room + 4, 24, kNone);
        const int x = w > room ? room - w : 0;
        text(clip, x, (24 - line_height(t.mono)) / 2, shown, t.text, t.mono);
        box(root, 24 + x + w + 1, 63, 7, 15, t.text);
        text(root, 18, 92, prompt_help_, t.dim, t.font, 284);
    }
    if (!toast_text_.empty()) {
        uint32_t bg = t.key_bg;
        uint32_t fg = t.text;
        std::string mark;
        switch (toast_tone_) {
            case Tone::Good: bg = t.out; fg = t.accent_fg; mark = "✓ "; break;
            case Tone::Warn: bg = t.accent; fg = t.accent_fg; mark = "! "; break;
            case Tone::Error: bg = t.error; fg = t.accent_fg; mark = "✕ "; break;
            case Tone::Info: break;
        }
        // The toast takes the footer's place.
        box(root, 0, kFooterY, kScreenW, kFooterH, bg);
        const int any_w = text_width("any key", t.sub);
        text_mid(root, kScreenW - 8 - any_w, kFooterY, kFooterH, "any key", fg, t.sub);
        text_dots(root, 8, kFooterY + (kFooterH - line_height(t.value)) / 2, mark + toast_text_, fg, t.value,
                  kScreenW - 24 - any_w);
    }
}

void Shell::draw_ssh_panel(lv_obj_t* root) {
    const auto& t = theme();
    const bool on = live::Hub::instance().running();
    const int clients = live::Hub::instance().clients();
    box(root, 0, 0, kScreenW, 25, t.bar);
    box(root, 0, 24, kScreenW, 1, t.border);
    text_mid(root, 8, 0, 24, "Open to SSH", t.text, t.title);
    toggle(root, kScreenW - 36, 5, on);
    const std::string state = !on ? "off" : (clients ? std::to_string(clients) + " attached" : "waiting");
    const int sw = text_width(state, t.sub);
    text_mid(root, kScreenW - 44 - sw, 0, 24, state, !on ? t.dim : (clients ? t.out : t.link), t.sub);

    // A command card: label, then the command on one or two lines.
    auto command = [&](int y, int h, const char* label, const std::string& value) {
        box(root, 8, y, 304, h, t.code_bg, t.border, 6);
        text(root, 16, y + 4, label, t.dim, t.label);
        const lv_font_t* f = text_width(value, t.mono) <= 288 ? t.mono : t.mono_s;
        auto* line = text(root, 16, y + 18, value, on ? t.accent : t.muted, f, 288);
        lv_label_set_long_mode(line, LV_LABEL_LONG_MODE_WRAP);
    };
    const bool one_line = text_width(attach_info_.command, t.mono_s) <= 288;
    command(30, 37, "1  ON YOUR LAPTOP", "ssh " + (attach_info_.login.empty() ? "<this device>" : attach_info_.login));
    command(71, one_line ? 37 : 52, attach_info_.first_time ? "2  THEN, JUST THIS ONCE" : "2  THEN TYPE", attach_info_.command);
    if (attach_info_.first_time) {
        text(root, 10, one_line ? 113 : 127, "It adds a short command: next time type rtx", t.soft, t.small, 300);
    } else if (attach_info_.ssh_off) {
        text(root, 10, 113, "SSH server is off. Turn it on once with:", t.warn, t.small, 300);
        text(root, 10, 129, "sudo systemctl enable --now ssh", t.warn, t.mono_s, 300);
    } else if (one_line) {
        text(root, 10, 113, "Shows UART, I2C, SPI, GPIO edges and scripts", t.soft, t.small, 300);
        text(root, 10, 129, "live. Lines typed there go to the open UART.", t.soft, t.small, 300);
    }
    draw_footer(root, {{"Spc", on ? "Turn off" : "Turn on", true}, {"Esc", "Back"}});
}

void Shell::draw_pin_map(lv_obj_t* root) {
    const auto& t = theme();
    static const char* names[] = {"GPIO", "UART", "I2C", "SPI"};
    // Top bar: Pins ‹ MODE ›          TAB release to close
    box(root, 0, 0, kScreenW, 25, t.bar);
    box(root, 0, 24, kScreenW, 1, t.border);
    text_mid(root, 8, 0, 24, "Pins", t.text, t.title);
    int x = 8 + text_width("Pins", t.title) + 7;
    arrow_button(root, x, 4, 15, 16, true, false);
    x += 19;
    box(root, x, 4, 48, 16, t.accent, kNone, 4);
    text_mid(root, x, 4, 16, names[static_cast<int>(pin_map_mode_)], t.accent_fg, t.mono, 48, LV_TEXT_ALIGN_CENTER);
    x += 52;
    arrow_button(root, x, 4, 15, 16, false, false);
    const int rw = text_width("release to close", t.sub);
    text_mid(root, kScreenW - 8 - rw, 0, 24, "release to close", t.dim, t.sub);
    chip(root, kScreenW - 8 - rw - 6 - (text_width("DEL", t.tab) + 8), 5, "DEL", t.accent, t.accent_fg, t.tab, 4, 14);

    // The Grove port sits on its own side of the device (Settings → Grove
    // side), as a column of GND, 5V and its two signal pins.
    const bool grove_left = ctx_.settings.grove_left;
    const int gx = grove_left ? 6 : kScreenW - 6 - 28;
    const int hx = grove_left ? 43 : 8;
    text(root, hx + 4, 28, "FRONT VIEW · EVEN", t.dim, t.label);
    text(root, hx + 206, 28, "ODD ↓", t.dim, t.label, 60, LV_TEXT_ALIGN_RIGHT);
    text(root, gx - 2, 28, "GRV", t.dim, t.label, 32, LV_TEXT_ALIGN_CENTER);

    const auto& order = hw::ext_header_display_order();
    for (int i = 0; i < 14; ++i) {
        const int number = order[static_cast<size_t>(i)];
        const auto cell = pin_map_cell(ctx_, pin_map_mode_, number);
        const int cx = hx + (i % 7) * 39;
        const int cy = 41 + (i / 7) * 46;
        const bool on = i == pin_map_cursor_;
        uint32_t bg = t.field;
        uint32_t bd = kNone;
        uint32_t fg = t.text;
        uint32_t fg2 = t.dim;
        switch (cell.state) {
            case PinCellState::InUse: bg = t.accent; fg = t.accent_fg; fg2 = t.accent_fg; break;
            case PinCellState::Free: bg = t.ok_bg; bd = t.out; fg = t.out; fg2 = t.out; break;
            case PinCellState::NotInMode: bg = t.field; fg = t.muted; fg2 = t.muted; break;
            case PinCellState::Locked: bg = 0x2A2350; bd = 0x5A4A8A; fg = 0xC9B8F0; fg2 = 0xC9B8F0; break;
            case PinCellState::Power: bg = t.bg; bd = t.border; fg = t.text; fg2 = t.dim; break;
        }
        box(root, cx, cy, 35, 43, bg, on ? t.text : bd, 5, on ? 2 : 1);
        text(root, cx, cy + 2, std::to_string(number), fg2, t.small, 35, LV_TEXT_ALIGN_CENTER);
        const lv_font_t* bf = text_width(cell.big, t.strong) > 33 ? t.value : t.strong;
        text(root, cx, cy + 13, cell.big, fg, bf, 35, LV_TEXT_ALIGN_CENTER);
        text(root, cx, cy + 28, cell.role, fg2, t.label, 35, LV_TEXT_ALIGN_CENTER);
    }
    for (int i = 0; i < 4; ++i) {
        const auto cell = grove_cell(ctx_, pin_map_mode_, i);
        const int cy = 41 + i * 23;
        uint32_t bg = t.bg;
        uint32_t bd = t.border;
        uint32_t fg = t.text;
        switch (cell.state) {
            case PinCellState::InUse: bg = t.accent; bd = kNone; fg = t.accent_fg; break;
            case PinCellState::Free: bg = t.ok_bg; bd = t.out; fg = t.out; break;
            case PinCellState::NotInMode: bg = t.field; bd = kNone; fg = t.muted; break;
            case PinCellState::Locked: bg = 0x2A2350; bd = 0x5A4A8A; fg = 0xC9B8F0; break;
            case PinCellState::Power: break;
        }
        box(root, gx, cy, 28, 20, bg, bd, 4);
        const lv_font_t* gf = text_width(cell.big, t.label) > 26 ? t.small : t.label;
        text_mid(root, gx, cy, 20, cell.big, fg, gf, 28, LV_TEXT_ALIGN_CENTER);
    }

    const int number = order[static_cast<size_t>(pin_map_cursor_)];
    const auto cell = pin_map_cell(ctx_, pin_map_mode_, number);
    const int cw = text_width("Change", t.value) + 22;
    text_dots(root, 8, 134 + (14 - line_height(t.value)) / 2, cell.info, t.text, t.value, kScreenW - 24 - cw);
    key_cap(root, kScreenW - 8 - cw, 134, "↵", true);
    text_mid(root, kScreenW - 8 - cw + 21, 134, 14, "Change", t.accent, t.value);

    // Legend.
    box(root, 0, 150, kScreenW, 20, t.bar);
    box(root, 0, 150, kScreenW, 1, t.border);
    struct Item {
        const char* label;
        uint32_t bg;
        uint32_t bd;
    };
    const Item items[] = {{"in use", t.accent, kNone},
                          {"free", t.ok_bg, t.out},
                          {"not in mode", t.field, t.border},
                          {"locked", 0x2A2350, 0x5A4A8A}};
    x = 8;
    for (const auto& item : items) {
        box(root, x, 155, 9, 9, item.bg, item.bd, 2);
        text_mid(root, x + 13, 151, 19, item.label, t.soft, t.sub);
        x += 13 + text_width(item.label, t.sub) + 12;
    }
}

} // namespace ui
