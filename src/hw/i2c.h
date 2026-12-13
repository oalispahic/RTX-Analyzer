/*
 * RTX Analyzer - I2C masters: kernel /dev/i2c-N, bit-banged on any two GPIOs,
 * and a simulated bus with a few well known devices.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace hw {

enum class I2cPort {
    Header,  // EXT pins 8/10 (G2/G3) on the kernel bus
    Grove,   // same bus routed to the Grove port through the G4 mux
    Soft,    // bit-banged on any two GPIOs
};

const char* i2c_port_name(I2cPort port);

struct I2cConfig {
    I2cPort port{I2cPort::Header};
    std::string device{"/dev/i2c-1"};
    int sda_gpio{2};
    int scl_gpio{3};
    uint32_t speed_hz{100000};
    bool internal_pullups{true};
};

class I2cBus {
public:
    virtual ~I2cBus() = default;
    virtual bool open(const I2cConfig& config, std::string& error) = 0;
    virtual void close() = 0;
    virtual bool probe(uint8_t address) = 0;
    // Writes `tx` (may be empty) then reads `rx_len` bytes with a repeated start.
    virtual bool transfer(uint8_t address,
                          const std::vector<uint8_t>& tx,
                          std::vector<uint8_t>& rx,
                          size_t rx_len,
                          std::string& error) = 0;
    virtual std::string describe() const = 0;
};

std::unique_ptr<I2cBus> make_i2c_for(const I2cConfig& config, bool simulate);

std::vector<std::string> list_i2c_devices();
const std::vector<uint32_t>& i2c_speeds();

// Human hint for a 7-bit address ("SSD1306 OLED", "BMI270 IMU" ...).
std::string i2c_guess(uint8_t address);

} // namespace hw
