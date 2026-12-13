/*
 * RTX Analyzer - I2C masters.
 *
 * SPDX-License-Identifier: MIT
 */

#include "i2c.h"

#include "gpio.h"
#include "timing.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <map>

#if !USE_DESKTOP
#include <cerrno>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace hw {

const char* i2c_port_name(I2cPort port) {
    switch (port) {
        case I2cPort::Header:
            return "EXT HEADER";
        case I2cPort::Grove:
            return "GROVE";
        case I2cPort::Soft:
            return "SOFT PINS";
    }
    return "?";
}

const std::vector<uint32_t>& i2c_speeds() {
    static const std::vector<uint32_t> speeds{10000, 50000, 100000, 400000};
    return speeds;
}

std::vector<std::string> list_i2c_devices() {
    std::vector<std::string> devices;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator("/dev", ec)) {
        const auto name = entry.path().filename().string();
        if (name.rfind("i2c-", 0) == 0) {
            devices.push_back(entry.path().string());
        }
    }
    std::sort(devices.begin(), devices.end());
    return devices;
}

std::string i2c_guess(uint8_t address) {
    switch (address) {
        case 0x0C: return "AK09916 mag";
        case 0x10: return "ES8389 codec";  // BMM150 sits behind the BMI270
        case 0x18: case 0x19: return "LIS3DH accel";
        case 0x1E: return "HMC5883 mag";
        case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
            return "PCF8574/MCP23017";
        case 0x29: return "VL53L0X ToF";
        case 0x32: return "RX8130 RTC";
        case 0x34: return "TCA8418 keybd";
        case 0x4F: return "M5IOE1 io exp";
        case 0x38: return "AHT20 / FT6x36";
        case 0x39: return "APDS9960";
        case 0x3C: case 0x3D: return "SSD1306 OLED";
        case 0x40: return "INA219/HTU21";
        case 0x44: case 0x45: return "SHT3x";
        case 0x48: case 0x49: case 0x4A: case 0x4B: return "ADS1115/TMP102";
        case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
            return "EEPROM 24Cxx";
        case 0x5A: return "MLX90614";
        case 0x60: return "Si5351/ATECC";
        case 0x62: return "SCD4x CO2";
        case 0x68: return "BMI270 / RTC";
        case 0x69: return "MPU6050/ICM";
        case 0x70: return "TCA9548 mux";
        case 0x76: case 0x77: return "BME280/BMP";
        default: return "unknown";
    }
}

namespace {

// ---------------------------------------------------------------------------
// Kernel I2C via I2C_RDWR.
// ---------------------------------------------------------------------------
class KernelI2c final : public I2cBus {
public:
    ~KernelI2c() override { close(); }

