/*
 * RTX Analyzer - persisted settings (theme, protocol setups, custom pins).
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "clock.h"
#include "i2c.h"
#include "pin_engine.h"
#include "power.h"
#include "serial.h"
#include "signal_out.h"
#include "spi.h"

#include <string>
#include <vector>

namespace core {

enum class ThemeId {
    Turbo,     // DOS blue
    Modern,    // navy, Inter + JetBrains Mono (default)
    Phosphor,  // CRT green
};

enum class LineEnding {
    None,
    Cr,
    Lf,
    CrLf,
};

const char* line_ending_name(LineEnding eol);

struct UartOptions {
    LineEnding eol{LineEnding::CrLf};
    bool echo{true};
    bool hex_view{false};
    bool hex_send{false};
    bool timestamps{true};
};

struct Settings {
    ThemeId theme{ThemeId::Modern};
    int text_size{1};            // terminal text: 0 S, 1 M, 2 L
    bool grove_left{false};
    bool drive_grove_mux{true};  // set G4 for the Grove port (LOW = UART, HIGH = I2C)
    bool simulate{false};        // force simulated hardware
    std::string gpio_chip{"auto"};
    bool release_on_exit{true};
    bool live_share{false};      // "Open to SSH": serve the live stream to `rtx_analyzer attach`

    hw::SerialConfig uart;
    UartOptions uart_options;
    hw::I2cConfig i2c;
    hw::SpiConfig spi;
    std::string spi_tx{"9F 00 00 00"};
    hw::ClockConfig clock;
    hw::SignalConfig signal{26, 1, false, hw::default_signal_steps()};
    bool power_on_start{true};  // bring up 5V rails / EXT GPIO mode at launch
    hw::PowerWants power;
    int wire_mode{0};           // 0 UART loopback, 1 GPIO pair, 2 find wire
    int wire_a{23};
    int wire_b{22};
    std::vector<engine::PinSetup> pins;  // custom GPIO page drafts
    std::string last_script;
};

std::string config_dir();
std::string config_file();
std::string scripts_dir();
std::string system_config_file();

bool load_settings(const std::string& path, Settings& settings, std::string& error);
bool save_settings(const std::string& path, const Settings& settings, std::string& error);

// Returns the draft for a GPIO, creating a free entry if needed.
engine::PinSetup& pin_draft(Settings& settings, int gpio);

} // namespace core
