/*
 * RTX Analyzer - shared screen helpers.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "board.h"
#include "gpio.h"
#include "pin_engine.h"

#include <cstdlib>
#include <fstream>

namespace ui {

PinStyle highlight_style() {
    return {theme().accent, theme().accent_fg};
}

PinStyle usage_style(int header_number) {
    const auto& t = theme();
    const auto& pin = hw::ext_header()[static_cast<size_t>(header_number - 1)];
    if (pin.kind != hw::PinKind::Gpio) {
        return default_pin_style(header_number);
    }
    auto& gpio = hw::Gpio::instance();
    const std::string owner = gpio.owner(pin.gpio);
    if (owner.empty()) {
        return default_pin_style(header_number);
    }
    if (owner == "pin" || owner == "script" || owner == "pin-watch") {
        auto& engine = engine::PinEngine::instance();
        if (engine.active(pin.gpio) && engine.setup(pin.gpio).behaviour == engine::Behaviour::Pwm) {
            return {t.pwm, 0x000000};
        }
        const auto config = gpio.config(pin.gpio);
        return config.direction == hw::Direction::Input ? PinStyle{t.in, 0x000000} : PinStyle{t.out, 0x000000};
    }
    return highlight_style();
}

std::vector<std::pair<std::string, PinStyle>> grove_cells(const std::string& use, bool highlight) {
    const auto& t = theme();
    const PinStyle power{t.power_bg, t.power_fg};
    const PinStyle idle{t.tile, t.dim};
    const PinStyle on = highlight ? highlight_style() : idle;
    if (use == "uart") {
        return {{"GND", {t.in, 0x000000}}, {"5V", power}, {"TX", on}, {"RX", on}};
    }
    if (use == "i2c") {
        return {{"GND", {t.in, 0x000000}}, {"5V", power}, {"SDA", on}, {"SCL", on}};
    }
    return {{"GND", power}, {"5V", power}, {"Y", idle}, {"W", idle}};
}

bool set_grove_mux(AppContext& ctx, bool i2c, std::string& error) {
    if (!ctx.settings.drive_grove_mux) {
        return true;
    }
    // On the stock image G4 belongs to the "grove_fun" gpio-led; use its
    // sysfs node when it is visible (not inside spkg's sandbox).
    {
        std::ofstream led("/sys/class/leds/grove_fun/brightness");
        if (led) {
            led << (i2c ? 1 : 0);
            led.flush();
            if (led) {
                return true;
            }
        }
    }
    hw::LineConfig line{hw::Direction::Output, hw::Bias::Off, i2c ? 1 : 0, hw::Edge::None};
    if (!hw::Gpio::instance().claim(hw::kGroveMuxGpio, line, "grove-mux", error)) {
        if (!i2c) {
            error.clear();  // grove_fun boots as 0 = UART already
            return true;
        }
        error = "Grove I2C needs grove_fun=1 (owned by the kernel LED driver)";
        return false;
    }
    hw::Gpio::instance().write(hw::kGroveMuxGpio, i2c ? 1 : 0);
    return true;
}

void release_grove_mux() {
    if (hw::Gpio::instance().owner(hw::kGroveMuxGpio) == "grove-mux") {
        hw::Gpio::instance().release(hw::kGroveMuxGpio);
    }
}

uint32_t parse_number(const std::string& input, uint32_t fallback) {
    std::string text;
    for (char c : input) {
        if (c != ' ' && c != '_') {
            text += c;
        }
    }
    if (text.empty()) {
        return fallback;
    }
    char* end = nullptr;
    double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str()) {
        return fallback;
    }
    std::string unit(end);
    for (auto& c : unit) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (unit == "k" || unit == "khz") {
        value *= 1e3;
    } else if (unit == "m" || unit == "mhz") {
        value *= 1e6;
    } else if (!unit.empty() && unit != "hz" && unit != "ms" && unit != "%" && unit != "bd") {
        return fallback;
    }
    if (value < 0) {
        return fallback;
    }
    return static_cast<uint32_t>(value);
}

} // namespace ui