    bool open(const I2cConfig& config, std::string& error) override {
        close();
        config_ = config;
#if USE_DESKTOP
        error = "no kernel I2C on desktop";
        return false;
#else
        fd_ = ::open(config.device.c_str(), O_RDWR | O_CLOEXEC);
        if (fd_ < 0) {
            error = config.device + ": " + std::strerror(errno);
            if (errno == ENOENT) {
                error += " (enable i2c in config.txt)";
            }
            return false;
        }
        unsigned long funcs = 0;
        ioctl(fd_, I2C_FUNCS, &funcs);
        funcs_ = funcs;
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

    bool probe(uint8_t address) override {
#if USE_DESKTOP
        (void)address;
        return false;
#else
        if (fd_ < 0) {
            return false;
        }
        // Same strategy as i2cdetect: a read for EEPROM-ish ranges, a quick
        // write elsewhere, falling back to a 1-byte read if quick is missing.
        if (ioctl(fd_, I2C_SLAVE, address) < 0) {
            return errno == EBUSY;  // claimed by a kernel driver: present
        }
        i2c_smbus_ioctl_data args{};
        i2c_smbus_data data{};
        const bool use_read = (address >= 0x30 && address <= 0x37) || (address >= 0x50 && address <= 0x5F) ||
                              !(funcs_ & I2C_FUNC_SMBUS_QUICK);
        if (use_read) {
            args.read_write = I2C_SMBUS_READ;
            args.command = 0;
            args.size = I2C_SMBUS_BYTE;
            args.data = &data;
        } else {
            args.read_write = I2C_SMBUS_WRITE;
            args.command = 0;
            args.size = I2C_SMBUS_QUICK;
            args.data = nullptr;
        }
        return ioctl(fd_, I2C_SMBUS, &args) >= 0;
#endif
    }

    bool transfer(uint8_t address,
                  const std::vector<uint8_t>& tx,
                  std::vector<uint8_t>& rx,
                  size_t rx_len,
                  std::string& error) override {
#if USE_DESKTOP
        (void)address;
        (void)tx;
        (void)rx;
        (void)rx_len;
        error = "not open";
        return false;
#else
        if (fd_ < 0) {
            error = "bus not open";
            return false;
        }
        rx.assign(rx_len, 0);
        std::array<i2c_msg, 2> messages{};
        int count = 0;
        std::vector<uint8_t> tx_copy = tx;
        if (!tx_copy.empty()) {
            messages[count].addr = address;
            messages[count].flags = 0;
            messages[count].len = static_cast<__u16>(tx_copy.size());
            messages[count].buf = tx_copy.data();
            ++count;
        }
        if (rx_len > 0) {
            messages[count].addr = address;
            messages[count].flags = I2C_M_RD;
            messages[count].len = static_cast<__u16>(rx_len);
            messages[count].buf = rx.data();
            ++count;
        }
        if (count == 0) {
            return probe(address);
        }
        i2c_rdwr_ioctl_data data{messages.data(), static_cast<__u32>(count)};
        if (ioctl(fd_, I2C_RDWR, &data) < 0) {
            error = std::strerror(errno);
            if (errno == ENXIO || errno == EREMOTEIO) {
                error = "NACK from 0x" + to_hex(address);
            }
            return false;
        }
        return true;
#endif
    }

    std::string describe() const override { return config_.device; }

private:
    static std::string to_hex(uint8_t value) {
        char text[4];
        std::snprintf(text, sizeof(text), "%02X", value);
        return text;
    }

    I2cConfig config_;
    int fd_{-1};
    unsigned long funcs_{0};
};

// ---------------------------------------------------------------------------
// Bit-banged master: lines are open-drain outputs (released = high via the
// pull-up), clock stretching honoured with a timeout.
// ---------------------------------------------------------------------------
class SoftI2c final : public I2cBus {
public:
    ~SoftI2c() override { close(); }

    bool open(const I2cConfig& config, std::string& error) override {
        close();
        config_ = config;
        if (config.sda_gpio == config.scl_gpio) {
            error = "SDA and SCL must differ";
            return false;
        }
        auto& gpio = Gpio::instance();
        LineConfig line{Direction::OpenDrain, config.internal_pullups ? Bias::Up : Bias::Off, 1, Edge::None};
        if (!gpio.claim(config.sda_gpio, line, "i2c-sda", error)) {
            return false;
        }
        if (!gpio.claim(config.scl_gpio, line, "i2c-scl", error)) {
            gpio.release(config.sda_gpio);
            return false;
        }
        half_ns_ = 500000000ULL / std::max<uint32_t>(config.speed_hz, 1000);
        open_ = true;
        // Bus recovery: clock out a stuck slave.
        for (int i = 0; i < 9 && read_sda() == 0; ++i) {
            scl(0);
            wait();
            scl(1);
            wait();
        }
        stop();
        return true;
    }

    void close() override {
        if (!open_) {
            return;
        }
        Gpio::instance().release(config_.sda_gpio);
        Gpio::instance().release(config_.scl_gpio);
        open_ = false;
    }

    bool probe(uint8_t address) override {
        if (!open_) {
            return false;
        }
        start();
        const bool ack = write_byte(static_cast<uint8_t>(address << 1));
        stop();
        return ack;
    }

    bool transfer(uint8_t address,
                  const std::vector<uint8_t>& tx,
                  std::vector<uint8_t>& rx,
                  size_t rx_len,
                  std::string& error) override {
        if (!open_) {
            error = "bus not open";
            return false;
        }
        rx.clear();
        if (!tx.empty()) {
            start();
            if (!write_byte(static_cast<uint8_t>(address << 1))) {
                stop();
                error = "NACK on address";
                return false;
            }
            for (size_t i = 0; i < tx.size(); ++i) {
                if (!write_byte(tx[i])) {
                    stop();
                    error = "NACK on byte " + std::to_string(i);
                    return false;
                }
            }
        }
        if (rx_len > 0) {
            start();
            if (!write_byte(static_cast<uint8_t>((address << 1) | 1))) {
                stop();
                error = "NACK on read address";
                return false;
            }
            for (size_t i = 0; i < rx_len; ++i) {
                rx.push_back(read_byte(i + 1 < rx_len));
            }
        }
        stop();
        if (stretch_timeout_) {
            stretch_timeout_ = false;
            error = "SCL held low (stretch timeout)";
            return false;
        }
        return true;
    }

