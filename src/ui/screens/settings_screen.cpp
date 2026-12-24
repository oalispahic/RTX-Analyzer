/*
 * RTX Analyzer - Settings: theme (Turbo+ / Modern / Phosphor+), Grove, hardware.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "clock.h"
#include "gpio.h"
#include "live_hub.h"
#include "pin_engine.h"
#include "script.h"
#include "settings.h"
#include "signal_out.h"

#include <algorithm>

#ifndef APP_VERSION
#define APP_VERSION "1.5.0"
#endif

namespace ui {
namespace {

class SettingsScreen final : public Screen {
public:
    using Screen::Screen;

    const char* tab_name() const override { return "SET"; }

    std::string title() const override { return "Settings"; }
    std::string subtitle() const override {
        return note_.empty() ? std::string("v") + APP_VERSION + " · saved as you go" : note_;
    }
    uint32_t subtitle_color() const override { return note_.empty() ? kNone : theme().warn; }

    void build(lv_obj_t* root) override {
        auto list = fields();
        focus_ = std::clamp(focus_, 0, static_cast<int>(list.size()) - 1);
        constexpr int kVisible = 4;
        scroll_ = clamp_scroll(focus_, scroll_, kVisible, static_cast<int>(list.size()));
        draw_form(root, 8, kContentY + 1, 302, 82, kVisible, list, focus_, scroll_, 25);
    }

    std::vector<Hint> hints() const override {
        return {{"↑↓", "Row"}, {"‹ ›", "Change", true}, {"Esc", "Home"}};
    }

    bool on_key(const Key& key) override {
        auto list = fields();
        const int count = static_cast<int>(list.size());
        switch (key.code) {
            case kKeyUp:
                focus_ = (focus_ - 1 + count) % count;
                invalidate();
                return true;
            case kKeyDown:
                focus_ = (focus_ + 1) % count;
                invalidate();
                return true;
            case kKeyLeft:
            case kKeyRight:
            case kKeyEnter: {
                auto& f = list[static_cast<size_t>(focus_)];
                if (key.code == kKeyEnter && f.activate) {
                    f.activate();
                } else if (f.change && f.enabled) {
                    f.change(key.code == kKeyLeft ? -1 : 1);
                }
                invalidate();
                return true;
            }
            default:
                return false;
        }
    }

private:
    void set_theme_id(core::ThemeId id) {
        ctx_.settings.theme = id;
        set_theme(id);
        ctx_.save();
        invalidate();
    }

    std::vector<Field> fields() {
        auto& s = ctx_.settings;
        std::vector<Field> list;

        Field theme_field{"Theme"};
        theme_field.options = {"Turbo+", "Modern", "Phosphor"};
        theme_field.selected = static_cast<int>(s.theme);
        theme_field.change = [this, &s](int d) {
            set_theme_id(static_cast<core::ThemeId>((static_cast<int>(s.theme) + d + 3) % 3));
        };
        list.push_back(theme_field);

        Field ssh{"SSH"};
        ssh.options = {"open to laptop", "off"};
        ssh.is_switch = true;
        ssh.selected = live::Hub::instance().running() ? 0 : 1;
        ssh.change = [this](int) { ctx_.shell->set_live_share(!live::Hub::instance().running()); };
        ssh.activate = [this] { ctx_.shell->open_ssh_panel(); };
        list.push_back(ssh);

        Field sim{"Sim mode"};
        sim.options = {"fake devices, no wiring", "real hardware"};
        sim.is_switch = true;
        sim.selected = s.simulate ? 0 : 1;
        sim.change = [this, &s](int) {
            s.simulate = !s.simulate;
            ctx_.save();
            note_ = "sim mode applies after a restart";
        };
        list.push_back(sim);

        Field grove{"Grove side"};
        grove.options = {"Right", "Left"};
        grove.selected = s.grove_left ? 1 : 0;
        grove.change = [this, &s](int) {
            s.grove_left = !s.grove_left;
            ctx_.save();
        };
        list.push_back(grove);

        Field size{"Text size"};
        size.options = {"S", "M", "L"};
        size.selected = s.text_size;
        size.note = "terminal";
        size.change = [this, &s](int d) {
            s.text_size = std::clamp(s.text_size + d, 0, 2);
            ctx_.save();
        };
        list.push_back(size);

        Field mux{"Grove mux"};
        mux.options = {"Auto G4", "Off"};
        mux.selected = s.drive_grove_mux ? 0 : 1;
        mux.change = [this, &s](int) {
            s.drive_grove_mux = !s.drive_grove_mux;
            if (!s.drive_grove_mux) {
                release_grove_mux();
            }
            ctx_.save();
        };
        list.push_back(mux);

        Field chip{"GPIO chip"};
        chip.value = s.gpio_chip;
        chip.change = [this, &s](int direction) {
            std::vector<std::string> chips{"auto"};
            for (const auto& c : hw::list_gpio_chips()) {
                chips.push_back(c);
            }
            auto it = std::find(chips.begin(), chips.end(), s.gpio_chip);
            int index = it == chips.end() ? 0 : static_cast<int>(it - chips.begin());
            index = (index + direction + static_cast<int>(chips.size())) % static_cast<int>(chips.size());
            s.gpio_chip = chips[static_cast<size_t>(index)];
            ctx_.save();
            note_ = "GPIO chip applies after a restart";
        };
        list.push_back(chip);

        Field release{"On exit"};
        release.options = {"Release", "Keep"};
        release.selected = s.release_on_exit ? 0 : 1;
        release.change = [this, &s](int) {
            s.release_on_exit = !s.release_on_exit;
            ctx_.save();
        };
        list.push_back(release);

        Field stop{"Stop all"};
        stop.value = "free every pin";
        stop.note = hw::Gpio::instance().chip_description();
        stop.activate = [this]() {
            engine::ScriptHost::instance().stop();
            engine::PinEngine::instance().stop_all();
            hw::ClockOut::instance().stop();
            hw::SignalOut::instance().stop();
            release_grove_mux();
            toast("all pins released", Tone::Good);
        };
        list.push_back(stop);
        return list;
    }

    int focus_{0};
    int scroll_{0};
    std::string note_;
};

} // namespace

std::unique_ptr<Screen> make_settings_screen(AppContext& ctx) {
    return std::make_unique<SettingsScreen>(ctx);
}

} // namespace ui
