/*
 * RTX Analyzer - clock outputs.
 *
 * The CardputerZero routes none of the SoC's hardware clock (GPCLK) or PWM
 * pins to the EXT header, so a clock is made in one of three ways:
 *
 *  - SPI:  G11 (SCLK) toggles at the SPI rate, up to tens of MHz, in bursts
 *          of 32768 cycles with a short gap between transfers.
 *  - UART: G14 (TX) sends 0x55 back to back. With 8N1 framing that is a
 *          perfectly alternating bit stream, so a continuous square wave at
 *          baud / 2 (up to about 2 MHz).
 *  - SOFT: any free GPIO, toggled by a real-time thread (up to ~50 kHz,
 *          with some jitter), with an adjustable duty cycle.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace hw {

enum class ClockMethod {
    Soft,
    Uart,
    Spi,
};

const char* clock_method_name(ClockMethod method);

struct ClockConfig {
    int gpio{26};
    ClockMethod method{ClockMethod::Soft};
    uint32_t hz{1000};
    int duty{50};  // soft only
    std::string uart_device{"/dev/serial0"};
    std::string spi_device{"/dev/spidev0.1"};
};

// Methods that can drive a pin, fastest first.
std::vector<ClockMethod> clock_methods_for(int gpio);
uint32_t clock_min_hz(ClockMethod method);
uint32_t clock_max_hz(ClockMethod method);
const std::vector<uint32_t>& clock_presets(ClockMethod method);

struct ClockStatus {
    bool running{false};
    ClockConfig config;
    double actual_hz{0};
    std::string note;
    std::string error;
};

class ClockOut {
public:
    static ClockOut& instance();

    bool start(const ClockConfig& config, bool simulate, std::string& error);
    void stop();
    bool running() const;
    ClockStatus status() const;

private:
    ClockOut() = default;
    ~ClockOut();
    struct Impl;
    Impl* impl();
    Impl* impl_{nullptr};
};

} // namespace hw
