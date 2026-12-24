/*
 * RTX Analyzer - CardputerZero board description.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <array>
#include <string>
#include <vector>

namespace hw {

enum class PinKind {
    Gpio,
    Power,
    Ground,
};

// One position on the EXT 2.54 mm 14-pin header (odd row over even row).
struct HeaderPin {
    int number;          // 1..14 header position
    int gpio;            // BCM GPIO number, -1 for power / ground
    const char* name;    // short label shown in the pin strip ("G26", "5V", "SDA")
    const char* alt;     // default peripheral function, "" if none
    PinKind kind;
};

constexpr int kHeaderPinCount = 14;

const std::array<HeaderPin, kHeaderPinCount>& ext_header();

// Display order of the header as seen from the front: even row (14..2) then odd row (13..1).
const std::array<int, kHeaderPinCount>& ext_header_display_order();

// Grove HY2.0 side port: GND, 5V, Y, W. Y/W are shared with UART (G14/G15)
// or I2C (G2/G3); GPIO 4 drives the multiplexer.
constexpr int kGroveMuxGpio = 4;
constexpr int kUartTxGpio = 14;
constexpr int kUartRxGpio = 15;
constexpr int kI2cSdaGpio = 2;
constexpr int kI2cSclGpio = 3;
constexpr int kSpiSclkGpio = 11;
constexpr int kSpiMosiGpio = 10;
constexpr int kSpiMisoGpio = 9;
constexpr int kSpiCe1Gpio = 7;

// Every GPIO a user may freely pick for soft protocols / custom pins.
const std::vector<int>& user_gpios();

const HeaderPin* header_pin_for_gpio(int gpio);
std::string gpio_name(int gpio);           // "G22"
std::string gpio_with_pin(int gpio);       // "G22 · pin 5" or "G4 · mux"

// Returns the next / previous entry of user_gpios() relative to `gpio`.
int cycle_gpio(int gpio, int direction);

} // namespace hw
