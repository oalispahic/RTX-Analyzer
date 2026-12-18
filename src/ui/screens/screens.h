/*
 * RTX Analyzer - screen factories and shared screen helpers.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "draw.h"
#include "shell.h"

#include <memory>
#include <string>

namespace ui {

std::unique_ptr<Screen> make_home_screen(AppContext& ctx);
std::unique_ptr<Screen> make_uart_screen(AppContext& ctx);
std::unique_ptr<Screen> make_i2c_screen(AppContext& ctx);
std::unique_ptr<Screen> make_spi_screen(AppContext& ctx);
std::unique_ptr<Screen> make_gpio_screen(AppContext& ctx);
std::unique_ptr<Screen> make_clock_screen(AppContext& ctx);
std::unique_ptr<Screen> make_wire_screen(AppContext& ctx);
std::unique_ptr<Screen> make_power_screen(AppContext& ctx);
std::unique_ptr<Screen> make_settings_screen(AppContext& ctx);

// Pin strip colors from live usage (engine, scripts, protocol owners).
PinStyle usage_style(int header_number);
PinStyle highlight_style();
// Grove column cells for the current mux use: "uart", "i2c" or "" (idle).
std::vector<std::pair<std::string, PinStyle>> grove_cells(const std::string& use, bool highlight);

// Drives the Grove mux (G4): LOW = UART, HIGH = I2C. Returns false with an
// error when the line cannot be claimed (simulated runs always succeed).
bool set_grove_mux(AppContext& ctx, bool i2c, std::string& error);
void release_grove_mux();

// Cycles an integer through a preset list (snapping to the nearest entry).
template <typename T>
T cycle_preset(const std::vector<T>& presets, T value, int direction) {
    if (presets.empty()) {
        return value;
    }
    size_t index = 0;
    for (size_t i = 0; i < presets.size(); ++i) {
        if (presets[i] <= value) {
            index = i;
        }
    }
    if (direction > 0) {
        if (presets[index] > value) {
            return presets[index];
        }
        return index + 1 < presets.size() ? presets[index + 1] : presets.back();
    }
    if (presets[index] < value) {
        return presets[index];
    }
    return index > 0 ? presets[index - 1] : presets.front();
}

uint32_t parse_number(const std::string& text, uint32_t fallback);

} // namespace ui
