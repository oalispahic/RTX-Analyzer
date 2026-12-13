/*
 * RTX Analyzer - GPIO: pin map, per-pin behaviour, voltage & drive, scripts.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "board.h"
#include "gpio.h"
#include "pads.h"
#include "pin_engine.h"
#include "script.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace ui {
namespace {

namespace fs = std::filesystem;
using engine::Behaviour;

enum class View {
    Pins,
    Behaviour,
    Voltage,
    Scripts,
    Editor,
};

const char* kExamplePcs =
    "# blink LED, pulse buzzer on button\n"
    "pin G22 out as led\n"
    "pin G23 in pull=up as btn\n"
    "pin G26 out\n"
    "every 500ms:\n"
    "  toggle led\n"
    "on btn fall debounce=20ms:\n"
    "  pulse G26 high 200ms\n"
    "  log \"button pressed\" btn\n";

const char* kExampleSos =
    "# SOS on G22, then a PWM fade step on G7\n"
    "pin G22 out as led\n"
    "pin G7 pwm 1khz 0%\n"
    "loop:\n"
    "  repeat 3:\n"
    "    pulse led high 150ms\n"
    "    wait 300ms\n"
    "  repeat 3:\n"
    "    pulse led high 450ms\n"
    "    wait 600ms\n"
    "  pwm G7 1khz 60%\n"
    "  wait 1s\n"
    "  pwm G7 1khz 0%\n";

const char* kExamplePy =
    "# MicroPython-style API on the device's Python 3\n"
    "from machine import Pin\n"
    "import utime\n"
    "\n"
    "led = Pin(22, Pin.OUT)\n"
    "btn = Pin(23, Pin.IN, Pin.PULL_UP)\n"
    "\n"
    "for i in range(20):\n"
    "    led.toggle()\n"
    "    print('tick', i, 'btn', btn.value())\n"
    "    utime.sleep_ms(250)\n"
    "led.off()\n";

std::string behaviour_summary(const engine::PinSetup& s) {
    char buffer[64];
    switch (s.behaviour) {
        case Behaviour::Free:
            return "free";
        case Behaviour::Input:
            return std::string("input - pull ") + hw::bias_name(s.pull);
        case Behaviour::Steady:
            return s.level ? "steady HIGH 3.3 V" : "steady LOW 0 V";
        case Behaviour::Blink:
            std::snprintf(buffer, sizeof(buffer), "blink %u ms %d %%", s.period_ms, s.duty);
            return buffer;
        case Behaviour::Pwm:
            std::snprintf(buffer, sizeof(buffer), "pwm %s %d %%", human_hz(s.pwm_hz).c_str(), s.pwm_duty);
            return buffer;
        case Behaviour::Pulse:
            std::snprintf(buffer, sizeof(buffer), "pulse %s %u ms%s", s.level ? "HIGH" : "LOW", s.pulse_ms,
                          s.pulse_repeat ? " rpt" : "");
            return buffer;
        case Behaviour::Follow:
            return std::string("follow ") + hw::gpio_name(s.source_gpio) + (s.invert ? " inv" : "");
        case Behaviour::OnEdge:
            std::snprintf(buffer, sizeof(buffer), "on %s %s: pulse %u ms", hw::gpio_name(s.source_gpio).c_str(),
                          s.edge == hw::Edge::Rising ? "rise" : (s.edge == hw::Edge::Falling ? "fall" : "edge"),
                          s.action_ms);
            return buffer;
    }
    return "";
}

std::string mode_chip(const engine::PinSetup& s) {
    switch (s.behaviour) {
        case Behaviour::Free: return "--";
        case Behaviour::Input: return "IN";
        case Behaviour::Pwm: return "PWM";
        default: return "OUT";
    }
}

class GpioScreen final : public Screen {
public:
    using Screen::Screen;

    const char* tab_name() const override { return "GPIO"; }

    void on_enter() override { ensure_examples(); }

    bool captures_keys() const override { return view_ == View::Editor; }

    void build(lv_obj_t* root) override {
        switch (view_) {
            case View::Pins: build_pins(root); break;
            case View::Behaviour: build_behaviour(root); break;
            case View::Voltage: build_voltage(root); break;
            case View::Scripts: build_scripts(root); break;
            case View::Editor: build_editor(root); break;
        }
    }

    std::vector<Hint> hints() const override {
        switch (view_) {
            case View::Pins:
                return {{LV_SYMBOL_NEW_LINE, "edit", true},
                        {"M", marked_.empty() ? "mark" : "mark+"},
                        {"A", "apply"},
                        {"O", "free"},
                        {"Spc", "toggle"},
                        {"V", "volt"},
                        {"S", "scripts"}};
            case View::Behaviour:
                return {{"1-8", "type"},
                        {LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, "set"},
                        {LV_SYMBOL_NEW_LINE, "edit"},
                        {"A", "apply", true},
                        {"V", "volt"},
                        {"Esc", ""}};
            case View::Voltage:
                return {{LV_SYMBOL_UP LV_SYMBOL_DOWN, "row"},
                        {LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, "set"},
                        {"H/L", "level"},
                        {"A", "apply", true},
                        {"Esc", ""}};
            case View::Scripts:
                return {{LV_SYMBOL_NEW_LINE, "edit"},
                        {"R", engine::ScriptHost::instance().running() ? "stop" : "run", true},
                        {"N", "new"},
                        {"L", "clear log"},
                        {"Esc", ""}};
            case View::Editor:
                return {{"Tab", "indent"}, {"Bksp", "del"}, {"Esc", "save+back"}};
        }
        return {};
    }

    bool on_key(const Key& key) override {
        switch (view_) {
            case View::Pins: return pins_key(key);
            case View::Behaviour: return behaviour_key(key);
            case View::Voltage: return voltage_key(key);
            case View::Scripts: return scripts_key(key);
            case View::Editor: return editor_key(key);
        }
        return false;
    }

    void on_tick() override {
        // Live levels, edge counters and script status.
        if (view_ == View::Editor) {
            return;
        }
        if (++ticks_ % 4 == 0) {
            invalidate();
        }
    }

private:
    engine::PinSetup& draft() { return core::pin_draft(ctx_.settings, gpio()); }
    int gpio() const { return hw::user_gpios()[static_cast<size_t>(selected_)]; }

    // Pins an action applies to: every marked pin, or the one under the cursor.
    std::vector<int> group() const {
        if (marked_.empty()) {
            return {gpio()};
        }
        std::vector<int> out;
        for (int g : hw::user_gpios()) {
            if (marked_.count(g)) {
                out.push_back(g);
            }
        }
        return out;
    }

    std::string group_label() const {
        const auto g = group();
        if (g.size() <= 1) {
            return hw::gpio_with_pin(gpio());
        }
        return hw::gpio_name(gpio()) + " +" + std::to_string(g.size() - 1) + " marked";
    }

    // Copies the edited pin's behaviour to the other marked pins.
    void sync_group() {
        if (marked_.size() < 2 || !marked_.count(gpio())) {
            return;
        }
        const engine::PinSetup lead = draft();
        for (int g : group()) {
            if (g == lead.gpio) {
                continue;
            }
            auto& other = core::pin_draft(ctx_.settings, g);
            const int keep_source = other.source_gpio;
            other = lead;
            other.gpio = g;
            if (other.source_gpio == g) {
                other.source_gpio = keep_source != g ? keep_source : hw::cycle_gpio(g, 1);
            }
        }
    }

    void free_group() {
        std::string freed;
        std::string failed;
        std::string side;
        for (int g : group()) {
            std::string error;
            std::string note;
            if (engine::PinEngine::instance().free_pin(g, error, note)) {
                core::pin_draft(ctx_.settings, g).behaviour = Behaviour::Free;
                freed += (freed.empty() ? "" : " ") + hw::gpio_name(g);
                if (!note.empty()) {
                    side += (side.empty() ? "" : " ") + note;
                }
            } else {
                failed = hw::gpio_name(g) + " " + error;
            }
        }
        ctx_.save();
        if (!failed.empty()) {
            toast(failed, Tone::Error);
        } else if (!side.empty()) {
            toast(freed + " freed, also stopped " + side, Tone::Warn);
        } else {
            toast(freed + " freed (input, no pull)", Tone::Good);
        }
    }

    std::string reserved_reason(int g) const {
        const std::string owner = hw::Gpio::instance().owner(g);
        if (!owner.empty() && owner != "pin" && owner != "pin-watch") {
            return "in use: " + owner;
        }
        return "";
    }

    // ---------------------------------------------------------------- strip
    void strip(lv_obj_t* root, int focus_gpio, int src_gpio = -1) {
        const auto& t = theme();
        draw_pin_strip(root, [&](int number) {
            const auto& pin = hw::ext_header()[static_cast<size_t>(number - 1)];
            if (pin.gpio >= 0 && pin.gpio == focus_gpio) {
                return highlight_style();
            }
            if (pin.gpio >= 0 && pin.gpio == src_gpio) {
                return PinStyle{t.in, 0x000000};
            }
            return usage_style(number);
        });
        box(root, 288, 19, 5, 5, t.out);
        text(root, 295, 16, "out", t.out, t.small);
        box(root, 288, 29, 5, 5, t.in);
        text(root, 295, 26, "in", t.in, t.small);
        // Grove Y/W are G14/G15 in UART mode.
        std::vector<std::pair<std::string, PinStyle>> cells{{"GND", {t.power_bg, t.power_fg}},
                                                            {"5V", {t.power_bg, t.power_fg}},
                                                            {"Y", {t.tile, t.dim}},
                                                            {"W", {t.tile, t.dim}}};
        if (focus_gpio == 14) cells[2].second = highlight_style();
        if (focus_gpio == 15) cells[3].second = highlight_style();
        draw_grove(root, false, cells);
    }

    // ----------------------------------------------------------------- pins
    void build_pins(lv_obj_t* root) {
        const auto& t = theme();
        strip(root, gpio());
        const lv_font_t* f = t.font;
        const int lh = line_height(f);
        box(root, 6, 52, 292, 1, t.border);
        text(root, 9, 42, "PIN", t.dim, t.small);
        text(root, 30, 42, "GPIO", t.dim, t.small);
        text(root, 62, 42, "MODE", t.dim, t.small);
        text(root, 96, 42, marked_.empty() ? "BEHAVIOUR" : "BEHAVIOUR   (" + std::to_string(marked_.size()) + " marked)",
             marked_.empty() ? t.dim : t.pwm, t.small);
        text(root, 262, 42, "LVL", t.dim, t.small);
        const auto& gpios = hw::user_gpios();
        auto& engine = engine::PinEngine::instance();
        auto& gpio_hw = hw::Gpio::instance();
        for (size_t i = 0; i < gpios.size(); ++i) {
            const int g = gpios[i];
            const int y = 54 + static_cast<int>(i) * 11;
            const bool on = static_cast<int>(i) == selected_;
            const auto* pin = hw::header_pin_for_gpio(g);
            const engine::PinSetup& d = core::pin_draft(ctx_.settings, g);
            const bool running = engine.active(g);
            const auto status = engine.status(g);
            const std::string reason = reserved_reason(g);
            if (on) {
                box(root, 6, y, 292, 11, t.accent, kNone, 3);
            }
            const uint32_t fg = on ? t.accent_fg : t.text;
            if (marked_.count(g)) {
                box(root, 1, y + 2, 4, 7, t.pwm, kNone, 1);
            }
            text(root, 9, y + (11 - lh) / 2, pin ? std::to_string(pin->number) : "-", fg, f);
            text(root, 30, y + (11 - lh) / 2, hw::gpio_name(g), fg, f);
            const std::string mode = running || d.behaviour != Behaviour::Free ? mode_chip(d) : "--";
            uint32_t chip_bg = kNone;
            if (mode == "OUT") chip_bg = t.out;
            if (mode == "IN") chip_bg = t.in;
            if (mode == "PWM") chip_bg = t.pwm;
            if (chip_bg != kNone) {
                chip(root, 62, y + 1, mode, chip_bg, 0x000000, t.small, 2, 9);
            } else {
                text(root, 64, y + (11 - lh) / 2, "--", on ? t.accent_fg : t.muted, f);
            }
            std::string behaviour = reason.empty() ? behaviour_summary(d) : reason;
            if (reason.empty() && d.behaviour == Behaviour::Free && pin && pin->alt[0]) {
                behaviour = std::string("free (") + pin->alt + ")";
            }
            if (!status.error.empty()) {
                behaviour = "! " + status.error;
            }
            text(root, 96, y + (11 - lh) / 2, (running ? LV_SYMBOL_PLAY " " : "") + behaviour,
                 on ? t.accent_fg : (running ? t.text : t.dim), f, 162);
            const int level = gpio_hw.claimed(g) ? gpio_hw.read(g) : -1;
            if (level >= 0) {
                chip(root, 262, y + 1, level ? "HI" : "LO", level ? t.out : t.field, level ? 0x000000 : t.text,
                     t.small, 2, 9, 16);
            } else {
                text(root, 264, y + (11 - lh) / 2, "-", on ? t.accent_fg : t.muted, f);
            }
            if (d.behaviour == Behaviour::Input && running) {
                text(root, 280, y + (11 - lh) / 2, std::to_string(status.edges % 1000), on ? t.accent_fg : t.muted,
                     t.small);
            }
        }
    }

    void apply_current() {
        sync_group();
        std::vector<engine::PinSetup> setups;
        std::string names;
        for (int g : group()) {
            if (!reserved_reason(g).empty()) {
                toast(hw::gpio_name(g) + " " + reserved_reason(g), Tone::Error);
                return;
            }
            setups.push_back(core::pin_draft(ctx_.settings, g));
            names += (names.empty() ? "" : " ") + hw::gpio_name(g);
        }
        std::vector<std::string> errors;
        if (engine::PinEngine::instance().apply_group(setups, errors)) {
            toast(names + (setups.size() == 1 && setups[0].behaviour == Behaviour::Free ? " released" : " running"),
                  Tone::Good);
        } else {
            toast(errors.front(), Tone::Error);
        }
        ctx_.save();
    }

    bool common_key(const Key& key) {
        if (key.is('a')) {
            apply_current();
            return true;
        }
        if (key.is('o') || key.code == kKeyDelete) {
            free_group();
            return true;
        }
        if (key.is('v')) {
            view_ = View::Voltage;
            focus_ = 0;
            return true;
        }
        if (key.is('s')) {
            view_ = View::Scripts;
            refresh_scripts();
            return true;
        }
        return false;
    }

    bool pins_key(const Key& key) {
        const int count = static_cast<int>(hw::user_gpios().size());
        switch (key.code) {
            case kKeyUp:
                selected_ = (selected_ - 1 + count) % count;
                return true;
            case kKeyDown:
                selected_ = (selected_ + 1) % count;
                return true;
            case kKeyEnter:
            case kKeyRight:
                if (!marked_.empty() && !marked_.count(gpio())) {
                    const auto& gpios = hw::user_gpios();
                    selected_ = static_cast<int>(std::find(gpios.begin(), gpios.end(), group().front()) - gpios.begin());
                }
                view_ = View::Behaviour;
                focus_ = 0;
                return true;
            case ' ': {
                for (int g : group()) {
                    std::string error;
                    if (!engine::PinEngine::instance().toggle_output(g, error)) {
                        toast(hw::gpio_name(g) + " " + error, Tone::Error);
                    } else {
                        core::pin_draft(ctx_.settings, g) = engine::PinEngine::instance().setup(g);
                    }
                }
                return true;
            }
            default:
                break;
        }
        if (key.is('i')) {
            for (int g : group()) {
                auto& d = core::pin_draft(ctx_.settings, g);
                d.behaviour = Behaviour::Input;
                if (d.pull == hw::Bias::Off) {
                    d.pull = hw::Bias::Up;
                }
            }
            apply_current();
            return true;
        }
        if (key.is('m')) {
            if (key.code == 'M') {
                // Shift+M: mark every free-to-use pin, or clear all marks.
                if (marked_.empty()) {
                    for (int g : hw::user_gpios()) {
                        if (reserved_reason(g).empty()) {
                            marked_.insert(g);
                        }
                    }
                } else {
                    marked_.clear();
                }
            } else if (marked_.count(gpio())) {
                marked_.erase(gpio());
            } else {
                marked_.insert(gpio());
            }
            return true;
        }
        return common_key(key);
    }

    // ------------------------------------------------------------ behaviour
    std::vector<Field> params() {
        auto& d = draft();
        std::vector<Field> list;
        auto ms_field = [&](const char* label, uint32_t& value, const std::vector<uint32_t>& presets) {
            Field f{label, std::to_string(value) + " ms"};
            f.change = [this, &value, presets](int dir) {
                value = cycle_preset(presets, value, dir);
                live_apply();
            };
            f.activate = [this, &value, label] {
                ctx_.shell->prompt(std::string(label) + " (ms)", std::to_string(value), "milliseconds",
                                   [this, &value](const std::string& v) {
                                       value = std::max<uint32_t>(1, parse_number(v, value));
                                       live_apply();
                                   });
            };
            list.push_back(f);
        };
        auto level_field = [&](const char* label, int& level) {
            Field f{label};
            f.options = {"HIGH", "LOW"};
            f.selected = level ? 0 : 1;
            f.change = [this, &level](int) {
                level = level ? 0 : 1;
                live_apply();
            };
            list.push_back(f);
        };
        auto pin_field = [&](const char* label, int& g) {
            Field f{label, hw::gpio_with_pin(g)};
            f.change = [this, &g, &d](int dir) {
                g = hw::cycle_gpio(g, dir);
                if (g == d.gpio) {
                    g = hw::cycle_gpio(g, dir);
                }
                live_apply();
            };
            list.push_back(f);
        };
        const std::vector<uint32_t> times{1, 5, 10, 20, 50, 100, 200, 250, 500, 1000, 2000, 5000, 10000};
        switch (d.behaviour) {
            case Behaviour::Free:
                break;
            case Behaviour::Input: {
                Field pull{"Pull"};
                pull.options = {"OFF", "UP", "DOWN"};
                pull.selected = static_cast<int>(d.pull);
                pull.change = [this, &d](int dir) {
                    d.pull = static_cast<hw::Bias>((static_cast<int>(d.pull) + dir + 3) % 3);
                    live_apply();
                };
                list.push_back(pull);
                const auto status = engine::PinEngine::instance().status(d.gpio);
                Field level{"Level", status.active ? (status.level ? "HIGH" : "LOW") : "apply to watch"};
                list.push_back(level);
                Field edges{"Edges", std::to_string(status.edges)};
                list.push_back(edges);
                break;
            }
            case Behaviour::Steady:
                level_field("Level", d.level);
                list.push_back(Field{"On exit", ctx_.settings.release_on_exit ? "release pin" : "keep level"});
                break;
            case Behaviour::Blink: {
                ms_field("Period", d.period_ms, times);
                Field duty{"Duty", std::to_string(d.duty) + " %"};
                duty.change = [this, &d](int dir) {
                    d.duty = std::clamp(d.duty + dir * 10, 10, 90);
                    live_apply();
                };
                list.push_back(duty);
                level_field("Start", d.level);
                break;
            }
            case Behaviour::Pwm: {
                Field freq{"Freq", human_hz(d.pwm_hz)};
                freq.change = [this, &d](int dir) {
                    d.pwm_hz = cycle_preset<uint32_t>({10, 50, 100, 200, 500, 1000, 2000, 5000}, d.pwm_hz, dir);
                    live_apply();
                };
                freq.activate = [this, &d] {
                    ctx_.shell->prompt("PWM frequency", std::to_string(d.pwm_hz), "1..5000 Hz (software PWM)",
                                       [this, &d](const std::string& v) {
                                           d.pwm_hz = std::clamp<uint32_t>(parse_number(v, d.pwm_hz), 1, 5000);
                                           live_apply();
                                       });
                };
                list.push_back(freq);
                Field duty{"Duty", std::to_string(d.pwm_duty) + " %"};
                duty.change = [this, &d](int dir) {
                    d.pwm_duty = std::clamp(d.pwm_duty + dir * 5, 0, 100);
                    live_apply();
                };
                list.push_back(duty);
                char avg[32];
                std::snprintf(avg, sizeof(avg), "~ %.2f V (RC filter)", 3.3 * d.pwm_duty / 100.0);
                list.push_back(Field{"Average", avg});
                break;
            }
            case Behaviour::Pulse: {
                level_field("Level", d.level);
                ms_field("Width", d.pulse_ms, times);
                Field rep{"Repeat"};
                rep.options = {"ONCE", "EVERY"};
                rep.selected = d.pulse_repeat ? 1 : 0;
                rep.change = [this, &d](int) {
                    d.pulse_repeat = !d.pulse_repeat;
                    live_apply();
                };
                list.push_back(rep);
                if (d.pulse_repeat) {
                    ms_field("Every", d.pulse_every_ms, times);
                }
                break;
            }
            case Behaviour::Follow: {
                pin_field("Source", d.source_gpio);
                Field inv{"Invert"};
                inv.options = {"NO", "YES"};
                inv.selected = d.invert ? 1 : 0;
                inv.change = [this, &d](int) {
                    d.invert = !d.invert;
                    live_apply();
                };
                list.push_back(inv);
                ms_field("Delay", d.delay_ms, {0, 1, 5, 10, 50, 100, 500, 1000});
                break;
            }
            case Behaviour::OnEdge: {
                pin_field("Watch", d.source_gpio);
                Field edge{"Edge"};
                edge.options = {"RISE", "FALL", "BOTH"};
                edge.selected = d.edge == hw::Edge::Rising ? 0 : (d.edge == hw::Edge::Falling ? 1 : 2);
                edge.change = [this, &d](int dir) {
                    static const hw::Edge order[] = {hw::Edge::Rising, hw::Edge::Falling, hw::Edge::Both};
                    int i = d.edge == hw::Edge::Rising ? 0 : (d.edge == hw::Edge::Falling ? 1 : 2);
                    d.edge = order[(i + dir + 3) % 3];
                    live_apply();
                };
                list.push_back(edge);
                level_field("Then", d.level);
                ms_field("Pulse", d.action_ms, times);
                ms_field("Debounce", d.debounce_ms, {0, 1, 5, 10, 20, 50, 100});
                break;
            }
        }
        return list;
    }

    // Edits to a running pin take effect immediately.
    void live_apply() {
        sync_group();
        std::vector<engine::PinSetup> live;
        for (int g : group()) {
            if (engine::PinEngine::instance().active(g)) {
                live.push_back(core::pin_draft(ctx_.settings, g));
            }
        }
        if (!live.empty()) {
            std::vector<std::string> errors;
            if (!engine::PinEngine::instance().apply_group(live, errors)) {
                toast(errors.front(), Tone::Error);
            }
        }
        ctx_.save();
    }

    static std::vector<lv_point_precise_t> square(int x0, int w, int hi, int lo, int period, int duty_pct,
                                                  bool start_high = true) {
        std::vector<lv_point_precise_t> pts;
        int x = 0;
        const int a = start_high ? hi : lo;
        const int b = start_high ? lo : hi;
        pts.push_back({x0, b});
        while (x < w) {
            const int on = std::min(x + period * duty_pct / 100, w);
            pts.push_back({x0 + x, b});
            pts.push_back({x0 + x, a});
            pts.push_back({x0 + on, a});
            pts.push_back({x0 + on, b});
            x += std::max(period, 2);
            pts.push_back({x0 + std::min(x, w), b});
        }
        return pts;
    }

    void draw_wave(lv_obj_t* root, int x, int y, int w) {
        const auto& t = theme();
        const auto& d = draft();
        const int hi = y + 2;
        const int lo = y + 11;
        std::vector<lv_point_precise_t> out;
        std::vector<lv_point_precise_t> src;
        const int shi = y - 10;
        const int slo = y - 4;
        switch (d.behaviour) {
            case Behaviour::Free:
            case Behaviour::Input:
                break;
            case Behaviour::Steady:
                out = {{x, d.level ? hi : lo}, {x + w, d.level ? hi : lo}};
                break;
            case Behaviour::Blink:
                out = square(x, w, hi, lo, 40, d.duty, d.level != 0);
                break;
            case Behaviour::Pwm:
                out = square(x, w, hi, lo, 12, d.pwm_duty);
                break;
            case Behaviour::Pulse: {
                const int a = d.level ? hi : lo;
                const int b = d.level ? lo : hi;
                out = {{x, b}, {x + 30, b}, {x + 30, a}, {x + 70, a}, {x + 70, b}};
                if (d.pulse_repeat) {
                    out.push_back({x + 120, b});
                    out.push_back({x + 120, a});
                    out.push_back({x + 160, a});
                    out.push_back({x + 160, b});
                }
                out.push_back({x + w, b});
                break;
            }
            case Behaviour::Follow: {
                src = {{x, shi}, {x + 40, shi}, {x + 40, slo}, {x + 96, slo}, {x + 96, shi}, {x + 130, shi},
                       {x + 130, slo}, {x + w, slo}};
                const int dl = std::min<int>(static_cast<int>(d.delay_ms / 20), 20);
                auto lvl = [&](bool src_high) { return (src_high != d.invert) ? hi : lo; };
                out = {{x, lvl(true)},        {x + 40 + dl, lvl(true)}, {x + 40 + dl, lvl(false)},
                       {x + 96 + dl, lvl(false)}, {x + 96 + dl, lvl(true)}, {x + 130 + dl, lvl(true)},
                       {x + 130 + dl, lvl(false)}, {x + w, lvl(false)}};
                break;
            }
            case Behaviour::OnEdge: {
                src = {{x, shi}, {x + 60, shi}, {x + 60, slo}, {x + 140, slo}, {x + 140, shi}, {x + w, shi}};
                const bool fall = d.edge != hw::Edge::Rising;
                const bool rise = d.edge != hw::Edge::Falling;
                const int a = d.level ? hi : lo;
                const int b = d.level ? lo : hi;
                out = {{x, b}};
                if (fall) {
                    out.insert(out.end(), {{x + 62, b}, {x + 62, a}, {x + 92, a}, {x + 92, b}});
                }
                if (rise) {
                    out.insert(out.end(), {{x + 142, b}, {x + 142, a}, {x + 172, a}, {x + 172, b}});
                }
                out.push_back({x + w, b});
                break;
            }
        }
        if (!src.empty()) {
            polyline(root, src, t.in, 1);
            text(root, x - 20, shi - 2, "SRC", t.in, t.small);
        }
        if (!out.empty()) {
            polyline(root, out, t.out, 1);
            text(root, x - 20, hi, "OUT", t.muted, t.small);
        }
        box(root, x, lo + 1, w, 1, t.border);
    }

    void build_behaviour(lv_obj_t* root) {
        const auto& t = theme();
        auto& d = draft();
        strip(root, d.gpio, (d.behaviour == Behaviour::Follow || d.behaviour == Behaviour::OnEdge) ? d.source_gpio : -1);
        breadcrumb(root, "Behaviour");
        const bool running = engine::PinEngine::instance().active(d.gpio);
        chip(root, 230, 41, running ? "LIVE" : "DRAFT", running ? t.out : t.field, running ? 0x000000 : t.dim, t.small,
             3, 11);
        const std::string m = mode_chip(d);
        chip(root, 262, 41, m, m == "IN" ? t.in : (m == "PWM" ? t.pwm : (m == "--" ? t.field : t.out)),
             m == "--" ? t.dim : 0x000000, t.small, 3, 11, 36);

        for (int i = 0; i < engine::kBehaviourCount; ++i) {
            const auto b = static_cast<Behaviour>(i);
            const int y = 55 + i * 12;
            const bool on = b == d.behaviour;
            if (on) {
                box(root, 6, y, 84, 11, t.accent, kNone, 1);
            }
            text(root, 9, y + (11 - line_height(t.font)) / 2, std::to_string(i + 1), on ? t.accent_fg : t.muted, t.font);
            text(root, 20, y + (11 - line_height(t.font)) / 2, engine::behaviour_name(b), on ? t.accent_fg : t.text,
                 t.font);
        }
        box(root, 94, 55, 204, 98, kNone, t.border, 2);
        text(root, 99, 57, engine::behaviour_title(d.behaviour), t.accent, t.font, 196);
        auto list = params();
        focus_ = std::clamp(focus_, 0, std::max(0, static_cast<int>(list.size()) - 1));
        if (list.empty()) {
            text(root, 99, 72, "The pin is released (input, no pull).", t.dim, t.small, 196);
            text(root, 99, 84, "Press 2..8 to pick a behaviour, then A.", t.muted, t.small, 196);
        } else {
            draw_form(root, 98, 70, 196, 54, 5, list, focus_, 0, 13);
        }
        draw_wave(root, 118, 136, 176);
        if (!reserved_reason(d.gpio).empty()) {
            text(root, 99, 141, reserved_reason(d.gpio), t.warn, t.small);
        }
    }

    void breadcrumb(lv_obj_t* root, const std::string& page) {
        const auto& t = theme();
        int x = 6;
        text(root, x, 41, "GPIO", t.dim, t.font);
        x += text_width("GPIO", t.font) + 4;
        text(root, x, 41, ">", t.muted, t.font);
        x += 10;
        const std::string pin = group_label();
        text(root, x, 41, pin, t.accent, t.font);
        x += text_width(pin, t.font) + 4;
        text(root, x, 41, ">", t.muted, t.font);
        x += 10;
        text(root, x, 41, page, t.text, t.font);
    }

    bool behaviour_key(const Key& key) {
        auto& d = draft();
        auto list = params();
        const int count = std::max(1, static_cast<int>(list.size()));
        if (key.code >= '1' && key.code < '1' + static_cast<uint32_t>(engine::kBehaviourCount)) {
            d.behaviour = static_cast<Behaviour>(key.code - '1');
            if (d.behaviour == Behaviour::Input && d.pull == hw::Bias::Off) {
                d.pull = hw::Bias::Up;
            }
            if ((d.behaviour == Behaviour::Follow || d.behaviour == Behaviour::OnEdge) && d.source_gpio == d.gpio) {
                d.source_gpio = hw::cycle_gpio(d.gpio, 1);
            }
            focus_ = 0;
            live_apply();
            return true;
        }
        switch (key.code) {
            case kKeyEsc:
                view_ = View::Pins;
                return true;
            case kKeyUp:
                focus_ = (focus_ - 1 + count) % count;
                return true;
            case kKeyDown:
                focus_ = (focus_ + 1) % count;
                return true;
            case kKeyLeft:
            case kKeyRight:
                if (!list.empty() && list[static_cast<size_t>(focus_)].change) {
                    list[static_cast<size_t>(focus_)].change(key.code == kKeyRight ? 1 : -1);
                }
                return true;
            case kKeyEnter:
                if (!list.empty() && list[static_cast<size_t>(focus_)].activate) {
                    list[static_cast<size_t>(focus_)].activate();
                } else {
                    apply_current();
                }
                return true;
            default:
                break;
        }
        return common_key(key);
    }

    // -------------------------------------------------------------- voltage
    void build_voltage(lv_obj_t* root) {
        const auto& t = theme();
        auto& d = draft();
        strip(root, d.gpio);
        breadcrumb(root, "Voltage & drive");
        const bool high = d.level != 0;
        const lv_font_t* f = t.font;
        auto row_label = [&](int row, int y, const char* label) {
            const bool on = focus_ == row;
            if (on) {
                box(root, 6, y, 54, 12, t.accent, kNone, 1);
            }
            text(root, 8, y + (12 - line_height(f)) / 2, label, on ? t.accent_fg : t.dim, f);
        };
        row_label(0, 56, "Level");
        box(root, 66, 58, 100, 8, t.bar, t.link, 3);
        box(root, 67, 59, high ? 65 : 1, 6, t.accent, kNone, 2);
        box(root, 66 + 66, 56, 1, 12, 0xFFFFFF);
        text(root, 172, 56, high ? "3.3 V" : "0 V", t.accent, f);
        segments(root, 222, 55, {"HIGH", "LOW"}, high ? 0 : 1, focus_ == 0, 13);
        text(root, 66, 69, "0 V", t.muted, t.small);
        text(root, 124, 69, "3.3", t.muted, t.small);
        text(root, 154, 69, "5 V", t.muted, t.small);
        text(root, 64, 79, "! 3.3 V max - NOT 5 V tolerant", t.warn, t.small);

        row_label(1, 92, "Drive");
        static const std::vector<std::string> drives{"2", "4", "8", "12", "16"};
        const int di = static_cast<int>(std::find(drives.begin(), drives.end(), std::to_string(drive_ma_)) - drives.begin());
        const int dx = segments(root, 64, 92, drives, di, focus_ == 1);
        text(root, dx + 3, 92 + (12 - line_height(f)) / 2, "mA", t.text, f);
        text(root, dx + 20, 94, drive_note_.empty() ? "whole bank G0-27" : drive_note_, t.muted, t.small, 300 - dx - 20);

        row_label(2, 108, "PWM avg");
        char avg[24];
        std::snprintf(avg, sizeof(avg), "%d %%", d.pwm_duty);
        box(root, 64, 108, 12, 12, t.field, t.border);
        text(root, 64, 108 + (12 - line_height(f)) / 2, "-", t.text, f, 12, LV_TEXT_ALIGN_CENTER);
        text(root, 78, 108 + (12 - line_height(f)) / 2, avg, t.text, f, 34, LV_TEXT_ALIGN_CENTER);
        box(root, 112, 108, 12, 12, t.field, t.border);
        text(root, 112, 108 + (12 - line_height(f)) / 2, "+", t.text, f, 12, LV_TEXT_ALIGN_CENTER);
        box(root, 132, 111, 60, 6, t.bar, t.pwm);
        box(root, 133, 112, std::max(1, 58 * d.pwm_duty / 100), 4, t.pwm);
        char volts[24];
        std::snprintf(volts, sizeof(volts), "~ %.2f V", 3.3 * d.pwm_duty / 100.0);
        text(root, 198, 108 + (12 - line_height(f)) / 2, volts, t.pwm, f);
        text(root, 64, 121, "an average, not a real DC level - add an RC filter", t.muted, t.small, 240);

        row_label(3, 134, "Pull");
        const int px = segments(root, 64, 134, {"UP", "DOWN", "OFF"},
                                d.pull == hw::Bias::Up ? 0 : (d.pull == hw::Bias::Down ? 1 : 2), focus_ == 3);
        text(root, px + 6, 136, "internal ~50 kOhm", t.muted, t.small);
    }

    bool voltage_key(const Key& key) {
        auto& d = draft();
        static const int drives[] = {2, 4, 8, 12, 16};
        auto change = [&](int dir) {
            switch (focus_) {
                case 0:
                    d.level = d.level ? 0 : 1;
                    if (d.behaviour == Behaviour::Free || d.behaviour == Behaviour::Input) {
                        d.behaviour = Behaviour::Steady;
                    }
                    live_apply();
                    break;
                case 1: {
                    int i = 0;
                    while (i < 4 && drives[i] < drive_ma_) {
                        ++i;
                    }
                    i = std::clamp(i + dir, 0, 4);
                    drive_ma_ = drives[i];
                    std::string error;
                    if (hw::write_bank0_drive_ma(drive_ma_, error)) {
                        drive_note_ = error.empty() ? "set for whole bank" : error;
                    } else {
                        drive_note_ = error;
                        toast(error, Tone::Error);
                    }
                    break;
                }
                case 2:
                    d.pwm_duty = std::clamp(d.pwm_duty + dir * 10, 0, 100);
                    if (d.behaviour == Behaviour::Pwm) {
                        live_apply();
                    }
                    ctx_.save();
                    break;
                case 3:
                    d.pull = static_cast<hw::Bias>(dir > 0 ? (d.pull == hw::Bias::Up ? 2 : (d.pull == hw::Bias::Down ? 0 : 1))
                                                           : (d.pull == hw::Bias::Off ? 2 : (d.pull == hw::Bias::Up ? 0 : 1)));
                    // order shown: UP DOWN OFF
                    live_apply();
                    break;
            }
        };
        switch (key.code) {
            case kKeyEsc:
                view_ = View::Behaviour;
                return true;
            case kKeyUp:
                focus_ = (focus_ + 3) % 4;
                return true;
            case kKeyDown:
                focus_ = (focus_ + 1) % 4;
                return true;
            case kKeyLeft:
                change(-1);
                return true;
            case kKeyRight:
                change(1);
                return true;
            default:
                break;
        }
        if (key.is('h') || key.is('l')) {
            d.level = key.is('h') ? 1 : 0;
            if (d.behaviour == Behaviour::Free || d.behaviour == Behaviour::Input) {
                d.behaviour = Behaviour::Steady;
            }
            live_apply();
            return true;
        }
        if (key.is('a')) {
            if (d.behaviour == Behaviour::Free) {
                d.behaviour = Behaviour::Steady;
            }
            apply_current();
            return true;
        }
        return false;
    }

    // -------------------------------------------------------------- scripts
    void ensure_examples() {
        if (examples_checked_) {
            return;
        }
        examples_checked_ = true;
        std::error_code ec;
        const fs::path dir = core::scripts_dir();
        fs::create_directories(dir, ec);
        if (fs::is_empty(dir, ec)) {
            std::ofstream(dir / "blink_btn.pcs") << kExamplePcs;
            std::ofstream(dir / "sos_pwm.pcs") << kExampleSos;
            std::ofstream(dir / "blink.py") << kExamplePy;
        }
        if (drive_ma_ == 0) {
            std::string error;
            drive_ma_ = hw::read_bank0_drive_ma(error);
            if (drive_ma_ < 0) {
                drive_ma_ = 8;
                drive_note_ = error;
            }
        }
        refresh_scripts();
    }

    void refresh_scripts() {
        scripts_.clear();
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(core::scripts_dir(), ec)) {
            const auto ext = entry.path().extension().string();
            if (ext == ".pcs" || ext == ".py") {
                scripts_.push_back(entry.path().filename().string());
            }
        }
        std::sort(scripts_.begin(), scripts_.end());
        script_sel_ = std::clamp(script_sel_, 0, std::max(0, static_cast<int>(scripts_.size()) - 1));
    }

    std::string script_path(const std::string& name) const {
        return (fs::path(core::scripts_dir()) / name).string();
    }

    static std::string read_file(const std::string& path) {
        std::ifstream in(path);
        std::stringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    void build_scripts(lv_obj_t* root) {
        const auto& t = theme();
        auto& host = engine::ScriptHost::instance();
        strip(root, -1);
        text(root, 6, 41, "GPIO", t.dim, t.font);
        text(root, 6 + text_width("GPIO", t.font) + 4, 41, "> Scripts", t.text, t.font);
        text(root, 120, 41, core::scripts_dir(), t.muted, t.small, 178);

        box(root, 6, 55, 120, 98, t.code_bg, kNone, 2);
        const int visible = 8;
        const int scroll = clamp_scroll(script_sel_, 0, visible, static_cast<int>(scripts_.size()));
        for (int i = 0; i < visible && scroll + i < static_cast<int>(scripts_.size()); ++i) {
            const int index = scroll + i;
            const auto& name = scripts_[static_cast<size_t>(index)];
            const int y = 57 + i * 12;
            const bool on = index == script_sel_;
            if (on) {
                box(root, 7, y, 118, 11, t.accent, kNone, 1);
            }
            const bool py = name.size() > 3 && name.substr(name.size() - 3) == ".py";
            chip(root, 9, y + 1, py ? "PY" : "PCS", py ? t.pwm : t.out, 0x000000, t.small, 2, 9, 18);
            text(root, 30, y + (11 - line_height(t.font)) / 2, name, on ? t.accent_fg : t.text, t.font, 92);
            if (host.running() && host.name() == name) {
                text(root, 115, y + (11 - line_height(t.font)) / 2, LV_SYMBOL_PLAY, on ? t.accent_fg : t.out, t.small);
            }
        }
        if (scripts_.empty()) {
            text(root, 10, 60, "no scripts - N for new", t.muted, t.small);
        }

        box(root, 130, 55, 168, 98, kNone, t.border, 2);
        const auto state = host.state();
        std::string st = "idle";
        uint32_t color = t.muted;
        switch (state) {
            case engine::ScriptState::Running: st = "running"; color = t.out; break;
            case engine::ScriptState::Finished: st = "finished"; color = t.dim; break;
            case engine::ScriptState::Failed: st = "error"; color = t.warn; break;
            case engine::ScriptState::Stopped: st = "stopped"; color = t.muted; break;
            case engine::ScriptState::Idle: break;
        }
        text(root, 134, 57, "STATUS", t.dim, t.small);
        text(root, 168, 57, st + (host.name().empty() ? "" : " - " + host.name()), color, t.small, 126);
        std::string sub = host.status_line();
        if (state == engine::ScriptState::Running && host.current_line() > 0) {
            sub = "line " + std::to_string(host.current_line()) + " - tick " + std::to_string(host.ticks());
        }
        text(root, 134, 67, sub, t.muted, t.small, 160);
        int px = 134;
        for (const auto& p : host.pins()) {
            const uint32_t bg = p.mode == "IN" ? t.in : (p.mode == "PWM" ? t.pwm : t.out);
            const std::string label = "G" + std::to_string(p.gpio) + (p.level >= 0 ? (p.level ? "^" : "_") : "");
            const int w = chip(root, px, 78, label, bg, 0x000000, t.small, 2, 9);
            px += w + 2;
            if (px > 280) {
                break;
            }
        }
        const auto log = host.log_tail(6);
        for (size_t i = 0; i < log.size(); ++i) {
            text(root, 134, 90 + static_cast<int>(i) * 10, log[i], i + 1 == log.size() ? t.text : t.muted, t.small, 160);
        }
    }

    bool scripts_key(const Key& key) {
        auto& host = engine::ScriptHost::instance();
        const int count = static_cast<int>(scripts_.size());
        switch (key.code) {
            case kKeyEsc:
                view_ = View::Pins;
                return true;
            case kKeyUp:
                if (count) script_sel_ = (script_sel_ - 1 + count) % count;
                return true;
            case kKeyDown:
                if (count) script_sel_ = (script_sel_ + 1) % count;
                return true;
            case kKeyEnter:
                if (count) open_editor(scripts_[static_cast<size_t>(script_sel_)]);
                return true;
            default:
                break;
        }
        if (key.is('r')) {
            if (host.running()) {
                host.stop();
                toast("script stopped, pins released", Tone::Info);
            } else if (count) {
                run_script(scripts_[static_cast<size_t>(script_sel_)]);
            }
            return true;
        }
        if (key.is('l')) {
            host.clear_log();
            return true;
        }
        if (key.is('n')) {
            ctx_.shell->prompt("New script name", "my_script.pcs", ".pcs = pin script, .py = Python",
                               [this](const std::string& v) {
                                   std::string name;
                                   for (char c : v) {
                                       if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' ||
                                           c == '.') {
                                           name += c;
                                       }
                                   }
                                   if (name.empty()) {
                                       return;
                                   }
                                   if (name.find('.') == std::string::npos) {
                                       name += ".pcs";
                                   }
                                   const auto path = script_path(name);
                                   if (!fs::exists(path)) {
                                       std::ofstream(path) << (name.size() > 3 && name.substr(name.size() - 3) == ".py"
                                                                   ? "from machine import Pin\nimport utime\n\n"
                                                                   : "# my pin script\npin G22 out\n");
                                   }
                                   refresh_scripts();
                                   open_editor(name);
                               });
            return true;
        }
        if (key.code >= '1' && key.code <= '9') {
            return true;
        }
        return common_key(key);
    }

    void run_script(const std::string& name) {
        auto& host = engine::ScriptHost::instance();
        host.set_python_path(ctx_.python_dir);
        std::string error;
        const auto path = script_path(name);
        if (!host.start(path, read_file(path), error)) {
            toast(error, Tone::Error);
        } else {
            toast("running " + name, Tone::Good);
            ctx_.settings.last_script = name;
            ctx_.save();
        }
    }

    // --------------------------------------------------------------- editor
    void open_editor(const std::string& name) {
        editing_ = name;
        lines_.clear();
        std::istringstream in(read_file(script_path(name)));
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            lines_.push_back(line);
        }
        if (lines_.empty()) {
            lines_.emplace_back();
        }
        row_ = col_ = top_ = 0;
        modified_ = false;
        view_ = View::Editor;
        recheck();
    }

    void save_editor() {
        std::ofstream out(script_path(editing_), std::ios::trunc);
        for (size_t i = 0; i < lines_.size(); ++i) {
            out << lines_[i] << "\n";
        }
        modified_ = false;
    }

    bool is_python() const { return editing_.size() > 3 && editing_.substr(editing_.size() - 3) == ".py"; }

    std::string joined() const {
        std::string s;
        for (const auto& l : lines_) {
            s += l + "\n";
        }
        return s;
    }

    void recheck() {
        if (is_python()) {
            check_ = {};
            return;
        }
        check_ = engine::check_pcs(joined());
    }

    struct Token {
        std::string text;
        uint32_t color;
    };

    std::vector<Token> highlight(const std::string& line) const {
        const auto& t = theme();
        std::vector<Token> out;
        static const std::set<std::string> pcs_kw{"pin", "set", "high", "low", "toggle", "pulse", "pwm", "wait",
                                                  "sleep", "log", "print", "every", "on", "when", "loop", "forever",
                                                  "repeat", "if", "else", "stop", "in", "out", "as", "fall", "rise",
                                                  "change"};
        static const std::set<std::string> py_kw{"from", "import", "def", "for", "while", "if", "else", "elif",
                                                 "return", "in", "range", "True", "False", "None", "and", "or", "not",
                                                 "try", "except", "class", "with", "as", "print", "pass", "break"};
        const auto& kw = is_python() ? py_kw : pcs_kw;
        size_t i = 0;
        while (i < line.size()) {
            const char c = line[i];
            if (c == '#') {
                out.push_back({line.substr(i), t.comment});
                break;
            }
            if (c == '"' || c == '\'') {
                size_t j = line.find(c, i + 1);
                j = j == std::string::npos ? line.size() : j + 1;
                out.push_back({line.substr(i, j - i), t.out});
                i = j;
                continue;
            }
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
                size_t j = i;
                while (j < line.size() &&
                       (std::isalnum(static_cast<unsigned char>(line[j])) || line[j] == '_' || line[j] == '%' ||
                        line[j] == '=' || line[j] == '.')) {
                    if (line[j] == '=' || line[j] == '.') {
                        break;
                    }
                    ++j;
                }
                const std::string word = line.substr(i, j - i);
                uint32_t color = t.text;
                if (kw.count(word)) {
                    color = t.accent;
                } else if ((word[0] == 'G' || word[0] == 'g') && word.size() <= 3 && word.size() > 1 &&
                           std::isdigit(static_cast<unsigned char>(word[1]))) {
                    color = t.link;
                } else if (std::isdigit(static_cast<unsigned char>(word[0]))) {
                    color = t.pwm;
                }
                out.push_back({word, color});
                i = j;
                continue;
            }
            out.push_back({std::string(1, c), t.text});
            ++i;
        }
        return out;
    }

    void build_editor(lv_obj_t* root) {
        const auto& t = theme();
        const lv_font_t* f = t.small;
        const int lh = std::max(9, line_height(f) - 1);
        text(root, 6, 16, editing_ + (modified_ ? " *" : ""), t.accent, t.font, 200);
        std::string info = "Ln " + std::to_string(row_ + 1) + " Col " + std::to_string(col_ + 1);
        text(root, 210, 16, info, t.dim, t.small, 104, LV_TEXT_ALIGN_RIGHT);

        const int top_y = 29;
        const int bottom = 142;
        const int visible = (bottom - top_y) / lh;
        if (row_ < top_) top_ = row_;
        if (row_ >= top_ + visible) top_ = row_ - visible + 1;
        box(root, 4, top_y - 1, 312, visible * lh + 2, t.code_bg, kNone, 2);
        const int char_w = std::max(1, text_width("0", f));
        const int text_x = 24;
        const int max_chars = (314 - text_x) / char_w;
        const int hscroll = col_ >= max_chars ? col_ - max_chars + 1 : 0;
        const int run_line = engine::ScriptHost::instance().running() &&
                                     engine::ScriptHost::instance().name() == editing_
                                 ? engine::ScriptHost::instance().current_line()
                                 : -1;
        for (int i = 0; i < visible && top_ + i < static_cast<int>(lines_.size()); ++i) {
            const int index = top_ + i;
            const int y = top_y + i * lh;
            const bool err = !check_.ok && check_.line == index + 1;
            if (index == row_) {
                box(root, 5, y, 310, lh, t.field);
            }
            if (err) {
                box(root, 5, y, 3, lh, t.warn);
            }
            text(root, 6, y, std::to_string(index + 1), index + 1 == run_line ? t.accent : (err ? t.warn : t.muted), f, 16,
                 LV_TEXT_ALIGN_RIGHT);
            std::string line = lines_[static_cast<size_t>(index)];
            int x = text_x;
            int consumed = 0;
            for (const auto& tok : highlight(line)) {
                std::string piece = tok.text;
                // Horizontal scroll for long lines.
                if (consumed + static_cast<int>(piece.size()) <= hscroll) {
                    consumed += static_cast<int>(piece.size());
                    continue;
                }
                if (consumed < hscroll) {
                    piece = piece.substr(static_cast<size_t>(hscroll - consumed));
                    consumed = hscroll;
                }
                if (x > 314) {
                    break;
                }
                text(root, x, y, piece, tok.color, f);
                x += text_width(piece, f);
                consumed += static_cast<int>(piece.size());
            }
            if (index == row_) {
                const std::string before =
                    line.substr(static_cast<size_t>(hscroll), static_cast<size_t>(std::max(0, col_ - hscroll)));
                const int cx = text_x + text_width(before, f);
                box(root, cx, y, 1, lh, t.accent);
            }
        }
        if (!check_.ok) {
            text(root, 6, 145, "line " + std::to_string(check_.line) + ": " + check_.message, t.warn, t.small, 308);
        } else if (!is_python()) {
            text(root, 6, 145, "ok - " + std::to_string(check_.pins.size()) + " pins. Esc saves; run with R in the list",
                 t.dim, t.small, 308);
        } else {
            text(root, 6, 145, "Python 3: from machine import Pin, PWM, I2C, SPI; import utime", t.dim, t.small, 308);
        }
    }

    bool editor_key(const Key& key) {
        auto& line = lines_[static_cast<size_t>(row_)];
        col_ = std::min(col_, static_cast<int>(line.size()));
        switch (key.code) {
            case kKeyEsc:
                save_editor();
                recheck();
                refresh_scripts();
                view_ = View::Scripts;
                if (!check_.ok) {
                    toast("saved - line " + std::to_string(check_.line) + ": " + check_.message, Tone::Warn);
                } else {
                    toast("saved " + editing_, Tone::Good);
                }
                return true;
            case kKeyUp:
                if (row_ > 0) --row_;
                return true;
            case kKeyDown:
                if (row_ + 1 < static_cast<int>(lines_.size())) ++row_;
                return true;
            case kKeyLeft:
                if (col_ > 0) {
                    --col_;
                } else if (row_ > 0) {
                    --row_;
                    col_ = static_cast<int>(lines_[static_cast<size_t>(row_)].size());
                }
                return true;
            case kKeyRight:
                if (col_ < static_cast<int>(line.size())) {
                    ++col_;
                } else if (row_ + 1 < static_cast<int>(lines_.size())) {
                    ++row_;
                    col_ = 0;
                }
                return true;
            case kKeyHome:
                col_ = 0;
                return true;
            case kKeyEnd:
                col_ = static_cast<int>(line.size());
                return true;
            case kKeyTab:
                line.insert(static_cast<size_t>(col_), "  ");
                col_ += 2;
                edited();
                return true;
            case kKeyEnter: {
                const std::string rest = line.substr(static_cast<size_t>(col_));
                line.erase(static_cast<size_t>(col_));
                size_t indent = 0;
                while (indent < line.size() && line[indent] == ' ') ++indent;
                std::string prefix(indent, ' ');
                if (!line.empty() && line.back() == ':') {
                    prefix += is_python() ? "    " : "  ";
                }
                lines_.insert(lines_.begin() + row_ + 1, prefix + rest);
                ++row_;
                col_ = static_cast<int>(prefix.size());
                edited();
                return true;
            }
            case kKeyBackspace:
                if (col_ > 0) {
                    line.erase(static_cast<size_t>(col_ - 1), 1);
                    --col_;
                } else if (row_ > 0) {
                    auto& prev = lines_[static_cast<size_t>(row_ - 1)];
                    col_ = static_cast<int>(prev.size());
                    prev += line;
                    lines_.erase(lines_.begin() + row_);
                    --row_;
                }
                edited();
                return true;
            case kKeyDelete:
                if (col_ < static_cast<int>(line.size())) {
                    line.erase(static_cast<size_t>(col_), 1);
                } else if (row_ + 1 < static_cast<int>(lines_.size())) {
                    line += lines_[static_cast<size_t>(row_ + 1)];
                    lines_.erase(lines_.begin() + row_ + 1);
                }
                edited();
                return true;
            default:
                break;
        }
        if (key.is_char()) {
            line.insert(static_cast<size_t>(col_), 1, key.ch());
            ++col_;
            edited();
            return true;
        }
        return false;
    }

    void edited() {
        modified_ = true;
        recheck();
    }

    View view_{View::Pins};
    std::set<int> marked_;
    int selected_{2};
    int focus_{0};
    int ticks_{0};
    int drive_ma_{0};
    std::string drive_note_;
    bool examples_checked_{false};
    std::vector<std::string> scripts_;
    int script_sel_{0};
    std::string editing_;
    std::vector<std::string> lines_;
    int row_{0};
    int col_{0};
    int top_{0};
    bool modified_{false};
    engine::ParseResult check_;
};

} // namespace

std::unique_ptr<Screen> make_gpio_screen(AppContext& ctx) {
    return std::make_unique<GpioScreen>(ctx);
}

} // namespace ui
