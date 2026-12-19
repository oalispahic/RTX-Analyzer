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
#include "signal_out.h"

#include <algorithm>

namespace ui {
namespace {

struct Mode {
    const char* name;
    const char* sub;
    const char* desc;
    std::vector<int> pins;  // header numbers to highlight
    int tab;
};

class HomeScreen final : public Screen {
public:
    using Screen::Screen;

    const char* tab_name() const override { return "HOME"; }

    std::string title() const override { return "Home"; }
    std::string subtitle() const override { return modes()[static_cast<size_t>(selected_)].desc; }
    uint32_t pad_color(int number) const override {
        const auto& pins = modes()[static_cast<size_t>(selected_)].pins;
        if (std::find(pins.begin(), pins.end(), number) != pins.end()) {
            return theme().accent;
        }
        return usage_color(number);
    }

    void build(lv_obj_t* root) override {
        const auto& t = theme();
        const auto& s = ctx_.settings;
        const int count = static_cast<int>(modes().size());
        constexpr int kCols = 4;
        constexpr int kW = 72;
        constexpr int kH = 48;
        for (int i = 0; i < count; ++i) {
            const auto& m = modes()[static_cast<size_t>(i)];
            const int x = 8 + (i % kCols) * (kW + 5) + (i % kCols == 3 ? 1 : 0);
            const int y = kContentY + 2 + (i / kCols) * (kH + 5);
            const bool on = i == selected_;
            box(root, x, y, kW, kH, on ? t.field_hi : t.field, on ? t.accent : t.border, 7, 2);
            text(root, x + 7, y + 6, m.name, on ? t.accent : t.text, t.strong);
            const std::string live = status(i, s);
            text_dots(root, x + 7, y + 29, live.empty() ? m.sub : live, live.empty() ? t.soft : t.out, t.small,
                      kW - 12);
        }
    }

    std::vector<Hint> hints() const override {
        return {{"←→", "Pick"},
                {"↵", std::string("Open ") + modes()[static_cast<size_t>(selected_)].name, true},
                {"1–8", "Jump"}};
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
            {"UART", "serial", "Serial read and write", {12, 14, 4}, 1},
            {"I2C", "bus scan", "Scan the I2C bus", {8, 10}, 2},
            {"SPI", "transfer", "SPI transfers", {7, 9, 11, 13}, 3},
            {"GPIO", "9 pins", "Program pins by hand", {1, 3, 5}, 4},
            {"CLK", "clock, signal", "Clock out and signal builder", {5}, 5},
            {"WIRE", "loop test", "Test a wire or cable", {12, 14}, 6},
            {"PWR", "battery", "5 V rails and EXT pins", {6}, 7},
            {"SET", "options", "Theme and simulation", {}, 8},
        };
        return list;
    }

    // Live state worth showing on a tile; empty keeps the tile's caption.
    std::string status(int index, const core::Settings& s) const {
        (void)s;
        switch (index) {
            case 3: {
                auto& host = engine::ScriptHost::instance();
                if (host.running()) {
                    return "▶ " + host.name();
                }
                int active = 0;
                for (int g : hw::user_gpios()) {
                    if (hw::Gpio::instance().owner(g) == "pin") {
                        ++active;
                    }
                }
                return active ? std::to_string(active) + " running" : "";
            }
            case 4: {
                const auto st = hw::ClockOut::instance().status();
                if (st.running) {
                    return "▶ " + human_hz(st.config.hz);
                }
                if (hw::SignalOut::instance().running()) {
                    return "▶ signal";
                }
                return "";
            }
        }
        return "";
    }

    int selected_{0};
    int ticks_{0};
};

} // namespace

std::unique_ptr<Screen> make_home_screen(AppContext& ctx) {
    return std::make_unique<HomeScreen>(ctx);
}

} // namespace ui
