/*
 * RTX Analyzer - CardputerZero IO bring-up.
 *
 * SPDX-License-Identifier: MIT
 */

#include "power.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <sstream>
#include <thread>

#if defined(__linux__)
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace hw {
namespace {

constexpr const char* kLeds = "/sys/class/leds/";
constexpr int kExpanderAddr = 0x4F;
constexpr uint8_t kRegModeL = 0x03;
constexpr uint8_t kRegModeH = 0x04;
constexpr uint8_t kRegOutL = 0x05;
constexpr uint8_t kRegOutH = 0x06;

struct ExpanderBit {
    uint8_t mode_reg;
    uint8_t out_reg;
    uint8_t bit;
};

constexpr ExpanderBit kExtUsbGpioFun{kRegModeL, kRegOutL, 1u << 0};  // IO1
constexpr ExpanderBit kGrove5v{kRegModeL, kRegOutL, 1u << 3};        // IO4
constexpr ExpanderBit kExt5v{kRegModeH, kRegOutH, 1u << 4};          // IO13

long now_ms() {
    using namespace std::chrono;
    return static_cast<long>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

// ---- sysfs LED nodes (work outside the sandbox) ---------------------------

int read_led(const char* name) {
    std::ifstream in(std::string(kLeds) + name + "/brightness");
    int v = -1;
    if (in >> v) {
        return v > 0 ? 1 : 0;
    }
    return -1;
}

bool write_led(const char* name, int value) {
    const std::string base = std::string(kLeds) + name;
    {
        std::ofstream trig(base + "/trigger");
        if (trig) {
            trig << "none";
        }
    }
    std::ofstream out(base + "/brightness");
    if (!out) {
        return false;
    }
    out << value;
    out.flush();
    return static_cast<bool>(out);
}

// ---- M5IOE1 over i2c-dev ---------------------------------------------------

#if defined(__linux__)
class Expander {
public:
    ~Expander() {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }

    bool open(std::string& error) {
        for (const char* dev : {"/dev/i2c-1", "/dev/i2c-0"}) {
            fd_ = ::open(dev, O_RDWR | O_CLOEXEC);
            if (fd_ >= 0) {
                // The kernel m5ioe1 driver owns 0x4F; FORCE shares the address.
                if (ioctl(fd_, I2C_SLAVE_FORCE, kExpanderAddr) < 0) {
                    error = std::string("I2C_SLAVE_FORCE: ") + std::strerror(errno);
                    ::close(fd_);
                    fd_ = -1;
                    continue;
                }
                wake();
                uint8_t probe = 0;
                if (read(kRegModeL, probe)) {
                    return true;
                }
                error = std::string(dev) + ": expander at 0x4F does not answer";
                ::close(fd_);
                fd_ = -1;
            } else if (error.empty()) {
                error = std::string(dev) + ": " + std::strerror(errno);
            }
        }
        return false;
    }

    // The expander can sleep; any START/STOP wakes it.
    void wake() {
        i2c_smbus_ioctl_data args{};
        args.read_write = I2C_SMBUS_WRITE;
        args.size = I2C_SMBUS_QUICK;
        ioctl(fd_, I2C_SMBUS, &args);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    bool read(uint8_t reg, uint8_t& value) {
        for (int attempt = 0; attempt < 5; ++attempt) {
            i2c_smbus_data data{};
            i2c_smbus_ioctl_data args{};
            args.read_write = I2C_SMBUS_READ;
            args.command = reg;
            args.size = I2C_SMBUS_BYTE_DATA;
            args.data = &data;
            if (ioctl(fd_, I2C_SMBUS, &args) == 0) {
                value = data.byte;
                return true;
            }
            wake();
        }
        return false;
    }

    bool write(uint8_t reg, uint8_t value) {
        for (int attempt = 0; attempt < 5; ++attempt) {
            i2c_smbus_data data{};
            data.byte = value;
            i2c_smbus_ioctl_data args{};
            args.read_write = I2C_SMBUS_WRITE;
            args.command = reg;
            args.size = I2C_SMBUS_BYTE_DATA;
            args.data = &data;
            if (ioctl(fd_, I2C_SMBUS, &args) == 0) {
                return true;
            }
            wake();
        }
        return false;
    }

    // Returns 1/0 for an output pin's level, -1 when it is not an output.
    int get(const ExpanderBit& b) {
        uint8_t mode = 0;
        uint8_t out = 0;
        if (!read(b.mode_reg, mode) || !read(b.out_reg, out)) {
            return -2;
        }
        if (!(mode & b.bit)) {
            return -1;
        }
        return (out & b.bit) ? 1 : 0;
    }

    // Drives the pin as an output at `level`; read-modify-write, then verify.
    bool set(const ExpanderBit& b, bool level, std::string& error) {
        uint8_t out = 0;
        if (!read(b.out_reg, out)) {
            error = "read failed";
            return false;
        }
        const uint8_t want_out = level ? (out | b.bit) : (out & ~b.bit);
        // Set the level first so the pin never glitches when it becomes an output.
        if (want_out != out && !write(b.out_reg, want_out)) {
            error = "write failed";
            return false;
        }
        uint8_t mode = 0;
        if (!read(b.mode_reg, mode)) {
            error = "read failed";
            return false;
        }
        if (!(mode & b.bit) && !write(b.mode_reg, static_cast<uint8_t>(mode | b.bit))) {
            error = "write failed";
            return false;
        }
        if (get(b) != (level ? 1 : 0)) {
            error = "did not stick";
            return false;
        }
        return true;
    }

private:
    int fd_{-1};
};
#endif

void apply_rail(RailStatus& rail, const char* led, bool level_on, bool want, bool apply, bool simulate,
                void* expander_ptr, bool expander_ok) {
    rail.wanted = want;
    const int target = level_on ? (want ? 1 : 0) : (want ? 0 : 1);  // raw level for the wanted state
    if (simulate) {
        rail.state = want ? RailState::On : RailState::Off;
        rail.via = "sim";
        return;
    }
    // 1) sysfs, when it exists and is writable (outside spkg's sandbox).
    int raw = read_led(led);
    if (raw >= 0) {
        if (apply && raw != target && write_led(led, target)) {
            raw = read_led(led);
        }
        rail.via = "sysfs";
        if (raw == target || !expander_ok) {
            const bool on = level_on ? raw == 1 : raw == 0;
            rail.state = on ? RailState::On : RailState::Off;
            return;
        }
    }
#if defined(__linux__)
    // 2) the expander directly.
    if (expander_ok) {
        auto* ex = static_cast<Expander*>(expander_ptr);
        const ExpanderBit& bit = std::strcmp(led, "ext_5v_out") == 0     ? kExt5v
                                 : std::strcmp(led, "grove_5v_out") == 0 ? kGrove5v
                                                                         : kExtUsbGpioFun;
        int level = ex->get(bit);
        if (apply && level != target) {
            std::string err;
            if (!ex->set(bit, target == 1, err)) {
                rail.error = err;
            }
            level = ex->get(bit);
        }
        rail.via = "i2c 0x4F";
        if (level == -2) {
            rail.state = RailState::Unknown;
            rail.error = "expander read failed";
        } else {
            // A pin that is not an output reads as "off" (5V switch open, pins 1/3 on GPIO by pull).
            const int effective = level < 0 ? 0 : level;
            const bool on = level_on ? effective == 1 : effective == 0;
            rail.state = on ? RailState::On : RailState::Off;
        }
        return;
    }
#endif
    (void)expander_ptr;
    if (rail.via.empty()) {
        rail.state = RailState::Unknown;
        if (rail.error.empty()) {
            rail.error = "no sysfs node and no expander access";
        }
    }
}

std::string read_file(const std::string& path) {
    std::ifstream in(path);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

UartStatus check_uart(bool simulate, bool pins_dirty) {
    UartStatus u;
    if (simulate) {
        u.device_ok = true;
        u.device = "/dev/ttyS0 (sim)";
        u.summary = "UART ready (simulated)";
        return u;
    }
    for (const char* dev : {"/dev/serial0", "/dev/ttyS0", "/dev/ttyAMA0"}) {
        std::error_code ec;
        if (std::filesystem::exists(dev, ec)) {
            u.device_ok = true;
            u.device = dev;
            break;
        }
    }
    const std::string cmdline = read_file("/proc/cmdline");
    if (!cmdline.empty()) {
        // The Pi firmware writes 8250.nr_uarts=0 when enable_uart is off.
        if (cmdline.find("8250.nr_uarts=0") != std::string::npos) {
            u.enabled = false;
        }
        for (const char* c : {"console=serial0", "console=ttyS0", "console=ttyAMA0"}) {
            if (cmdline.find(c) != std::string::npos) {
                u.console_on_uart = true;
            }
        }
    }
    u.pins_ok = !pins_dirty;

    if (!u.enabled || !u.device_ok) {
        u.fixes.push_back("echo enable_uart=1 | sudo tee -a /boot/firmware/config.txt");
    }
    if (u.console_on_uart) {
        u.fixes.push_back("sudo sed -i 's/console=serial0,[0-9]* //' /boot/firmware/cmdline.txt");
        u.fixes.push_back("sudo systemctl disable --now serial-getty@ttyS0");
    }
    if (!u.fixes.empty()) {
        u.fixes.push_back("sudo reboot");
    }
    if (!u.enabled || !u.device_ok) {
        u.summary = "UART off: enable_uart=1 missing";
    } else if (u.console_on_uart) {
        u.summary = "UART taken by the Linux console";
    } else if (!u.pins_ok) {
        u.summary = "G14/G15 used as GPIO: UART back after reboot";
    } else {
        u.summary = "UART ready on " + u.device;
    }
    return u;
}

} // namespace

IoPower& IoPower::instance() {
    static IoPower power;
    return power;
}

PowerStatus IoPower::bring_up(const PowerWants& wants, bool simulate) {
    return run(wants, simulate, true);
}

PowerStatus IoPower::check(const PowerWants& wants, bool simulate) {
    return run(wants, simulate, false);
}

PowerStatus IoPower::run(const PowerWants& wants, bool simulate, bool apply) {
    PowerStatus st;
    void* expander_ptr = nullptr;
#if defined(__linux__)
    Expander expander;
    if (!simulate) {
        std::string error;
        st.expander_ok = expander.open(error);
        st.expander_note = st.expander_ok ? "M5IOE1 on i2c-1 0x4F" : error;
        expander_ptr = &expander;
    }
#endif
    if (simulate) {
        st.expander_ok = true;
        st.expander_note = "simulated";
    }
    apply_rail(st.ext_5v, "ext_5v_out", true, wants.ext_5v, apply, simulate, expander_ptr, st.expander_ok);
    apply_rail(st.grove_5v, "grove_5v_out", true, wants.grove_5v, apply, simulate, expander_ptr, st.expander_ok);
    // ext_usb_gpio_fun: 0 = GPIO, so "on" (GPIO mode) is level 0.
    apply_rail(st.ext_gpio, "ext_usb_gpio_fun", false, wants.ext_gpio, apply, simulate, expander_ptr,
               st.expander_ok);
    st.uart = check_uart(simulate, uart_pins_dirty_);
    st.checked_ms = now_ms();
    last_ = st;
    return st;
}

void IoPower::note_uart_pins_used() {
    uart_pins_dirty_ = true;
}

bool IoPower::restore_uart_pins(std::string& error) {
#if defined(__linux__)
    const int fd = ::open("/dev/gpiomem", O_RDWR | O_SYNC | O_CLOEXEC);
    if (fd < 0) {
        error = std::string("/dev/gpiomem: ") + std::strerror(errno);
        return false;
    }
    void* map = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ::close(fd);
    if (map == MAP_FAILED) {
        error = std::string("mmap: ") + std::strerror(errno);
        return false;
    }
    volatile uint32_t* regs = static_cast<volatile uint32_t*>(map);
    // GPFSEL1 holds G10..G19. G14/G15 = ALT5 (0b010) for the mini UART
    // (ttyS0, the CardputerZero default) or ALT0 (0b100) for the PL011.
    std::error_code ec;
    const uint32_t fsel = std::filesystem::exists("/dev/ttyS0", ec) ? 2u : 4u;
    uint32_t v = regs[1];
    for (int gpio : {14, 15}) {
        const int shift = (gpio % 10) * 3;
        v = (v & ~(7u << shift)) | (fsel << shift);
    }
    regs[1] = v;
    munmap(map, 4096);
    uart_pins_dirty_ = false;
    return true;
#else
    error = "not supported";
    return false;
#endif
}

} // namespace hw
