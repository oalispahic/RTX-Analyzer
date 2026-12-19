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

    std::string title() const override {
        switch (view_) {
            case View::Pins: return "GPIO pins";
            case View::Behaviour:
            case View::Voltage: return hw::gpio_name(gpio());
            case View::Scripts: return "Scripts";
            case View::Editor: return editing_ + (modified_ ? " *" : "");
        }
        return "GPIO";
    }
    std::string subtitle() const override {
        switch (view_) {
            case View::Pins: {
                if (!marked_.empty()) {
                    return std::to_string(marked_.size()) + " marked";
                }
                int running = 0;
                for (int g : hw::user_gpios()) {
                    if (engine::PinEngine::instance().active(g)) ++running;
                }
                return running ? std::to_string(running) + " running" : "9 header pins";
            }
            case View::Behaviour:
            case View::Voltage: {
                const auto* pin = hw::header_pin_for_gpio(gpio());
                std::string head = pin ? "pin " + std::to_string(pin->number) : std::string();
                if (marked_.size() > 1 && marked_.count(gpio())) {
                    head += " +" + std::to_string(marked_.size() - 1);
                }
                return head + (view_ == View::Behaviour ? " · Behaviour" : " · Voltage & drive");
            }
            case View::Scripts:
                return std::to_string(scripts_.size()) + " file" + (scripts_.size() == 1 ? "" : "s");
            case View::Editor: {
                auto& host = engine::ScriptHost::instance();
                if (host.running() && host.name() == editing_) {
                    return "● running";
                }
                if (!check_.ok) {
                    return "line " + std::to_string(check_.line) + ": " + check_.message;
                }
                return "Ln " + std::to_string(row_ + 1) + " · Col " + std::to_string(col_ + 1);
            }
        }
        return "";
    }
    uint32_t subtitle_color() const override {
        const auto& t = theme();
        switch (view_) {
            case View::Pins: return marked_.empty() ? kNone : t.pwm;
            case View::Editor: {
                auto& host = engine::ScriptHost::instance();
                if (host.running() && host.name() == editing_) return t.out;
                return check_.ok ? kNone : t.warn;
            }
            default: return kNone;
        }
    }
    uint32_t pad_color(int number) const override {
        const auto& t = theme();
        const int g = hw::ext_header()[static_cast<size_t>(number - 1)].gpio;
        if (g >= 0 && (view_ == View::Behaviour || view_ == View::Voltage || view_ == View::Pins)) {
            if (g == gpio()) return t.accent;
            if (marked_.count(g)) return t.pwm;
        }
        return usage_color(number);
    }
    bool focus_gpio(int g) override {
        const auto& gpios = hw::user_gpios();
        auto it = std::find(gpios.begin(), gpios.end(), g);
        if (it == gpios.end()) {
            return false;
        }
        selected_ = static_cast<int>(it - gpios.begin());
        view_ = View::Pins;
        return true;
    }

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
                return {{"↵", "Edit", true}, {"M", "Mark"}, {"A", "Apply"}, {"V", "Volt"}, {"S", "Scripts"}};
            case View::Behaviour:
                if (editing_param_) {
                    return {{"‹ ›", "Value", true}, {"↑↓", "Param"}, {"E", "Type"}, {"↵", "Done"}, {"Esc", "Done"}};
                }
                return {{"‹ ›", "Type"}, {"↵", "Edit", true}, {"A", "Apply"}, {"V", "Voltage"}, {"Esc", "Pins"}};
            case View::Voltage:
                return {{"↑↓", "Row"}, {"‹ ›", "Set"}, {"A", "Apply", true}, {"Esc", "Back"}};
            case View::Scripts:
                return {{"↵", "Edit"},
                        {"R", engine::ScriptHost::instance().running() ? "Stop" : "Run", true},
                        {"N", "New"},
                        {"Esc", "Pins"}};
            case View::Editor:
                return {{"↑↓", "Line"}, {"Tab", "Indent"}, {"Esc", "Save"}};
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

    // ----------------------------------------------------------------- pins
    void build_pins(lv_obj_t* root) {
        const auto& t = theme();
        const auto& gpios = hw::user_gpios();
        auto& engine = engine::PinEngine::instance();
        auto& gpio_hw = hw::Gpio::instance();
        const int count = static_cast<int>(gpios.size());
        constexpr int kVisible = 4;
        pins_top_ = clamp_scroll(selected_, pins_top_, kVisible, count);
        const int top = kContentY + 1;
        for (int row = 0; row < kVisible && pins_top_ + row < count; ++row) {
            const int i = pins_top_ + row;
            const int g = gpios[static_cast<size_t>(i)];
            const int y = top + row * 25;
            const bool on = i == selected_;
            const auto* pin = hw::header_pin_for_gpio(g);
            const engine::PinSetup& d = core::pin_draft(ctx_.settings, g);
            const bool running = engine.active(g);
            const auto status = engine.status(g);
            const std::string reason = reserved_reason(g);
            card(root, 8, y, 276, 23, on, 6);
            if (marked_.count(g)) {
                box(root, 8, y + 3, 3, 17, t.pwm, kNone, 2);
            }
            // Header number chip.
            box(root, 15, y + 3, 20, 17, on ? t.accent : t.btn, kNone, 4);
            text_mid(root, 15, y + 3, 17, pin ? std::to_string(pin->number) : "-", on ? t.accent_fg : t.text, t.mono,
                     20, LV_TEXT_ALIGN_CENTER);
            text_mid(root, 40, y, 23, hw::gpio_name(g), t.text, t.strong);
            const std::string mode = running || d.behaviour != Behaviour::Free ? mode_chip(d) : "--";
            uint32_t chip_bg = kNone;
            if (mode == "OUT") chip_bg = t.out;
            if (mode == "IN") chip_bg = t.in;
            if (mode == "PWM") chip_bg = t.pwm;
            if (chip_bg != kNone) {
                chip(root, 76, y + 5, mode, chip_bg, t.accent_fg, t.mono_s, 4, 14, 32, 4);
            } else {
                text_mid(root, 76, y, 23, "—", t.dim, t.value, 32, LV_TEXT_ALIGN_CENTER);
            }
            std::string behaviour = reason.empty() ? behaviour_summary(d) : reason;
            if (reason.empty() && d.behaviour == Behaviour::Free && pin && pin->alt[0]) {
                behaviour = std::string("free · ") + pin->alt;
            }
            if (!status.error.empty()) {
                behaviour = "! " + status.error;
            }
            if (running && d.behaviour == Behaviour::Input) {
                behaviour += " · " + std::to_string(status.edges % 10000) + " edges";
            }
            text_dots(root, 114, y + (23 - line_height(t.value)) / 2, (running ? "▶ " : "") + behaviour,
                      running ? t.text : t.soft, t.value, 140);
            const int level = gpio_hw.claimed(g) ? gpio_hw.read(g) : -1;
            text_mid(root, 256, y, 23, level < 0 ? "–" : (level ? "HI" : "LO"), level > 0 ? t.out : t.accent, t.mono,
                     24, LV_TEXT_ALIGN_CENTER);
        }
        scroll_bar(root, 290, top, 98, pins_top_, kVisible, count);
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

    void draw_wave(lv_obj_t* root, int x, int y, int w) {
        const auto& t = theme();
        const auto& d = draft();
        const int hi = y + 2;
        const int lo = y + 20;
        std::vector<lv_point_precise_t> out;
        std::vector<lv_point_precise_t> src;
        auto P = [](int px, int py) { return lv_point_precise_t{static_cast<float>(px), static_cast<float>(py)}; };
        const int shi = y - 1;
        const int slo = y + 7;
        switch (d.behaviour) {
            case Behaviour::Free:
                break;
            case Behaviour::Input: {
                const auto status = engine::PinEngine::instance().status(d.gpio);
                const int level = status.active ? status.level : -1;
                if (level >= 0) {
                    out = {P(x, level ? hi : lo), P(x + w, level ? hi : lo)};
                }
                break;
            }
            case Behaviour::Steady:
                out = {P(x, d.level ? hi : lo), P(x + w, d.level ? hi : lo)};
                break;
            case Behaviour::Blink:
                out = square_wave(x, w, hi, lo, 43, d.duty, d.level != 0);
                break;
            case Behaviour::Pwm:
                out = square_wave(x, w, hi, lo, 16, d.pwm_duty);
                break;
            case Behaviour::Pulse: {
                const int a = d.level ? hi : lo;
                const int b = d.level ? lo : hi;
                out = {P(x, b), P(x + 40, b), P(x + 40, a), P(x + 90, a), P(x + 90, b)};
                if (d.pulse_repeat) {
                    out.insert(out.end(), {P(x + 170, b), P(x + 170, a), P(x + 220, a), P(x + 220, b)});
                }
                out.push_back(P(x + w, b));
                break;
            }
            case Behaviour::Follow: {
                src = {P(x, shi), P(x + 60, shi), P(x + 60, slo), P(x + 150, slo), P(x + 150, shi), P(x + 210, shi),
                       P(x + 210, slo), P(x + w, slo)};
                const int dl = std::min<int>(static_cast<int>(d.delay_ms / 20), 20);
                auto lvl = [&](bool src_high) { return (src_high != d.invert) ? hi + 9 : lo; };
                out = {P(x, lvl(true)),         P(x + 60 + dl, lvl(true)),  P(x + 60 + dl, lvl(false)),
                       P(x + 150 + dl, lvl(false)), P(x + 150 + dl, lvl(true)), P(x + 210 + dl, lvl(true)),
                       P(x + 210 + dl, lvl(false)), P(x + w, lvl(false))};
                break;
            }
            case Behaviour::OnEdge: {
                src = {P(x, shi), P(x + 80, shi), P(x + 80, slo), P(x + 200, slo), P(x + 200, shi), P(x + w, shi)};
                const bool fall = d.edge != hw::Edge::Rising;
                const bool rise = d.edge != hw::Edge::Falling;
                const int a = d.level ? hi + 9 : lo;
                const int b = d.level ? lo : hi + 9;
                out = {P(x, b)};
                if (fall) {
                    out.insert(out.end(), {P(x + 82, b), P(x + 82, a), P(x + 122, a), P(x + 122, b)});
                }
                if (rise) {
                    out.insert(out.end(), {P(x + 202, b), P(x + 202, a), P(x + 242, a), P(x + 242, b)});
                }
                out.push_back(P(x + w, b));
                break;
            }
        }
        if (!src.empty()) {
            polyline(root, src, t.in, 2);
        }
        if (!out.empty()) {
            polyline(root, out, t.out, 2);
        }
        box(root, x, lo + 3, w, 1, t.border);
    }

    void build_behaviour(lv_obj_t* root) {
        const auto& t = theme();
        auto& d = draft();
        const int top = kContentY + 1;
        // ‹ Blink ›
        arrow_button(root, 8, top, 24, 24, true, !editing_param_);
        arrow_button(root, kScreenW - 8 - 24, top, 24, 24, false, !editing_param_);
        std::string name = engine::behaviour_name(d.behaviour);
        for (size_t i = 1; i < name.size(); ++i) {
            name[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i])));
        }
        if (d.behaviour == Behaviour::OnEdge) name = "On edge";
        const bool running = engine::PinEngine::instance().active(d.gpio);
        text_mid(root, 36, top, 24, name, t.text, t.big, 248, LV_TEXT_ALIGN_CENTER);
        if (running) {
            chip(root, kScreenW - 8 - 24 - 6 - 34, top + 5, "LIVE", t.ok_bg, t.out, t.mono_s, 4, 14, 34);
        }
        // Type dots.
        const int n = engine::kBehaviourCount;
        const int active = static_cast<int>(d.behaviour);
        const int dots_w = (n - 1) * 9 + 14;
        int dx = (kScreenW - dots_w) / 2;
        for (int i = 0; i < n; ++i) {
            if (i == active) {
                box(root, dx, top + 29, 14, 5, t.accent, kNone, 3);
                dx += 18;
            } else {
                box(root, dx, top + 29, 5, 5, t.key_bg, kNone, 3);
                dx += 9;
            }
        }

        // Parameters in up to three columns.
        auto list = params();
        const int cy = top + 38;
        box(root, 8, cy, 304, 31, t.field, kNone, 7);
        if (!reserved_reason(d.gpio).empty()) {
            text_mid(root, 16, cy, 31, reserved_reason(d.gpio), t.warn, t.value, 288);
        } else if (list.empty()) {
            text_mid(root, 16, cy, 31, "Released · input, no pull. ‹ › picks a behaviour.", t.dim, t.font, 288);
        } else {
            focus_ = std::clamp(focus_, 0, static_cast<int>(list.size()) - 1);
            const int cols = std::min(3, static_cast<int>(list.size()));
            param_left_ = clamp_scroll(focus_, param_left_, cols, static_cast<int>(list.size()));
            const int cw = 304 / cols;
            for (int c = 0; c < cols; ++c) {
                const int index = param_left_ + c;
                const auto& f = list[static_cast<size_t>(index)];
                const bool on = index == focus_;
                const int x = 8 + c * cw;
                std::string value = f.value;
                if (!f.options.empty() && f.selected >= 0 && f.selected < static_cast<int>(f.options.size())) {
                    value = f.options[static_cast<size_t>(f.selected)];
                }
                if (on && editing_param_) {
                    box(root, x + 2, cy + 2, cw - 4, 27, t.field_hi, t.accent, 6, 2);
                    text_mid(root, x + 5, cy + 2, 16, "‹", t.accent, t.value);
                    text_mid(root, x + cw - 12, cy + 2, 16, "›", t.accent, t.value);
                }
                const lv_font_t* vf = text_width(value, t.mono_l) <= cw - 22 ? t.mono_l : t.mono;
                text(root, x, cy + 1, value, on ? t.accent : t.text, vf, cw, LV_TEXT_ALIGN_CENTER);
                text(root, x, cy + 17, upper(f.label), on ? t.accent : t.dim, t.label, cw, LV_TEXT_ALIGN_CENTER);
            }
            if (static_cast<int>(list.size()) > cols) {
                scroll_thumb(root, 8 + 4, cy + 29, 296, param_left_, cols, static_cast<int>(list.size()));
            }
        }
        draw_wave(root, 8, cy + 36, 304);
    }

    bool behaviour_key(const Key& key) {
        auto& d = draft();
        auto list = params();
        const int count = std::max(1, static_cast<int>(list.size()));
        auto set_type = [&](Behaviour b) {
            d.behaviour = b;
            if (d.behaviour == Behaviour::Input && d.pull == hw::Bias::Off) {
                d.pull = hw::Bias::Up;
            }
            if ((d.behaviour == Behaviour::Follow || d.behaviour == Behaviour::OnEdge) && d.source_gpio == d.gpio) {
                d.source_gpio = hw::cycle_gpio(d.gpio, 1);
            }
            focus_ = 0;
            param_left_ = 0;
            editing_param_ = false;
            live_apply();
        };
        if (key.code >= '1' && key.code < '1' + static_cast<uint32_t>(engine::kBehaviourCount)) {
            set_type(static_cast<Behaviour>(key.code - '1'));
            return true;
        }
        switch (key.code) {
            case kKeyEsc:
                if (editing_param_) {
                    editing_param_ = false;
                } else {
                    view_ = View::Pins;
                }
                return true;
            case kKeyUp:
                focus_ = (focus_ - 1 + count) % count;
                return true;
            case kKeyDown:
                focus_ = (focus_ + 1) % count;
                return true;
            case kKeyLeft:
            case kKeyRight: {
                const int dir = key.code == kKeyRight ? 1 : -1;
                if (editing_param_) {
                    if (!list.empty() && list[static_cast<size_t>(focus_)].change) {
                        list[static_cast<size_t>(focus_)].change(dir);
                    }
                } else {
                    set_type(static_cast<Behaviour>((static_cast<int>(d.behaviour) + dir + engine::kBehaviourCount) %
                                                    engine::kBehaviourCount));
                }
                return true;
            }
            case kKeyEnter:
                if (!list.empty() && list[static_cast<size_t>(focus_)].change) {
                    editing_param_ = !editing_param_;
                } else {
                    apply_current();
                }
                return true;
            default:
                break;
        }
        if (key.is('e') && !list.empty() && list[static_cast<size_t>(focus_)].activate) {
            list[static_cast<size_t>(focus_)].activate();
            return true;
        }
        return common_key(key);
    }

    // -------------------------------------------------------------- voltage
    void build_voltage(lv_obj_t* root) {
        const auto& t = theme();
        auto& d = draft();
        const bool high = d.level != 0;
        const int top = kContentY + 1;
        // Rows: level, drive, pull, PWM average, then the 3.3 V banner.
        const int first = focus_ == 3 ? 1 : 0;
        static const std::vector<std::string> drives{"2", "4", "8", "12", "16"};
        const int di = static_cast<int>(std::find(drives.begin(), drives.end(), std::to_string(drive_ma_)) - drives.begin());
        for (int slot = 0; slot < 4; ++slot) {
            const int item = first + slot;
            const int y = top + slot * 25;
            const bool on = item == focus_;
            switch (item) {
                case 0: {
                    form_label(root, 8, y, 22, "Level", on, 70);
                    segments(root, 78, y, {"High", "Low"}, high ? 0 : 1, on, 22, t.value, 10);
                    text_mid(root, 200, y, 22, high ? "3.3 V" : "0 V", t.accent, t.mono_xl, 112, LV_TEXT_ALIGN_RIGHT);
                    break;
                }
                case 1: {
                    form_label(root, 8, y, 22, "Drive", on, 70);
                    const int ex = segments(root, 78, y, drives, di, on, 22, t.value, 6);
                    text_mid(root, ex + 6, y, 22, "mA", t.soft, t.value);
                    text_dots(root, ex + 30, y + (22 - line_height(t.font)) / 2,
                              drive_note_.empty() ? "whole bank" : drive_note_, t.dim, t.font, 312 - ex - 30);
                    break;
                }
                case 2: {
                    form_label(root, 8, y, 22, "Pull", on, 70);
                    segments(root, 78, y, {"Up", "Down", "Off"},
                             d.pull == hw::Bias::Up ? 0 : (d.pull == hw::Bias::Down ? 1 : 2), on, 22, t.value, 9);
                    text_mid(root, 230, y, 22, "≈ 50 kΩ", t.soft, t.value, 82, LV_TEXT_ALIGN_RIGHT);
                    break;
                }
                case 3: {
                    form_label(root, 8, y, 22, "PWM avg", on, 70);
                    char avg[24];
                    std::snprintf(avg, sizeof(avg), "%d %%", d.pwm_duty);
                    const int ex = stepper(root, 78, y, avg, on, 22, 52, t.mono, t.accent);
                    char volts[24];
                    std::snprintf(volts, sizeof(volts), "≈ %.2f V", 3.3 * d.pwm_duty / 100.0);
                    text_mid(root, ex + 8, y, 22, volts, t.pwm, t.mono);
                    break;
                }
                default: {
                    box(root, 8, y, 304, 22, t.warn_bg, kNone, 6);
                    text_mid(root, 16, y, 22, "⚠  3.3 V max · not 5 V tolerant", t.accent, t.value, 290);
                    break;
                }
            }
        }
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
                case 3:
                    d.pwm_duty = std::clamp(d.pwm_duty + dir * 10, 0, 100);
                    if (d.behaviour == Behaviour::Pwm) {
                        live_apply();
                    }
                    ctx_.save();
                    break;
                case 2: {
                    // Shown as Up · Down · Off.
                    static const hw::Bias order[] = {hw::Bias::Up, hw::Bias::Down, hw::Bias::Off};
                    int i = d.pull == hw::Bias::Up ? 0 : (d.pull == hw::Bias::Down ? 1 : 2);
                    d.pull = order[std::clamp(i + dir, 0, 2)];
                    live_apply();
                    break;
                }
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
        const int top = kContentY + 1;
        constexpr int kVisible = 3;
        const int count = static_cast<int>(scripts_.size());
        scripts_top_ = clamp_scroll(script_sel_, scripts_top_, kVisible, count);
        for (int i = 0; i < kVisible && scripts_top_ + i < count; ++i) {
            const int index = scripts_top_ + i;
            const auto& name = scripts_[static_cast<size_t>(index)];
            const int y = top + i * 25;
            const bool on = index == script_sel_;
            card(root, 8, y, 164, 23, on, 6);
            const bool py = name.size() > 3 && name.substr(name.size() - 3) == ".py";
            chip(root, 14, y + 4, py ? "PY" : "PCS", py ? t.pwm : t.out, t.accent_fg, t.mono_s, 4, 15, 28, 4);
            const bool live = host.running() && host.name() == name;
            text_dots(root, 48, y + (23 - line_height(t.mono)) / 2, name, live ? t.out : t.text, t.mono, 118);
        }
        if (count == 0) {
            card(root, 8, top, 164, 23, false, 6);
            text_mid(root, 16, top, 23, "No scripts · N for new", t.dim, t.font);
        }
        if (count > kVisible) {
            scroll_thumb(root, 174, top, 72, scripts_top_, kVisible, count);
        }
        text_dots(root, 8, top + 78, core::scripts_dir(), t.dim, t.font, 166);

        // Status panel.
        const int px = 180;
        const int pw = 132;
        box(root, px, top, pw, 100, t.field, kNone, 8);
        text(root, px + 9, top + 7, "STATUS", t.dim, t.label);
        const auto state = host.state();
        std::string st = "Idle";
        uint32_t color = t.soft;
        switch (state) {
            case engine::ScriptState::Running: st = "Running"; color = t.out; break;
            case engine::ScriptState::Finished: st = "Finished"; color = t.text; break;
            case engine::ScriptState::Failed: st = "Error"; color = t.error; break;
            case engine::ScriptState::Stopped: st = "Stopped"; color = t.soft; break;
            case engine::ScriptState::Idle: break;
        }
        text(root, px + 9, top + 19, st, color, t.big);
        const std::string shown = host.name().empty() ? (count ? scripts_[static_cast<size_t>(script_sel_)] : "")
                                                      : host.name();
        text_dots(root, px + 9, top + 44, shown, t.text, t.mono, pw - 16);
        std::string sub = host.status_line();
        if (state == engine::ScriptState::Running && host.current_line() > 0) {
            sub = "line " + std::to_string(host.current_line()) + " · tick " + std::to_string(host.ticks());
        }
        if (state == engine::ScriptState::Running && !host.pins().empty()) {
            std::string pins;
            for (const auto& p : host.pins()) {
                pins += (pins.empty() ? "" : " ") + hw::gpio_name(p.gpio);
            }
            text_dots(root, px + 9, top + 62, pins, t.soft, t.value, pw - 16);
        } else {
            text_dots(root, px + 9, top + 62, sub.empty() ? "R runs it" : sub, t.soft, t.value, pw - 16);
        }
        const auto log = host.log_tail(1);
        if (!log.empty()) {
            text_dots(root, px + 9, top + 80, log.back(), t.dim, t.small, pw - 16);
        } else if (state == engine::ScriptState::Running && host.current_line() > 0) {
            text_dots(root, px + 9, top + 80, sub, t.dim, t.small, pw - 16);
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
        const lv_font_t* f = t.mono;
        const int lh = 16;
        const int top_y = kContentY + 1;
        const int visible = 6;
        if (row_ < top_) top_ = row_;
        if (row_ >= top_ + visible) top_ = row_ - visible + 1;
        box(root, 8, top_y, 304, visible * lh + 4, t.code_bg, kNone, 7);
        const int char_w = std::max(1, text_width("0", f));
        const int text_x = 38;
        const int right = 306;
        const int max_chars = (right - text_x) / char_w;
        const int hscroll = col_ >= max_chars ? col_ - max_chars + 1 : 0;
        auto& host = engine::ScriptHost::instance();
        const int run_line = host.running() && host.name() == editing_ ? host.current_line() : -1;
        lv_obj_t* clip = box(root, 8, top_y + 2, 304, visible * lh, kNone);
        for (int i = 0; i < visible && top_ + i < static_cast<int>(lines_.size()); ++i) {
            const int index = top_ + i;
            const int y = i * lh;
            const bool err = !check_.ok && check_.line == index + 1;
            const bool current = index == row_;
            if (current || index + 1 == run_line) {
                box(clip, 0, y, 304, lh, t.field_hi);
                box(clip, 0, y, 3, lh, index + 1 == run_line ? t.out : t.accent);
            }
            if (err) {
                box(clip, 0, y, 3, lh, t.warn);
            }
            text_mid(clip, 4, y, lh, std::to_string(index + 1), index + 1 == run_line ? t.out : (err ? t.warn : t.faint),
                     f, 22, LV_TEXT_ALIGN_RIGHT);
            const std::string& line = lines_[static_cast<size_t>(index)];
            int x = text_x - 8;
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
                if (x > right - 8) {
                    break;
                }
                text_mid(clip, x, y, lh, piece, tok.color, f);
                x += text_width(piece, f);
                consumed += static_cast<int>(piece.size());
            }
            if (current) {
                const std::string before =
                    line.substr(std::min(line.size(), static_cast<size_t>(hscroll)),
                                static_cast<size_t>(std::max(0, std::min(col_, static_cast<int>(line.size())) - hscroll)));
                const int cx = text_x - 8 + text_width(before, f);
                box(clip, cx, y + 1, 2, lh - 2, t.accent);
            }
        }
        scroll_thumb(root, 309, top_y + 2, visible * lh, top_, visible, static_cast<int>(lines_.size()));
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
    int pins_top_{0};
    int scripts_top_{0};
    int param_left_{0};
    bool editing_param_{false};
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
