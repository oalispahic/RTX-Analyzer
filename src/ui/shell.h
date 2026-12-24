/*
 * RTX Analyzer - the app shell: tabs, footer, key routing, toast and prompt.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "draw.h"
#include "live_hub.h"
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

// What the shell draws around a screen.
enum class Chrome {
    Standard,  // tab bar, title row, footer
    Bare,      // footer only: the screen draws its own top bar
    None,      // nothing: full-screen views such as the console
};

// Modes of the hold-Tab pin map.
enum class PinMapMode {
    Gpio,
    Uart,
    I2c,
    Spi,
};

class Screen {
public:
    explicit Screen(AppContext& ctx) : ctx_(ctx) {}
    virtual ~Screen() = default;

    virtual const char* tab_name() const = 0;
    virtual Chrome chrome() const { return Chrome::Standard; }
    virtual std::string title() const { return tab_name(); }
    virtual std::string subtitle() const { return ""; }
    virtual uint32_t subtitle_color() const { return kNone; }
    // Header pad colour for a header pin (1..14), kNone for the default.
    virtual uint32_t pad_color(int header_number) const;
    virtual PinMapMode pin_map_mode() const { return PinMapMode::Gpio; }
    // The pin map's Enter on a GPIO: show it on this screen. True if handled.
    virtual bool focus_gpio(int) { return false; }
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
    bool pin_map_open() const { return pin_map_open_; }
    void open_pin_map();
    // "Open to SSH" panel (Ctrl+O anywhere): shares the live session with
    // `rtx_analyzer attach` and shows how to connect.
    void open_ssh_panel();
    bool set_live_share(bool on);
    void handle_release(uint32_t key);
    void tick();
    bool quit_requested() const { return quit_; }
    void request_quit() { quit_ = true; }

    // Scripted key presses for headless screenshots (RTX_TOUR).
    void inject(uint32_t key) { handle_key(key, false); handle_release(key); }
    // A key held past the long-press time (no release: the pin map stays up).
    void inject_hold(uint32_t key) { handle_key(key, false); handle_key(key, true); delete_held_ = false; }
    void render_now();

private:
    void render();
    void draw_overlays(lv_obj_t* root);
    bool prompt_key(const Key& key);
    bool pin_map_key(const Key& key);
    void draw_pin_map(lv_obj_t* root);
    void draw_ssh_panel(lv_obj_t* root);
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

    bool pin_map_open_{false};
    PinMapMode pin_map_mode_{PinMapMode::Gpio};
    int pin_map_cursor_{2};   // index in display order (even row 0..6, odd row 7..13)
    bool delete_held_{false};   // Backspace/Delete is down
    bool back_pending_{false};  // its press waits for release or a hold
    bool run_key(const Key& key);
    static bool is_delete(uint32_t code) { return code == kKeyBackspace || code == kKeyDelete; }
    uint32_t pin_map_ticks_{0};  // Tab switches on press; a hold returns here

    bool ssh_panel_open_{false};
    live::AttachInfo attach_info_;
    uint32_t attach_info_at_{0};
    int ssh_clients_{0};

    bool prompt_open_{false};
    std::string prompt_title_;
    std::string prompt_text_;
    std::string prompt_help_;
    PromptDone prompt_done_;
};

} // namespace ui
