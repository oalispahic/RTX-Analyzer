/*
 * RTX Analyzer - HOME: pick a mode.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "board.h"
#include "gpio.h"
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
        for (int i = 0; i < 4; ++i) {
            const auto& m = modes()[static_cast<size_t>(i)];
            const int x = 6 + (i % 2) * 157;
            const int y = 43 + (i / 2) * 56;
            const bool on = i == selected_;
            box(root, x, y, 151, 52, on ? t.tile : t.field, on ? t.accent : t.border, 2);
            text(root, x + 6, y + 3, m.name, on ? t.accent : t.text, t.big);
            text(root, x + 8 + text_width(m.name, t.big), y + 7, "[" + std::to_string(i + 1) + "]", t.dim, t.font);
            text(root, x + 6, y + 21, m.desc, t.text, t.font, 140);
            text(root, x + 6, y + 35, status(i, s), t.link, t.font, 140);
        }
    }

    std::vector<Hint> hints() const override {
        return {{"1-4", "pick"},
                {LV_SYMBOL_NEW_LINE, std::string("open ") + modes()[static_cast<size_t>(selected_)].name, true},
                {"Tab", "next tab"},
                {"Esc Esc", "quit"}};
    }

    bool on_key(const Key& key) override {
        if (key.code >= '1' && key.code <= '4') {
            selected_ = static_cast<int>(key.code - '1');
            return true;
        }
        if (key.code == '5' || key.is('s')) {
            ctx_.shell->show_tab(5);
            return true;
        }
        switch (key.code) {
            case kKeyLeft:
            case kKeyRight:
                selected_ ^= 1;
                return true;
            case kKeyUp:
            case kKeyDown:
                selected_ ^= 2;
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
            {"UART", "Serial read / write", {12, 14, 4}, 1},
            {"I2C", "Scan, read & write", {8, 10}, 2},
            {"SPI", "Full-duplex transfer", {7, 9, 11, 13}, 3},
            {"GPIO", "Program pins + scripts", {1, 3, 5}, 4},
        };
        return list;
    }

    std::string status(int index, const core::Settings& s) const {
        switch (index) {
            case 0: {
                std::string where = s.uart.port == hw::SerialPort::Soft
                                        ? hw::gpio_name(s.uart.tx_gpio) + "/" + hw::gpio_name(s.uart.rx_gpio)
                                        : hw::serial_port_name(s.uart.port);
                return where + " " + std::to_string(s.uart.baud) + " " + hw::serial_format(s.uart);
            }
            case 1:
                return s.i2c.port == hw::I2cPort::Soft
                           ? "soft " + hw::gpio_name(s.i2c.sda_gpio) + "/" + hw::gpio_name(s.i2c.scl_gpio)
                           : std::string(hw::i2c_port_name(s.i2c.port)) + " " + s.i2c.device.substr(5);
            case 2:
                return (s.spi.port == hw::SpiPort::Soft ? std::string("soft pins") : s.spi.device.substr(5)) +
                       " mode " + std::to_string(s.spi.mode) + " " + human_hz(s.spi.speed_hz);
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
                return active ? std::to_string(active) + " pins running" : "G26 G23 G22 free";
            }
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
