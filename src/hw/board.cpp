/*
 * RTX Analyzer - CardputerZero board description.
 *
 * SPDX-License-Identifier: MIT
 */

#include "board.h"

#include <algorithm>

namespace hw {

const std::array<HeaderPin, kHeaderPinCount>& ext_header() {
    static const std::array<HeaderPin, kHeaderPinCount> pins{{
        {1, 26, "G26", "", PinKind::Gpio},
        {2, -1, "5V", "", PinKind::Power},
        {3, 23, "G23", "", PinKind::Gpio},
        {4, -1, "GND", "", PinKind::Ground},
        {5, 22, "G22", "", PinKind::Gpio},
        {6, -1, "5VO", "", PinKind::Power},
        {7, 11, "G11", "SPI CLK", PinKind::Gpio},
        {8, 2, "SDA", "I2C SDA", PinKind::Gpio},
        {9, 10, "G10", "SPI MOSI", PinKind::Gpio},
        {10, 3, "SCL", "I2C SCL", PinKind::Gpio},
        {11, 9, "G9", "SPI MISO", PinKind::Gpio},
        {12, 14, "G14", "UART TX", PinKind::Gpio},
        {13, 7, "G7", "SPI CE1", PinKind::Gpio},
        {14, 15, "G15", "UART RX", PinKind::Gpio},
    }};
    return pins;
}

const std::array<int, kHeaderPinCount>& ext_header_display_order() {
    // As seen from the front (screen and keyboard facing you), looking down at
    // the top edge: the even row is the far one and pin 1 is bottom right.
    static const std::array<int, kHeaderPinCount> order{14, 12, 10, 8, 6, 4, 2, 13, 11, 9, 7, 5, 3, 1};
    return order;
}

const std::vector<int>& user_gpios() {
    // Header GPIOs in physical order. G2/G3 are left out on purpose: they carry
    // the internal I2C1 bus (keyboard, IMU, RTC, codec) and must stay on the
    // kernel driver.
    static const std::vector<int> gpios{26, 23, 22, 11, 10, 9, 7, 14, 15};
    return gpios;
}

const HeaderPin* header_pin_for_gpio(int gpio) {
    for (const auto& pin : ext_header()) {
        if (pin.gpio == gpio) {
            return &pin;
        }
    }
    return nullptr;
}

std::string gpio_name(int gpio) {
    if (gpio < 0) {
        return "--";
    }
    return "G" + std::to_string(gpio);
}

std::string gpio_with_pin(int gpio) {
    if (const auto* pin = header_pin_for_gpio(gpio)) {
        return gpio_name(gpio) + " \xC2\xB7 pin " + std::to_string(pin->number);
    }
    if (gpio == kGroveMuxGpio) {
        return gpio_name(gpio) + " \xC2\xB7 mux";
    }
    return gpio_name(gpio);
}

int cycle_gpio(int gpio, int direction) {
    const auto& list = user_gpios();
    auto it = std::find(list.begin(), list.end(), gpio);
    int index = it == list.end() ? 0 : static_cast<int>(it - list.begin());
    const int count = static_cast<int>(list.size());
    index = ((index + direction) % count + count) % count;
    return list[static_cast<size_t>(index)];
}

} // namespace hw
