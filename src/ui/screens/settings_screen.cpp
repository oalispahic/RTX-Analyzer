/*
 * RTX Analyzer - Settings: theme (Turbo+ / Phosphor+), Grove, hardware.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "clock.h"
#include "gpio.h"
#include "pin_engine.h"
#include "script.h"

#include <algorithm>

#ifndef APP_VERSION
#define APP_VERSION "1.0.0"
#endif

namespace ui {
namespace {

class SettingsScreen final : public Screen {
public:
    using Screen::Screen;

    const char* tab_name() const override { return "Settings"; }

    void build(lv_obj_t* root) override {
        const auto& t = theme();
        text(root, 6, 17, "SETTINGS", t.accent, t.font);
        text(root, 70, 18, "saved to " + ctx_.settings_path, t.muted, t.small, 244);

        auto list = fields();
        focus_ = std::clamp(focus_, 0, static_cast<int>(list.size()) - 1);
        constexpr int kVisible = 7;
        scroll_ = clamp_scroll(focus_, scroll_, kVisible, static_cast<int>(list.size()));
        draw_form(root, 6, 32, 200, 74, kVisible, list, focus_, scroll_, 15);

        // Theme preview swatches and about box.
        const int x = 210;
        box(root, x, 32, 104, 56, t.code_bg, t.border, 2);
        text(root, x + 4, 34, "ABOUT", t.dim, t.small);
        text(root, x + 4, 44, std::string("RTX Analyzer v") + APP_VERSION, t.text, t.small, 98);
        text(root, x + 4, 54, hw::Gpio::instance().chip_description(), t.muted, t.small, 98);
        text(root, x + 4, 64, ctx_.simulate ? "hardware: simulated" : "hardware: real", ctx_.simulate ? t.warn : t.out,
             t.small, 98);
        text(root, x + 4, 74, "scripts: " + core::scripts_dir(), t.muted, t.small, 98);

        box(root, x, 92, 104, 60, t.code_bg, t.border, 2);
        text(root, x + 4, 94, "THEME", t.dim, t.small);
        swatch(root, x + 4, 106, core::ThemeId::Turbo, "TURBO+");
        swatch(root, x + 54, 106, core::ThemeId::Phosphor, "PHOSPHOR+");
        if (!note_.empty()) {
            text(root, 6, 126, note_, t.warn, t.small, 200);
        }
    }

    std::vector<Hint> hints() const override {
        return {{LV_SYMBOL_UP LV_SYMBOL_DOWN, "row"},
                {LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, "change"},
                {"T", "theme", true},
                {"Esc", "home"}};
    }

    bool on_key(const Key& key) override {
        auto list = fields();
        const int count = static_cast<int>(list.size());
        if (key.is('t')) {
            toggle_theme();
            return true;
        }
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
    void swatch(lv_obj_t* root, int x, int y, core::ThemeId id, const char* name) {
        const auto& t = theme();
        const bool active = ctx_.settings.theme == id;
        const uint32_t bg = id == core::ThemeId::Turbo ? 0x0F1F8F : 0x030C06;
        const uint32_t fg = id == core::ThemeId::Turbo ? 0xFFE45C : 0x4DFF7A;
        box(root, x, y, 46, 30, bg, active ? t.accent : t.border, 2);
        text(root, x + 3, y + 3, "A>_", fg, t.small);
        text(root, x + 3, y + 15, active ? "active" : "", fg, t.small);
        text(root, x, y + 32, name, active ? t.accent : t.muted, t.small, 50);
    }

    void toggle_theme() {
        ctx_.settings.theme =
            ctx_.settings.theme == core::ThemeId::Turbo ? core::ThemeId::Phosphor : core::ThemeId::Turbo;
        set_theme(ctx_.settings.theme);
        ctx_.save();
        invalidate();
    }

    std::vector<Field> fields() {
        auto& s = ctx_.settings;
        std::vector<Field> list;

        Field theme_field{"Theme"};
        theme_field.options = {"TURBO+", "PHOSPHOR+"};
        theme_field.selected = s.theme == core::ThemeId::Turbo ? 0 : 1;
        theme_field.change = [this](int) { toggle_theme(); };
        list.push_back(theme_field);

        Field grove{"Grove side"};
        grove.options = {"RIGHT", "LEFT"};
        grove.selected = s.grove_left ? 1 : 0;
        grove.change = [this, &s](int) {
            s.grove_left = !s.grove_left;
            ctx_.save();
        };
        list.push_back(grove);

        Field mux{"Grove mux"};
        mux.options = {"AUTO G4", "OFF"};
        mux.selected = s.drive_grove_mux ? 0 : 1;
        mux.change = [this, &s](int) {
            s.drive_grove_mux = !s.drive_grove_mux;
            if (!s.drive_grove_mux) {
                release_grove_mux();
            }
            ctx_.save();
        };
        list.push_back(mux);

        Field hardware{"Hardware"};
        hardware.options = {"AUTO", "SIM"};
        hardware.selected = s.simulate ? 1 : 0;
        hardware.change = [this, &s](int) {
            s.simulate = !s.simulate;
            ctx_.save();
            note_ = "hardware mode applies after a restart";
        };
        list.push_back(hardware);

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
        release.options = {"RELEASE", "KEEP"};
        release.selected = s.release_on_exit ? 0 : 1;
        release.change = [this, &s](int) {
            s.release_on_exit = !s.release_on_exit;
            ctx_.save();
        };
        list.push_back(release);

        Field stop{"Stop all"};
        stop.value = "free every pin";
        stop.activate = [this]() {
            engine::ScriptHost::instance().stop();
            engine::PinEngine::instance().stop_all();
            hw::ClockOut::instance().stop();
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
