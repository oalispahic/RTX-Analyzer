/*
 * RTX Analyzer - the app shell: tabs, footer, key routing, toast and prompt.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "draw.h"
#include "settings.h"

#include "lvgl.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ui {

struct Key {
    uint32_t code{0};
    bool long_press{false};

    bool is_char() const { return code >= 32 && code < 127; }
    char ch() const { return static_cast<char>(code); }
    bool is(char c) const { return is_char() && (code == static_cast<uint32_t>(c) ||
                                                 (c >= 'a' && c <= 'z' && code == static_cast<uint32_t>(c - 32))); }
};

constexpr uint32_t kKeyUp = LV_KEY_UP;
constexpr uint32_t kKeyDown = LV_KEY_DOWN;
constexpr uint32_t kKeyLeft = LV_KEY_LEFT;
constexpr uint32_t kKeyRight = LV_KEY_RIGHT;
constexpr uint32_t kKeyEnter = LV_KEY_ENTER;
constexpr uint32_t kKeyEsc = LV_KEY_ESC;
constexpr uint32_t kKeyBackspace = LV_KEY_BACKSPACE;
constexpr uint32_t kKeyDelete = LV_KEY_DEL;
constexpr uint32_t kKeyTab = LV_KEY_NEXT;
constexpr uint32_t kKeyBackTab = LV_KEY_PREV;
constexpr uint32_t kKeyHome = LV_KEY_HOME;
constexpr uint32_t kKeyEnd = LV_KEY_END;

class Shell;

struct AppContext {
    core::Settings settings;
    std::string settings_path;
    bool simulate{false};
    std::string python_dir;
    Shell* shell{nullptr};

    void save();
};

enum class Tone {
    Info,
    Good,
    Warn,
    Error,
};

class Screen {
public:
    explicit Screen(AppContext& ctx) : ctx_(ctx) {}
    virtual ~Screen() = default;

    virtual const char* tab_name() const = 0;
    virtual void build(lv_obj_t* root) = 0;
    virtual std::vector<Hint> hints() const = 0;
    virtual bool on_key(const Key& key) = 0;
    virtual void on_tick() {}
    virtual void on_enter() {}
    virtual void on_leave() {}
    // True while the screen edits text: Tab/Esc go to the screen.
    virtual bool captures_keys() const { return false; }

protected:
    void invalidate();
    void toast(const std::string& message, Tone tone = Tone::Info);
    AppContext& ctx_;
};

class Shell {
public:
    explicit Shell(AppContext& ctx);
    ~Shell();

    void start();
    void show_tab(int index);
    int tab() const { return tab_; }
    int tab_count() const { return static_cast<int>(screens_.size()); }
    const char* tab_name(int index) const;

    void invalidate() { dirty_ = true; }
    void toast(const std::string& message, Tone tone = Tone::Info, uint32_t ms = 2200);

    // Single line text prompt drawn over the current screen.
    using PromptDone = std::function<void(const std::string&)>;
    void prompt(const std::string& title, const std::string& initial, const std::string& help, PromptDone done);

    bool handle_key(uint32_t key, bool long_press);
    void handle_release(uint32_t key);
    void tick();
    bool quit_requested() const { return quit_; }
    void request_quit() { quit_ = true; }

    // Scripted key presses for headless screenshots (RTX_TOUR).
    void inject(uint32_t key) { handle_key(key, false); handle_release(key); }
    void render_now();

private:
    void render();
    void draw_overlays(lv_obj_t* root);
    bool prompt_key(const Key& key);
    uint32_t map_arrow_letters(uint32_t code) const;

    AppContext& ctx_;
    std::vector<std::unique_ptr<Screen>> screens_;
    int tab_{0};
    bool dirty_{true};
    bool quit_{false};
    lv_obj_t* root_{nullptr};
    lv_timer_t* timer_{nullptr};
    uint32_t last_tick_{0};

    std::string toast_text_;
    Tone toast_tone_{Tone::Info};
    uint32_t toast_until_{0};
    bool exit_armed_{false};
    uint32_t last_home_esc_{0};

    bool prompt_open_{false};
    std::string prompt_title_;
    std::string prompt_text_;
    std::string prompt_help_;
    PromptDone prompt_done_;
};

} // namespace ui
