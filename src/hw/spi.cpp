/*
 * RTX Analyzer - SPI masters.
 *
 * SPDX-License-Identifier: MIT
 */

#include "spi.h"

#include "gpio.h"
#include "timing.h"

#include <algorithm>
#include <cstring>
#include <filesystem>

#if !USE_DESKTOP
#include <cerrno>
#include <fcntl.h>
#include <linux/spi/spidev.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace hw {

const char* spi_port_name(SpiPort port) {
    return port == SpiPort::Header ? "SPI0 KERNEL" : "SOFT PINS";
}

const std::vector<uint32_t>& spi_speeds() {
    static const std::vector<uint32_t> speeds{10000, 50000, 100000, 500000, 1000000,
                                              4000000, 8000000, 16000000, 32000000};
    return speeds;
}

std::vector<std::string> list_spi_devices() {
    std::vector<std::string> devices;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator("/dev", ec)) {
        const auto name = entry.path().filename().string();
        if (name.rfind("spidev", 0) == 0) {
            devices.push_back(entry.path().string());
        }
    }
    std::sort(devices.begin(), devices.end());
    return devices;
}

namespace {

uint8_t reverse_bits(uint8_t value) {
    value = static_cast<uint8_t>((value & 0xF0) >> 4 | (value & 0x0F) << 4);
    value = static_cast<uint8_t>((value & 0xCC) >> 2 | (value & 0x33) << 2);
    value = static_cast<uint8_t>((value & 0xAA) >> 1 | (value & 0x55) << 1);
    return value;
}

class KernelSpi final : public SpiBus {
public:
    ~KernelSpi() override { close(); }

    bool open(const SpiConfig& config, std::string& error) override {
        close();
        config_ = config;
#if USE_DESKTOP
        error = "no spidev on desktop";
        return false;
#else
        fd_ = ::open(config.device.c_str(), O_RDWR | O_CLOEXEC);
        if (fd_ < 0) {
            error = config.device + ": " + std::strerror(errno);
            if (errno == ENOENT) {
                error += " (enable spi in config.txt)";
            }
            return false;
        }
        uint8_t mode = static_cast<uint8_t>(config.mode & 3);
        if (ioctl(fd_, SPI_IOC_WR_MODE, &mode) < 0) {
            error = std::string("mode: ") + std::strerror(errno);
            close();
            return false;
        }
        uint8_t bits = static_cast<uint8_t>(config.bits);
        if (ioctl(fd_, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0) {
            error = std::string("bits: ") + std::strerror(errno);
            close();
            return false;
        }
        uint32_t speed = config.speed_hz;
        ioctl(fd_, SPI_IOC_WR_MAX_SPEED_HZ, &speed);
        // The BCM SPI controller has no LSB-first mode: reverse in software.
        return true;
#endif
    }

    void close() override {
#if !USE_DESKTOP
        if (fd_ >= 0) {
            ::close(fd_);
        }
#endif
        fd_ = -1;
    }

    bool transfer(const std::vector<uint8_t>& tx, std::vector<uint8_t>& rx, std::string& error) override {
#if USE_DESKTOP
        (void)tx;
        (void)rx;
        error = "not open";
        return false;
#else
        if (fd_ < 0) {
            error = "not open";
            return false;
        }
        std::vector<uint8_t> out = tx;
        if (config_.lsb_first) {
            for (auto& b : out) {
                b = reverse_bits(b);
            }
        }
        rx.assign(out.size(), 0);
        spi_ioc_transfer xfer{};
        xfer.tx_buf = reinterpret_cast<uintptr_t>(out.data());
        xfer.rx_buf = reinterpret_cast<uintptr_t>(rx.data());
        xfer.len = static_cast<uint32_t>(out.size());
        xfer.speed_hz = config_.speed_hz;
        xfer.bits_per_word = static_cast<uint8_t>(config_.bits);
        if (ioctl(fd_, SPI_IOC_MESSAGE(1), &xfer) < 0) {
            error = std::strerror(errno);
            return false;
        }
        if (config_.lsb_first) {
            for (auto& b : rx) {
                b = reverse_bits(b);
            }
        }
        return true;
#endif
    }

    std::string describe() const override { return config_.device; }

private:
    SpiConfig config_;
    int fd_{-1};
};

class SoftSpi final : public SpiBus {
public:
    ~SoftSpi() override { close(); }

