/*
 * RTX Analyzer - CLOCK: a square-wave clock on a chosen GPIO.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "board.h"
#include "clock.h"
#include "gpio.h"

#include <algorithm>
#include <cstdio>

namespace ui {
namespace {

std::string precise_hz(double hz) {
    char buffer[32];
    if (hz >= 1e6) {
        std::snprintf(buffer, sizeof(buffer), "%.4g MHz", hz / 1e6);
    } else if (hz >= 1e3) {
        std::snprintf(buffer, sizeof(buffer), "%.4g kHz", hz / 1e3);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%.4g Hz", hz);
    }
    return buffer;
}

class ClockScreen final : public Screen {
public:
    using Screen::Screen;

    const char* tab_name() const override { return "CLK"; }

    void on_enter() override { fix_method(); }

    void build(lv_obj_t* root) override {
        const auto& t = theme();
        auto& c = ctx_.settings.clock;
        const auto st = hw::ClockOut::instance().status();
        const int shown_gpio = st.running ? st.config.gpio : c.gpio;
        draw_pin_strip(root, [&](int number) {
            const auto& pin = hw::ext_header()[static_cast<size_t>(number - 1)];
            if (pin.gpio == shown_gpio) {
                return st.running ? PinStyle{t.pwm, 0x000000} : highlight_style();
            }
            return usage_style(number);
        });

        auto list = fields();
        focus_ = std::clamp(focus_, 0, static_cast<int>(list.size()) - 1);
        draw_form(root, 8, 44, 180, 64, 5, list, focus_, 0, 16);

        // Right: live state and waveform.
        const int px = 192;
        const int pw = 122;
        box(root, px, 44, pw, 78, t.code_bg, st.running ? t.pwm : t.border, 3);
        if (st.running) {
            chip(root, px + 6, 48, "RUNNING", t.pwm, 0x000000, t.small, 4, 13);
            text(root, px + 6, 64, precise_hz(st.actual_hz), t.accent, t.big, pw - 12);
            text(root, px + 6, 84, hw::gpio_with_pin(st.config.gpio) + "  " + hw::clock_method_name(st.config.method),
                 t.text, t.small, pw - 12);
        } else {
            chip(root, px + 6, 48, "STOPPED", t.field, t.dim, t.small, 4, 13);
            text(root, px + 6, 64, human_hz(c.hz), t.text, t.big, pw - 12);
            text(root, px + 6, 84, "Space to start", t.muted, t.small, pw - 12);
        }
        draw_wave(root, px + 8, 100, pw - 16, st.running ? st.config.duty : c.duty,
                  c.method == hw::ClockMethod::Soft ? c.duty : 50, st.running);

        std::string note = st.error.empty() ? st.note : "! " + st.error;
        if (note.empty()) {
            note = method_note(c.method);
        }
        text(root, 8, 128, note, st.error.empty() ? t.dim : t.warn, t.small, 306);
        text(root, 8, 141, "Max: G11 SPI 62.5 MHz \xC2\xB7 G14 UART 2 MHz \xC2\xB7 soft 50 kHz", t.muted,
             t.small, 306);
    }

    std::vector<Hint> hints() const override {
        return {{LV_SYMBOL_UP LV_SYMBOL_DOWN, "row"},
                {LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, "change"},
                {LV_SYMBOL_NEW_LINE, "type Hz"},
                {"Spc", hw::ClockOut::instance().running() ? "stop" : "start", true},
                {"Esc", "home"}};
    }

    bool on_key(const Key& key) override {
        auto list = fields();
        const int count = static_cast<int>(list.size());
        if (key.code == ' ') {
            toggle();
            return true;
        }
        switch (key.code) {
            case kKeyUp:
                focus_ = (focus_ - 1 + count) % count;
                return true;
            case kKeyDown:
                focus_ = (focus_ + 1) % count;
                return true;
            case kKeyLeft:
            case kKeyRight: {
                auto& f = list[static_cast<size_t>(focus_)];
                if (f.change && f.enabled) {
                    f.change(key.code == kKeyRight ? 1 : -1);
                }
                return true;
            }
            case kKeyEnter: {
                auto& f = list[static_cast<size_t>(focus_)];
                if (f.activate) {
                    f.activate();
                } else {
                    toggle();
                }
                return true;
            }
            default:
                return false;
        }
    }

    void on_tick() override {
        if (++ticks_ % 10 == 0 && hw::ClockOut::instance().running()) {
            invalidate();
        }
    }

private:
    static std::string method_note(hw::ClockMethod method) {
        switch (method) {
            case hw::ClockMethod::Spi: return "SPI SCLK: very fast, short gaps between 32768-cycle bursts";
            case hw::ClockMethod::Uart: return "UART TX sends 0x55: continuous 50% square wave at baud/2";
            case hw::ClockMethod::Soft: return "Software toggle: any free pin, adjustable duty, some jitter";
        }
        return "";
    }

    void fix_method() {
        auto& c = ctx_.settings.clock;
        const auto methods = hw::clock_methods_for(c.gpio);
        if (std::find(methods.begin(), methods.end(), c.method) == methods.end()) {
            c.method = methods.front();
        }
        c.hz = std::clamp(c.hz, hw::clock_min_hz(c.method), hw::clock_max_hz(c.method));
    }

    // Restarts a running clock so edits apply immediately.
    void changed() {
        fix_method();
        ctx_.save();
        if (hw::ClockOut::instance().running()) {
            start();
        }
        invalidate();
    }

    void start() {
        std::string error;
        if (!hw::ClockOut::instance().start(ctx_.settings.clock, ctx_.simulate, error)) {
            toast(error, Tone::Error);
        }
    }

    void toggle() {
        if (hw::ClockOut::instance().running()) {
            hw::ClockOut::instance().stop();
            toast("clock stopped, pin released", Tone::Info);
        } else {
            fix_method();
            start();
            if (hw::ClockOut::instance().running()) {
                toast("clock on " + hw::gpio_name(ctx_.settings.clock.gpio), Tone::Good);
            }
        }
        invalidate();
    }

    std::vector<Field> fields() {
        auto& c = ctx_.settings.clock;
        std::vector<Field> list;

        Field pin{"Pin", hw::gpio_with_pin(c.gpio)};
        pin.change = [this, &c](int dir) {
            c.gpio = hw::cycle_gpio(c.gpio, dir);
            c.method = hw::clock_methods_for(c.gpio).front();
            changed();
        };
        list.push_back(pin);

        Field method{"Method"};
        const auto methods = hw::clock_methods_for(c.gpio);
        for (auto m : methods) {
            method.options.emplace_back(hw::clock_method_name(m));
        }
        method.selected =
            static_cast<int>(std::find(methods.begin(), methods.end(), c.method) - methods.begin());
        method.change = [this, &c, methods](int dir) {
            auto it = std::find(methods.begin(), methods.end(), c.method);
            int i = it == methods.end() ? 0 : static_cast<int>(it - methods.begin());
            i = (i + dir + static_cast<int>(methods.size())) % static_cast<int>(methods.size());
            c.method = methods[static_cast<size_t>(i)];
            changed();
        };
        list.push_back(method);

        Field freq{"Frequency", human_hz(c.hz)};
        freq.note = "max " + human_hz(hw::clock_max_hz(c.method));
        freq.change = [this, &c](int dir) {
            c.hz = cycle_preset(hw::clock_presets(c.method), c.hz, dir);
            changed();
        };
        freq.activate = [this, &c] {
            ctx_.shell->prompt("Clock frequency", std::to_string(c.hz),
                               "Hz, or with k / M, e.g. 32768, 4k, 12.5M (max " +
                                   human_hz(hw::clock_max_hz(c.method)) + ")",
                               [this, &c](const std::string& v) {
                                   c.hz = parse_number(v, c.hz);
                                   changed();
                               });
        };
        list.push_back(freq);

        Field duty{"Duty", std::to_string(c.method == hw::ClockMethod::Soft ? c.duty : 50) + " %"};
        duty.enabled = c.method == hw::ClockMethod::Soft;
        duty.note = duty.enabled ? "" : "fixed";
        duty.change = [this, &c](int dir) {
            c.duty = std::clamp(c.duty + dir * 5, 5, 95);
            changed();
        };
        list.push_back(duty);

        Field run{"Output", hw::ClockOut::instance().running() ? "[ stop ]" : "[ start ]"};
        run.activate = [this] { toggle(); };
        list.push_back(run);
        return list;
    }

    static void draw_wave(lv_obj_t* root, int x, int y, int w, int, int duty, bool live) {
        const auto& t = theme();
        const int hi = y;
        const int lo = y + 14;
        const int period = 24;
        const int high = std::max(2, period * duty / 100);
        std::vector<lv_point_precise_t> pts;
        int px = x;
        pts.push_back({static_cast<lv_value_precise_t>(px), static_cast<lv_value_precise_t>(lo)});
        while (px + period <= x + w) {
            pts.push_back({static_cast<lv_value_precise_t>(px), static_cast<lv_value_precise_t>(hi)});
            pts.push_back({static_cast<lv_value_precise_t>(px + high), static_cast<lv_value_precise_t>(hi)});
            pts.push_back({static_cast<lv_value_precise_t>(px + high), static_cast<lv_value_precise_t>(lo)});
            pts.push_back({static_cast<lv_value_precise_t>(px + period), static_cast<lv_value_precise_t>(lo)});
            px += period;
        }
        polyline(root, pts, live ? t.pwm : t.muted, 2);
    }

    int focus_{2};
    int ticks_{0};
};

} // namespace

std::unique_ptr<Screen> make_clock_screen(AppContext& ctx) {
    return std::make_unique<ClockScreen>(ctx);
}

} // namespace ui
