/*
 * RTX Analyzer - the app shell.
 *
 * SPDX-License-Identifier: MIT
 */

#include "shell.h"

#include "screens/screens.h"
#include "script.h"

#include <algorithm>

namespace ui {

void AppContext::save() {
    std::string error;
    if (!core::save_settings(settings_path, settings, error) && shell) {
        shell->toast(error, Tone::Error);
    }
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
    if (prompt_open_) {
        return prompt_key(key);
    }
    auto& screen = *screens_[static_cast<size_t>(tab_)];
    if (long_press) {
        if (code == kKeyEsc && tab_ == 0 && exit_armed_) {
            quit_ = true;
        }
        return true;
    }
    if (!screen.captures_keys()) {
        if (code == kKeyTab) {
            show_tab(tab_ + 1);
            return true;
        }
        if (code == kKeyBackTab) {
            show_tab(tab_ - 1);
            return true;
        }
    }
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

void Shell::handle_release(uint32_t key) {
    key = map_arrow_letters(key);
    if (key == kKeyEsc && exit_armed_) {
        exit_armed_ = false;
    }
}

void Shell::tick() {
    const uint32_t now = lv_tick_get();
    if (now - last_tick_ >= 50) {
        last_tick_ = now;
        engine::ScriptHost::instance().poll();
        screens_[static_cast<size_t>(tab_)]->on_tick();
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

    std::vector<std::string> tabs;
    for (const auto& s : screens_) {
        tabs.emplace_back(s->tab_name());
    }
    auto& screen = *screens_[static_cast<size_t>(tab_)];
    screen.build(root_);
    draw_tab_bar(root_, tabs, tab_, ctx_.simulate ? "SIM" : "RTX");
    if (prompt_open_) {
        draw_footer(root_, {{LV_SYMBOL_NEW_LINE, "ok", true}, {"Bksp", "del"}, {"Esc", "cancel"}});
    } else {
        draw_footer(root_, screen.hints());
    }
    draw_overlays(root_);
}

void Shell::draw_overlays(lv_obj_t* root) {
    const auto& t = theme();
    if (prompt_open_) {
        box(root, 10, 52, 300, 62, t.bar, t.accent, 2);
        text(root, 16, 55, prompt_title_, t.accent, t.font, 288);
        box(root, 16, 70, 288, 16, t.field, t.link);
        const std::string shown = prompt_text_ + "_";
        const int w = text_width(shown, t.font);
        const int x = w > 280 ? 20 - (w - 280) : 20;
        lv_obj_t* clip = box(root, 17, 71, 286, 14, kNone);
        text(clip, x - 17, (14 - line_height(t.font)) / 2, shown, t.text, t.font);
        text(root, 16, 90, prompt_help_, t.muted, t.small, 288);
    }
    if (!toast_text_.empty()) {
        uint32_t bg = t.bar;
        uint32_t fg = t.text;
        switch (toast_tone_) {
            case Tone::Good: bg = t.out; fg = 0x000000; break;
            case Tone::Warn: bg = t.accent; fg = 0x000000; break;
            case Tone::Error: bg = t.warn; fg = 0x000000; break;
            case Tone::Info: break;
        }
        const int w = std::min(text_width(toast_text_, t.font) + 12, kScreenW - 8);
        const int x = (kScreenW - w) / 2;
        box(root, x, kFooterY - 17, w, 15, bg, t.border, 2);
        text(root, x + 6, kFooterY - 17 + (15 - line_height(t.font)) / 2, toast_text_, fg, t.font, w - 12);
    }
}

} // namespace ui
