/*
 * RTX Analyzer - screen factories and shared screen helpers.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "draw.h"
#include "pin_engine.h"
#include "shell.h"

#include <functional>
#include <memory>
#include <initializer_list>
#include <string>

namespace ui {

std::unique_ptr<Screen> make_home_screen(AppContext& ctx);
std::unique_ptr<Screen> make_uart_screen(AppContext& ctx);
std::unique_ptr<Screen> make_i2c_screen(AppContext& ctx);
std::unique_ptr<Screen> make_spi_screen(AppContext& ctx);
std::unique_ptr<Screen> make_gpio_screen(AppContext& ctx);
std::unique_ptr<Screen> make_clock_screen(AppContext& ctx);
// Signal builder, shown inside the CLK page; on_exit returns to the clock.
std::unique_ptr<Screen> make_signal_screen(AppContext& ctx, std::function<void()> on_exit);
std::unique_ptr<Screen> make_wire_screen(AppContext& ctx);
std::unique_ptr<Screen> make_power_screen(AppContext& ctx);
std::unique_ptr<Screen> make_settings_screen(AppContext& ctx);

// Header pad colour from live usage (engine, scripts, protocol owners):
// green out, cyan in, pink PWM, yellow protocol; kNone when unused.
uint32_t usage_color(int header_number);
// Pad colour that marks the header pins in `numbers` yellow, others by usage.
uint32_t pads_with(int header_number, std::initializer_list<int> numbers);

// One-line summary of a pin's behaviour ("blink 500 ms 50 %").
std::string behaviour_summary(const engine::PinSetup& setup);
// Short role for a pin-map cell ("blink", "input", "free").
std::string behaviour_role(const engine::PinSetup& setup);

// Hold-Tab pin map cells.
enum class PinCellState {
    InUse,
    Free,
    NotInMode,
    Locked,
    Power,
};

struct PinCell {
    std::string big;   // "G22", "5V"
    std::string role;  // "blink", "TX", "gnd"
    std::string info;  // "Pin 5 · G22 Blink 500 ms · OUT"
    PinCellState state{PinCellState::NotInMode};
};

PinCell pin_map_cell(const AppContext& ctx, PinMapMode mode, int header_number);
// Grove column: 0 GND, 1 5V, 2 Y, 3 W.
PinCell grove_cell(const AppContext& ctx, PinMapMode mode, int index);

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
