/*
 * RTX Analyzer - CLOCK: a square-wave clock on a chosen GPIO, and (S) the
 * signal builder for pulse sequences.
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
    explicit ClockScreen(AppContext& ctx)
        : Screen(ctx), signal_(make_signal_screen(ctx, [this] { show_signal_ = false; invalidate(); })) {}

    const char* tab_name() const override { return "CLK"; }

    void on_enter() override {
        fix_method();
        signal_->on_enter();
    }

    // In signal mode every call goes to the signal builder.
    std::string title() const override { return show_signal_ ? signal_->title() : "Clock out"; }
    uint32_t pad_color(int number) const override {
        return show_signal_ ? signal_->pad_color(number) : clock_pad_color(number);
    }
    bool focus_gpio(int gpio) override { return show_signal_ && signal_->focus_gpio(gpio); }
    void build(lv_obj_t* root) override {
        if (show_signal_) {
            signal_->build(root);
        } else {
            build_clock(root);
        }
    }
    std::vector<Hint> hints() const override { return show_signal_ ? signal_->hints() : clock_hints(); }
    bool on_key(const Key& key) override {
        if (show_signal_) {
            return signal_->on_key(key);
        }
        if (key.is('s')) {
            show_signal_ = true;
            signal_->on_enter();
            return true;
        }
        return clock_key(key);
    }
    void on_tick() override {
        if (show_signal_) {
            signal_->on_tick();
        } else {
            clock_tick();
        }
    }
    std::string subtitle() const override {
        if (show_signal_) {
            return signal_->subtitle();
        }
        const auto st = hw::ClockOut::instance().status();
        if (!st.error.empty()) {
            return st.error;
        }
        return st.running ? "● running " + precise_hz(st.actual_hz) : "stopped";
    }
    uint32_t subtitle_color() const override {
        if (show_signal_) {
            return signal_->subtitle_color();
        }
        const auto st = hw::ClockOut::instance().status();
        if (!st.error.empty()) return theme().error;
        return st.running ? theme().out : kNone;
    }
private:
    uint32_t clock_pad_color(int number) const {
        const auto st = hw::ClockOut::instance().status();
        const int g = st.running ? st.config.gpio : ctx_.settings.clock.gpio;
        if (hw::ext_header()[static_cast<size_t>(number - 1)].gpio == g) {
            return st.running ? theme().out : theme().accent;
        }
        return usage_color(number);
    }

    void build_clock(lv_obj_t* root) {
        const auto& t = theme();
        auto& c = ctx_.settings.clock;
        const auto st = hw::ClockOut::instance().status();

        auto list = fields();
        focus_ = std::clamp(focus_, 0, static_cast<int>(list.size()) - 1);
        constexpr int kVisible = 3;
        scroll_ = clamp_scroll(focus_, scroll_, kVisible, static_cast<int>(list.size()));
        draw_form(root, 8, kContentY + 1, 302, 64, kVisible, list, focus_, scroll_, 25);

        const int y = kContentY + 77;
        const int duty = c.method == hw::ClockMethod::Soft ? c.duty : 50;
        const int period = c.hz >= 100000 ? 14 : (c.hz >= 1000 ? 20 : 28);
        polyline(root, square_wave(8, 192, y + 3, y + 21, period, st.running ? st.config.duty : duty),
                 st.running ? t.out : t.muted, 2);
        box(root, 8, y + 23, 192, 1, t.border);
        const int bw = 104;
        button(root, kScreenW - 8 - bw, y, bw, 24, st.running ? "Stop" : "Start",
               st.running ? ButtonKind::Danger : ButtonKind::Primary);
    }

    std::vector<Hint> clock_hints() const {
        return {{"‹ ›", "Set"},
                {"Spc", hw::ClockOut::instance().running() ? "Stop" : "Start", true},
                {"E", "Hz"},
                {"S", "Signal"},
                {"Esc", "Home"}};
    }

    bool clock_key(const Key& key) {
        auto list = fields();
        const int count = static_cast<int>(list.size());
        if (key.code == ' ') {
            toggle();
            return true;
        }
        if (key.is('e') && list[static_cast<size_t>(focus_)].activate) {
            list[static_cast<size_t>(focus_)].activate();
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
            case kKeyEnter:
                toggle();
                return true;
            default:
                return false;
        }
    }

    void clock_tick() {
        if (++ticks_ % 10 == 0 && hw::ClockOut::instance().running()) {
            invalidate();
        }
    }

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

        Field pin{"Pin", pin_label(c.gpio)};
        pin.change = [this, &c](int dir) {
            c.gpio = hw::cycle_gpio(c.gpio, dir);
            c.method = hw::clock_methods_for(c.gpio).front();
            changed();
        };
        list.push_back(pin);

        Field method{"Method"};
        method.note = method_note(c.method);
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

        Field freq{"Freq", human_hz(c.hz)};
        freq.note = period_note(c.hz);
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

        // Pin, frequency and duty first, as on the design.
        std::swap(list[1], list[2]);  // Pin Freq Method Duty
        std::swap(list[2], list[3]);  // Pin Freq Duty Method
        return list;
    }

    static std::string pin_label(int gpio) {
        const auto* pin = hw::header_pin_for_gpio(gpio);
        return hw::gpio_name(gpio) + (pin ? " · " + std::to_string(pin->number) : std::string());
    }

    static std::string period_note(uint32_t hz) {
        if (hz == 0) {
            return "";
        }
        char buffer[32];
        const double us = 1e6 / hz;
        if (us >= 1000) {
            std::snprintf(buffer, sizeof(buffer), "period %.3g ms", us / 1000);
        } else if (us >= 1) {
            std::snprintf(buffer, sizeof(buffer), "period %.3g µs", us);
        } else {
            std::snprintf(buffer, sizeof(buffer), "period %.3g ns", us * 1000);
        }
        return buffer;
    }

    std::unique_ptr<Screen> signal_;
    bool show_signal_{false};
    int focus_{0};
    int scroll_{0};
    int ticks_{0};
};

} // namespace

std::unique_ptr<Screen> make_clock_screen(AppContext& ctx) {
    return std::make_unique<ClockScreen>(ctx);
}

} // namespace ui
