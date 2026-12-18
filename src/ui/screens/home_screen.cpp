/*
 * RTX Analyzer - HOME: pick a mode.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "board.h"
#include "clock.h"
#include "gpio.h"
#include "power.h"
#include "script.h"

#include <algorithm>

namespace ui {
namespace {

struct Mode {
    const char* name;
    const char* desc;
    std::vector<int> pins;  // header numbers to highlight
    int tab;
};

class HomeScreen final : public Screen {
public:
    using Screen::Screen;

    const char* tab_name() const override { return "HOME"; }

    void build(lv_obj_t* root) override {
        const auto& t = theme();
        const auto& mode = modes()[static_cast<size_t>(selected_)];
        draw_pin_strip(root, [&](int number) {
            if (std::find(mode.pins.begin(), mode.pins.end(), number) != mode.pins.end()) {
                return highlight_style();
            }
            return usage_style(number);
        });
        text(root, 289, 22, LV_SYMBOL_UP " top", t.dim, t.small);

        const auto& s = ctx_.settings;
        const int count = static_cast<int>(modes().size());
        constexpr int kCols = 4;
        constexpr int kW = 74;
        constexpr int kH = 54;
        for (int i = 0; i < count; ++i) {
            const auto& m = modes()[static_cast<size_t>(i)];
            const int x = 6 + (i % kCols) * (kW + 3);
            const int y = 42 + (i / kCols) * (kH + 4);
            const bool on = i == selected_;
            box(root, x, y, kW, kH, on ? t.tile : t.field, on ? t.accent : t.border, 4);
            text(root, x + 6, y + 3, m.name, on ? t.accent : t.text, t.big);
            text(root, x + kW - 16, y + 5, std::to_string(i + 1), on ? t.accent : t.dim, t.font, 12,
                 LV_TEXT_ALIGN_RIGHT);
            text(root, x + 6, y + 22, m.desc, t.dim, t.small, kW - 10);
            text(root, x + 6, y + 37, status(i, s), on ? t.link : t.muted, t.small, kW - 10);
        }
    }

    std::vector<Hint> hints() const override {
        return {{"1-8", "pick"},
                {LV_SYMBOL_NEW_LINE, std::string("open ") + modes()[static_cast<size_t>(selected_)].name, true},
                {"Tab", "next"},
                {"Esc Esc", "quit"}};
    }

    bool on_key(const Key& key) override {
        const int count = static_cast<int>(modes().size());
        if (key.code >= '1' && key.code < '1' + static_cast<uint32_t>(count)) {
            selected_ = static_cast<int>(key.code - '1');
            ctx_.shell->show_tab(modes()[static_cast<size_t>(selected_)].tab);
            return true;
        }
        switch (key.code) {
            case kKeyLeft:
                selected_ = (selected_ + count - 1) % count;
                return true;
            case kKeyRight:
                selected_ = (selected_ + 1) % count;
                return true;
            case kKeyUp:
            case kKeyDown:
                selected_ = (selected_ + 4) % 8;
                return true;
            case kKeyEnter:
                ctx_.shell->show_tab(modes()[static_cast<size_t>(selected_)].tab);
                return true;
            default:
                return false;
        }
    }

    void on_tick() override {
        // Live status lines (script running, ports open) refresh slowly.
        if (++ticks_ % 20 == 0) {
            invalidate();
        }
    }

private:
    static const std::vector<Mode>& modes() {
        static const std::vector<Mode> list{
            {"UART", "Terminal", {12, 14, 4}, 1},
            {"I2C", "Scan, r/w", {8, 10}, 2},
            {"SPI", "Transfer", {7, 9, 11, 13}, 3},
            {"GPIO", "Pins, scripts", {1, 3, 5}, 4},
            {"CLOCK", "Square wave", {7, 12}, 5},
            {"WIRE", "Cable check", {12, 14}, 6},
            {"POWER", "5V + UART", {6, 12, 14}, 7},
            {"SETUP", "Theme, hw", {}, 8},
        };
        return list;
    }

    std::string status(int index, const core::Settings& s) const {
        switch (index) {
            case 0: {
                return std::to_string(s.uart.baud) + " " + hw::serial_format(s.uart);
            }
            case 1:
                return s.i2c.port == hw::I2cPort::Soft
                           ? "soft " + hw::gpio_name(s.i2c.sda_gpio) + "/" + hw::gpio_name(s.i2c.scl_gpio)
                           : s.i2c.device.substr(5);
            case 2:
                return "mode " + std::to_string(s.spi.mode) + " " + human_hz(s.spi.speed_hz);
            case 3: {
                auto& host = engine::ScriptHost::instance();
                if (host.running()) {
                    return LV_SYMBOL_PLAY " " + host.name();
                }
                int active = 0;
                for (int g : hw::user_gpios()) {
                    if (hw::Gpio::instance().owner(g) == "pin") {
                        ++active;
                    }
                }
                return active ? std::to_string(active) + " pins running" : "all pins free";
            }
            case 4: {
                const auto st = hw::ClockOut::instance().status();
                if (st.running) {
                    return LV_SYMBOL_PLAY " " + hw::gpio_name(st.config.gpio) + " " + human_hz(st.config.hz);
                }
                return hw::gpio_name(s.clock.gpio) + " " + human_hz(s.clock.hz);
            }
            case 5: {
                static const char* modes[] = {"UART loop", "GPIO pair", "find"};
                return modes[std::clamp(s.wire_mode, 0, 2)];
            }
            case 6: {
                const auto st = hw::IoPower::instance().last();
                const bool on = st.ext_5v.state == hw::RailState::On;
                return std::string(on ? "5V on" : "5V off") +
                       (st.uart.device_ok && st.uart.enabled && !st.uart.console_on_uart ? " UART" : " !UART");
            }
            case 7:
                return s.theme == core::ThemeId::Turbo ? "Turbo+" : "Phosphor+";
        }
        return "";
    }

    int selected_{3};
    int ticks_{0};
};

} // namespace

std::unique_ptr<Screen> make_home_screen(AppContext& ctx) {
    return std::make_unique<HomeScreen>(ctx);
}

} // namespace ui
