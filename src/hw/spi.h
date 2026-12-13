/*
 * RTX Analyzer - SPI masters: kernel spidev, bit-banged on any GPIOs, and a
 * simulated SPI NOR flash.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace hw {

enum class SpiPort {
    Header,  // kernel SPI0 on EXT pins 7/9/11/13 (spidev0.x)
    Soft,    // bit-banged on any four GPIOs
};

const char* spi_port_name(SpiPort port);

struct SpiConfig {
    SpiPort port{SpiPort::Header};
    std::string device{"/dev/spidev0.1"};
    int mode{0};               // 0..3 (CPOL << 1 | CPHA)
    uint32_t speed_hz{1000000};
    bool lsb_first{false};
    int bits{8};
    int sclk_gpio{11};
    int mosi_gpio{10};
    int miso_gpio{9};
    int cs_gpio{7};
    bool cs_active_high{false};
};

class SpiBus {
public:
    virtual ~SpiBus() = default;
    virtual bool open(const SpiConfig& config, std::string& error) = 0;
    virtual void close() = 0;
    virtual bool transfer(const std::vector<uint8_t>& tx, std::vector<uint8_t>& rx, std::string& error) = 0;
    virtual std::string describe() const = 0;
};

std::unique_ptr<SpiBus> make_spi_for(const SpiConfig& config, bool simulate);

std::vector<std::string> list_spi_devices();
const std::vector<uint32_t>& spi_speeds();

} // namespace hw
