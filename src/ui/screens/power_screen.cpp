/*
 * RTX Analyzer - PWR: battery, 5V rails, EXT pin mode and header UART health.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "device_status.h"
#include "power.h"

#include <algorithm>
#include <cstdio>

namespace ui {
namespace {

class PowerScreen final : public Screen {
public:
    using Screen::Screen;

    const char* tab_name() const override { return "PWR"; }
    std::string title() const override { return "Power"; }
    std::string subtitle() const override {
        if (ctx_.simulate) {
            return "simulated values";
        }
        return all_ok() ? "IO ready" : "check the rails";
    }
    uint32_t subtitle_color() const override {
        return ctx_.simulate || all_ok() ? kNone : theme().warn;
    }
    uint32_t pad_color(int number) const override {
        const auto& t = theme();
        if (number == 6 && st_.ext_5v.state == hw::RailState::On) {
            return t.accent;
        }
        if ((number == 12 || number == 14) && uart_ok()) {
            return t.out;
        }
        return usage_color(number);
    }

    void on_enter() override {
        refresh(false);
        battery_ = platform::read_device_status();
    }

    void build(lv_obj_t* root) override {
        const auto& t = theme();
        // Battery card.
        const int bx = 8;
        const int by = kContentY + 1;
        box(root, bx, by, 126, 100, t.field, kNone, 8);
        text(root, bx + 9, by + 9, "BATTERY", t.dim, t.label);
        int pct = battery_.battery_percent;
        int mv = battery_.battery_mv;
        bool charging = battery_.battery_charging;
        if (ctx_.simulate && pct < 0) {
            pct = 82;
            mv = 3940;
            charging = false;
        }
        text(root, bx + 9, by + 24, pct >= 0 ? std::to_string(pct) + " %" : "— %", t.text, t.huge);
        char volts[24];
        if (mv > 0) {
            std::snprintf(volts, sizeof(volts), "%.2f V", mv / 1000.0);
        } else {
            std::snprintf(volts, sizeof(volts), "— V");
        }
        text(root, bx + 9, by + 59, volts, t.text, t.mono);
        text(root, bx + 9, by + 78, pct < 0 ? "no fuel gauge" : (charging ? "charging" : "discharging"),
             charging ? t.out : t.dim, t.font);

        // Rail rows.
        const auto rows = this->rows();
        focus_ = std::clamp(focus_, 0, static_cast<int>(rows.size()) - 1);
        constexpr int kVisible = 3;
        scroll_ = clamp_scroll(focus_, scroll_, kVisible, static_cast<int>(rows.size()));
        const int rx = 142;
        const int rw = 166;
        for (int i = 0; i < kVisible && scroll_ + i < static_cast<int>(rows.size()); ++i) {
            const auto& r = rows[static_cast<size_t>(scroll_ + i)];
            const bool on = scroll_ + i == focus_;
            const int y = by + i * 34;
            card(root, rx, y, rw, 31, on, 7);
            text(root, rx + 8, y + 2, r.title, on ? t.accent : t.text, t.value, rw - 50);
            text_dots(root, rx + 8, y + 16, r.sub, r.sub_color, t.small, rw - 52);
            if (r.chip.empty()) {
                toggle(root, rx + rw - 36, y + 8, r.on);
            } else {
                const int cw = text_width(r.chip, t.value) + 10;
                box(root, rx + rw - 8 - cw, y + 7, cw, 17, r.chip_bg, kNone, 4);
                text_mid(root, rx + rw - 8 - cw, y + 7, 17, r.chip, r.chip_fg, t.value, cw, LV_TEXT_ALIGN_CENTER);
            }
        }
        scroll_thumb(root, rx + rw + 2, by, 100, scroll_, kVisible, static_cast<int>(rows.size()));
    }

    std::vector<Hint> hints() const override {
        return {{"↑↓", "Row"}, {"Spc", "Switch", true}, {"R", "Apply"}, {"Esc", "Home"}};
    }

    bool on_key(const Key& key) override {
        const int count = static_cast<int>(rows().size());
        if (key.is('r')) {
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
            case kKeyEnter:
            case ' ':
                flip(focus_);
                return true;
            default:
                return false;
        }
    }

    void on_tick() override {
        if (++ticks_ % 40 == 0) {  // ~2 s
            refresh(false);
            battery_ = platform::read_device_status();
        }
    }

private:
    struct Row {
        std::string title;
        std::string sub;
        uint32_t sub_color;
        bool on;
        std::string chip;  // non-empty: show a chip instead of a switch
        uint32_t chip_bg;
        uint32_t chip_fg;
    };

    std::vector<Row> rows() const {
        const auto& t = theme();
        const auto& s = ctx_.settings;
        auto rail = [&](const char* title, const char* where, const hw::RailStatus& r, bool wanted) {
            const bool is_on = r.state == hw::RailState::On;
            const bool unknown = r.state == hw::RailState::Unknown;
            std::string sub = std::string(where) + " · " + (unknown ? "unknown" : (is_on ? "on" : "off"));
            if (!r.error.empty()) {
                sub = r.error;
            }
            const bool good = !unknown && is_on == wanted;
            return Row{title, sub, good ? t.dim : t.warn, wanted, "", 0, 0};
        };
        std::vector<Row> list;
        list.push_back(rail("Header 5 V", "pin 6", st_.ext_5v, s.power.ext_5v));
        list.push_back(rail("Grove 5 V", "max 500 mA", st_.grove_5v, s.power.grove_5v));
        {
            const bool gpio = st_.ext_gpio.state == hw::RailState::On;
            Row r{"Pins 1 / 3", gpio ? "GPIO G26 · G23" : "USB D+ D−", t.dim, s.power.ext_gpio, "", 0, 0};
            if (gpio != s.power.ext_gpio || st_.ext_gpio.state == hw::RailState::Unknown) {
                r.sub_color = t.warn;
            }
            list.push_back(r);
        }
        list.push_back(Row{"Header UART", st_.uart.summary.empty() ? "pins 12 · 14" : st_.uart.summary,
                           uart_ok() ? t.dim : t.warn, false, uart_ok() ? "ready" : "check",
                           uart_ok() ? t.ok_bg : t.warn_bg, uart_ok() ? t.out : t.warn});
        list.push_back(Row{"At launch", s.power_on_start ? "bring IO up on start" : "leave IO as it is", t.dim,
                           s.power_on_start, "", 0, 0});
        list.push_back(Row{"IO expander", st_.expander_note, st_.expander_ok ? t.dim : t.warn, false,
                           st_.expander_ok ? "ok" : "!", st_.expander_ok ? t.ok_bg : t.warn_bg,
                           st_.expander_ok ? t.out : t.warn});
        return list;
    }

    void flip(int row) {
        auto& s = ctx_.settings;
        switch (row) {
            case 0: s.power.ext_5v = !s.power.ext_5v; break;
            case 1: s.power.grove_5v = !s.power.grove_5v; break;
            case 2: s.power.ext_gpio = !s.power.ext_gpio; break;
            case 4:
                s.power_on_start = !s.power_on_start;
                ctx_.save();
                invalidate();
                return;
            default:
                refresh(true);
                if (!st_.uart.fixes.empty()) {
                    toast("fix once: " + st_.uart.fixes.front(), Tone::Warn);
                }
                return;
        }
        ctx_.save();
        refresh(true);
    }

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

    hw::PowerStatus st_;
    platform::DeviceStatus battery_;
    int focus_{0};
    int scroll_{0};
    int ticks_{0};
};

} // namespace

std::unique_ptr<Screen> make_power_screen(AppContext& ctx) {
    return std::make_unique<PowerScreen>(ctx);
}

} // namespace ui
