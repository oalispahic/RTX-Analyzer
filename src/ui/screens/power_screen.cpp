/*
 * RTX Analyzer - PWR: 5V rails, EXT pin mode and header UART health.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "power.h"

#include <algorithm>

namespace ui {
namespace {

class PowerScreen final : public Screen {
public:
    using Screen::Screen;

    const char* tab_name() const override { return "PWR"; }

    void on_enter() override { refresh(false); }

    void build(lv_obj_t* root) override {
        const auto& t = theme();
        draw_pin_strip(root, [&](int number) {
            if (number == 6 && st_.ext_5v.state == hw::RailState::On) {
                return PinStyle{t.out, 0x000000};
            }
            if ((number == 12 || number == 14) && uart_ok()) {
                return PinStyle{t.out, 0x000000};
            }
            return usage_style(number);
        });

        auto list = fields();
        focus_ = std::clamp(focus_, 0, static_cast<int>(list.size()) - 1);
        draw_form(root, 8, 44, 174, 72, 5, list, focus_, 0, 16);

        // Live state column.
        const int px = 188;
        const int pw = 126;
        box(root, px, 44, pw, 80, t.code_bg, all_ok() ? t.out : t.border, 3);
        int y = 48;
        state_row(root, px + 6, y, "EXT 5V", st_.ext_5v);
        state_row(root, px + 6, y += 15, "Grove 5V", st_.grove_5v);
        state_row(root, px + 6, y += 15, "Pins 1/3", st_.ext_gpio, "GPIO", "USB");
        text(root, px + 6, y += 15, "UART", t.dim, t.small);
        chip(root, px + 64, y, uart_ok() ? "READY" : "CHECK", uart_ok() ? t.out : t.warn, 0x000000, t.small, 4, 12);
        text(root, px + 6, y + 15, st_.expander_ok ? st_.expander_note : "! " + st_.expander_note,
             st_.expander_ok ? t.muted : t.warn, t.small, pw - 12);

        text(root, 8, 128, st_.uart.summary, uart_ok() ? t.dim : t.warn, t.small, 306);
        if (!st_.uart.fixes.empty()) {
            text(root, 8, 141, "fix once: " + st_.uart.fixes.front(), t.muted, t.small, 306);
        } else {
            text(root, 8, 141, "Rails stay on after exit, until reboot. Space re-applies.", t.muted, t.small, 306);
        }
    }

    std::vector<Hint> hints() const override {
        return {{LV_SYMBOL_UP LV_SYMBOL_DOWN, "row"},
                {LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, "toggle"},
                {"Spc", "apply now", true},
                {"Esc", "home"}};
    }

    bool on_key(const Key& key) override {
        auto list = fields();
        const int count = static_cast<int>(list.size());
        if (key.code == ' ') {
            refresh(true);
            toast(all_ok() ? "IO ready" : "some IO still off", all_ok() ? Tone::Good : Tone::Warn);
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
            case kKeyRight:
            case kKeyEnter: {
                auto& f = list[static_cast<size_t>(focus_)];
                if (f.activate && key.code == kKeyEnter) {
                    f.activate();
                } else if (f.change) {
                    f.change(key.code == kKeyLeft ? -1 : 1);
                }
                return true;
            }
            default:
                return false;
        }
    }

    void on_tick() override {
        if (++ticks_ % 80 == 0) {  // ~2 s
            refresh(false);
        }
    }

private:
    bool uart_ok() const {
        return st_.uart.device_ok && st_.uart.enabled && !st_.uart.console_on_uart && st_.uart.pins_ok;
    }

    bool all_ok() const {
        auto good = [](const hw::RailStatus& r) {
            return r.state == (r.wanted ? hw::RailState::On : hw::RailState::Off);
        };
        return good(st_.ext_5v) && good(st_.grove_5v) && good(st_.ext_gpio) && uart_ok();
    }

    void refresh(bool apply) {
        auto& p = hw::IoPower::instance();
        st_ = apply ? p.bring_up(ctx_.settings.power, ctx_.simulate) : p.check(ctx_.settings.power, ctx_.simulate);
        invalidate();
    }

    void state_row(lv_obj_t* root, int x, int y, const char* label, const hw::RailStatus& r,
                   const char* on = "ON", const char* off = "OFF") const {
        const auto& t = theme();
        text(root, x, y, label, t.dim, t.small);
        const bool is_on = r.state == hw::RailState::On;
        const bool unknown = r.state == hw::RailState::Unknown;
        const uint32_t bg = unknown ? t.warn : (is_on == r.wanted ? t.out : t.accent);
        chip(root, x + 58, y, unknown ? "?" : (is_on ? on : off), bg, 0x000000, t.small, 4, 12);
    }

    std::vector<Field> fields() {
        auto& s = ctx_.settings;
        std::vector<Field> list;
        auto toggle = [this](bool& flag) {
            return [this, &flag](int) {
                flag = !flag;
                ctx_.save();
                refresh(true);
            };
        };
        Field start{"At launch"};
        start.options = {"AUTO", "OFF"};
        start.selected = s.power_on_start ? 0 : 1;
        start.change = [this, &s](int) {
            s.power_on_start = !s.power_on_start;
            ctx_.save();
            invalidate();
        };
        list.push_back(start);

        Field ext{"EXT 5V"};
        ext.options = {"ON", "OFF"};
        ext.selected = s.power.ext_5v ? 0 : 1;
        ext.change = toggle(s.power.ext_5v);
        list.push_back(ext);

        Field grove{"Grove 5V"};
        grove.options = {"ON", "OFF"};
        grove.selected = s.power.grove_5v ? 0 : 1;
        grove.change = toggle(s.power.grove_5v);
        list.push_back(grove);

        Field pins{"Pins 1/3"};
        pins.options = {"GPIO", "USB"};
        pins.selected = s.power.ext_gpio ? 0 : 1;
        pins.change = toggle(s.power.ext_gpio);
        list.push_back(pins);

        Field apply{"Apply", "[ bring up now ]"};
        apply.activate = [this] {
            refresh(true);
            toast(all_ok() ? "IO ready" : "some IO still off", all_ok() ? Tone::Good : Tone::Warn);
        };
        list.push_back(apply);
        return list;
    }

    hw::PowerStatus st_;
    int focus_{0};
    int ticks_{0};
};

} // namespace

std::unique_ptr<Screen> make_power_screen(AppContext& ctx) {
    return std::make_unique<PowerScreen>(ctx);
}

} // namespace ui