    std::string describe() const override {
        return "soft SDA G" + std::to_string(config_.sda_gpio) + " SCL G" + std::to_string(config_.scl_gpio);
    }

private:
    void wait() const { delay_ns(half_ns_); }
    void sda(int v) { Gpio::instance().write(config_.sda_gpio, v); }
    int read_sda() { return Gpio::instance().read(config_.sda_gpio); }

    void scl(int v) {
        Gpio::instance().write(config_.scl_gpio, v);
        if (v) {
            const uint64_t deadline = now_ns() + 25000000ULL;
            while (Gpio::instance().read(config_.scl_gpio) == 0) {
                if (now_ns() > deadline) {
                    stretch_timeout_ = true;
                    break;
                }
            }
        }
    }

    void start() {
        sda(1);
        scl(1);
        wait();
        sda(0);
        wait();
        scl(0);
        wait();
    }

    void stop() {
        sda(0);
        wait();
        scl(1);
        wait();
        sda(1);
        wait();
    }

    bool write_byte(uint8_t value) {
        for (int bit = 7; bit >= 0; --bit) {
            sda((value >> bit) & 1);
            wait();
            scl(1);
            wait();
            scl(0);
        }
        sda(1);
        wait();
        scl(1);
        wait();
        const bool ack = read_sda() == 0;
        scl(0);
        wait();
        return ack;
    }

    uint8_t read_byte(bool ack) {
        uint8_t value = 0;
        sda(1);
        for (int bit = 7; bit >= 0; --bit) {
            wait();
            scl(1);
            wait();
            value = static_cast<uint8_t>((value << 1) | (read_sda() & 1));
            scl(0);
        }
        sda(ack ? 0 : 1);
        wait();
        scl(1);
        wait();
        scl(0);
        sda(1);
        return value;
    }

    I2cConfig config_;
    bool open_{false};
    bool stretch_timeout_{false};
    uint64_t half_ns_{5000};
};

// ---------------------------------------------------------------------------
// Simulated bus: register files for the on-board parts plus an external OLED.
// ---------------------------------------------------------------------------
class SimI2c final : public I2cBus {
public:
    bool open(const I2cConfig& config, std::string& error) override {
        config_ = config;
        error.clear();
        devices_.clear();
        auto add = [&](uint8_t address, std::initializer_list<std::pair<uint8_t, uint8_t>> regs) {
            auto& file = devices_[address];
            file.fill(0);
            for (const auto& [reg, value] : regs) {
                file[reg] = value;
            }
        };
        add(0x10, {{0xFD, 0x83}, {0xFE, 0x89}});      // codec chip id
        add(0x32, {{0x10, 0x30}, {0x11, 0x41}, {0x12, 0x21}});  // RTC seconds/minutes/hours
        add(0x34, {{0x01, 0x00}});                       // TCA8418 CFG
        add(0x3C, {{0x00, 0x43}});                       // OLED status
        add(0x4F, {{0x00, 0x00}});                       // M5IOE1
        add(0x68, {{0x00, 0x24}});                       // BMI270 CHIP_ID
        return true;
    }

    void close() override {}

    bool probe(uint8_t address) override { return devices_.count(address) != 0; }

    bool transfer(uint8_t address,
                  const std::vector<uint8_t>& tx,
                  std::vector<uint8_t>& rx,
                  size_t rx_len,
                  std::string& error) override {
        auto it = devices_.find(address);
        if (it == devices_.end()) {
            error = "NACK (sim)";
            return false;
        }
        auto& file = it->second;
        uint8_t pointer = pointers_[address];
        if (!tx.empty()) {
            pointer = tx[0];
            for (size_t i = 1; i < tx.size(); ++i) {
                file[static_cast<uint8_t>(pointer + i - 1)] = tx[i];
            }
        }
        rx.clear();
        for (size_t i = 0; i < rx_len; ++i) {
            rx.push_back(file[static_cast<uint8_t>(pointer + i)]);
        }
        pointers_[address] = static_cast<uint8_t>(pointer + rx_len);
        return true;
    }

    std::string describe() const override { return "sim:" + config_.device; }

private:
    I2cConfig config_;
    std::map<uint8_t, std::array<uint8_t, 256>> devices_;
    std::map<uint8_t, uint8_t> pointers_;
};

} // namespace

std::unique_ptr<I2cBus> make_i2c_for(const I2cConfig& config, bool simulate) {
    if (simulate) {
        return std::make_unique<SimI2c>();
    }
    if (config.port == I2cPort::Soft) {
        return std::make_unique<SoftI2c>();
    }
    return std::make_unique<KernelI2c>();
}

} // namespace hw