    bool open(const SpiConfig& config, std::string& error) override {
        close();
        config_ = config;
        const std::vector<int> pins{config.sclk_gpio, config.mosi_gpio, config.miso_gpio, config.cs_gpio};
        for (size_t i = 0; i < pins.size(); ++i) {
            for (size_t j = i + 1; j < pins.size(); ++j) {
                if (pins[i] == pins[j]) {
                    error = "SPI pins must all differ";
                    return false;
                }
            }
        }
        auto& gpio = Gpio::instance();
        const int idle_clock = (config.mode & 2) ? 1 : 0;
        const int idle_cs = config.cs_active_high ? 0 : 1;
        struct Claim {
            int gpio;
            LineConfig line;
            const char* owner;
        };
        const Claim claims[] = {
            {config.sclk_gpio, {Direction::Output, Bias::Off, idle_clock, Edge::None}, "spi-sclk"},
            {config.mosi_gpio, {Direction::Output, Bias::Off, 0, Edge::None}, "spi-mosi"},
            {config.miso_gpio, {Direction::Input, Bias::Down, 0, Edge::None}, "spi-miso"},
            {config.cs_gpio, {Direction::Output, Bias::Off, idle_cs, Edge::None}, "spi-cs"},
        };
        for (const auto& claim : claims) {
            if (!gpio.claim(claim.gpio, claim.line, claim.owner, error)) {
                close_lines();
                return false;
            }
        }
        half_ns_ = 500000000ULL / std::max<uint32_t>(config.speed_hz, 1000);
        open_ = true;
        return true;
    }

    void close() override {
        if (open_) {
            close_lines();
        }
        open_ = false;
    }

    bool transfer(const std::vector<uint8_t>& tx, std::vector<uint8_t>& rx, std::string& error) override {
        if (!open_) {
            error = "not open";
            return false;
        }
        auto& gpio = Gpio::instance();
        const int cpol = (config_.mode >> 1) & 1;
        const int cpha = config_.mode & 1;
        rx.assign(tx.size(), 0);
        gpio.write(config_.cs_gpio, config_.cs_active_high ? 1 : 0);
        delay_ns(half_ns_);
        for (size_t i = 0; i < tx.size(); ++i) {
            uint8_t in = 0;
            for (int n = 0; n < config_.bits; ++n) {
                const int bit_index = config_.lsb_first ? n : (config_.bits - 1 - n);
                const int out_bit = (tx[i] >> bit_index) & 1;
                if (!cpha) {
                    gpio.write(config_.mosi_gpio, out_bit);
                    delay_ns(half_ns_);
                    gpio.write(config_.sclk_gpio, !cpol);
                    in |= static_cast<uint8_t>((gpio.read(config_.miso_gpio) & 1) << bit_index);
                    delay_ns(half_ns_);
                    gpio.write(config_.sclk_gpio, cpol);
                } else {
                    gpio.write(config_.sclk_gpio, !cpol);
                    gpio.write(config_.mosi_gpio, out_bit);
                    delay_ns(half_ns_);
                    gpio.write(config_.sclk_gpio, cpol);
                    in |= static_cast<uint8_t>((gpio.read(config_.miso_gpio) & 1) << bit_index);
                    delay_ns(half_ns_);
                }
            }
            rx[i] = in;
        }
        gpio.write(config_.cs_gpio, config_.cs_active_high ? 0 : 1);
        return true;
    }

    std::string describe() const override {
        return "soft CLK G" + std::to_string(config_.sclk_gpio) + " MOSI G" + std::to_string(config_.mosi_gpio) +
               " MISO G" + std::to_string(config_.miso_gpio) + " CS G" + std::to_string(config_.cs_gpio);
    }

private:
    void close_lines() {
        auto& gpio = Gpio::instance();
        for (int pin : {config_.sclk_gpio, config_.mosi_gpio, config_.miso_gpio, config_.cs_gpio}) {
            if (gpio.owner(pin).rfind("spi-", 0) == 0) {
                gpio.release(pin);
            }
        }
    }

    SpiConfig config_;
    bool open_{false};
    uint64_t half_ns_{5000};
};

// Simulated W25Q128 SPI NOR: JEDEC id, status, read data.
class SimSpi final : public SpiBus {
public:
    bool open(const SpiConfig& config, std::string& error) override {
        config_ = config;
        error.clear();
        return true;
    }
    void close() override {}
    bool transfer(const std::vector<uint8_t>& tx, std::vector<uint8_t>& rx, std::string& error) override {
        (void)error;
        rx.assign(tx.size(), 0xFF);
        if (tx.empty()) {
            return true;
        }
        switch (tx[0]) {
            case 0x9F: {
                const uint8_t id[] = {0xEF, 0x40, 0x18};
                for (size_t i = 1; i < rx.size() && i <= 3; ++i) {
                    rx[i] = id[i - 1];
                }
                break;
            }
            case 0x05:
                if (rx.size() > 1) {
                    rx[1] = 0x00;
                }
                break;
            case 0x03:
                for (size_t i = 4; i < rx.size(); ++i) {
                    rx[i] = static_cast<uint8_t>("RTX Analyzer sim flash"[(i - 4) % 22]);
                }
                break;
            default:
                // Loopback: MISO tied to MOSI, one byte late.
                for (size_t i = 1; i < rx.size(); ++i) {
                    rx[i] = tx[i - 1];
                }
                break;
        }
        return true;
    }
    std::string describe() const override { return "sim W25Q128 @ " + config_.device; }

private:
    SpiConfig config_;
};

} // namespace

std::unique_ptr<SpiBus> make_spi_for(const SpiConfig& config, bool simulate) {
    if (simulate) {
        return std::make_unique<SimSpi>();
    }
    if (config.port == SpiPort::Soft) {
        return std::make_unique<SoftSpi>();
    }
    return std::make_unique<KernelSpi>();
}

} // namespace hw
