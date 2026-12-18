/*
 * RTX Analyzer - CardputerZero IO bring-up: 5V rails, EXT pin mode and the
 * header UART.
 *
 * The 5V outputs and the EXT pins 1/3 USB/GPIO switch sit behind the M5IOE1
 * IO expander (I2C1, 0x4F). The stock image exposes them as gpio-leds under
 * /sys/class/leds, all "off" at boot, so the header 5V is dead until someone
 * turns it on. Inside the spkg sandbox /sys is not mounted, so the app talks
 * to the expander directly on /dev/i2c-1 (I2C_SLAVE_FORCE next to the kernel
 * driver, which keeps no register cache). Expander registers keep their
 * value after the app exits, until reboot.
 *
 *   IO1  (offset 0)  ext_usb_gpio_fun  0 = pins 1/3 are G26/G23, 1 = USB D+/D-
 *   IO4  (offset 3)  grove_5v_out      Grove red wire
 *   IO13 (offset 12) ext_5v_out        EXT header pin 6 (5VOUT)
 *   BCM G4           grove_fun         0 = Grove UART, 1 = Grove I2C (sysfs only)
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <string>
#include <vector>

namespace hw {

struct PowerWants {
    bool ext_5v{true};
    bool grove_5v{true};
    bool ext_gpio{true};  // pins 1/3 as GPIO (not USB)
};

enum class RailState {
    Unknown,
    On,
    Off,
};

struct RailStatus {
    const char* name;     // "EXT 5V"
    RailState state{RailState::Unknown};
    bool wanted{false};
    std::string via;      // "sysfs", "i2c 0x4F", "sim"
    std::string error;
};

struct UartStatus {
    bool device_ok{false};       // /dev/ttyS0 or /dev/ttyAMA0 exists
    std::string device;
    bool enabled{true};          // kernel cmdline says 8250.nr_uarts=1 (or unknown)
    bool console_on_uart{false}; // console=serial0/ttyS0 on the kernel cmdline
    bool pins_ok{true};          // G14/G15 not left as GPIO by this app
    std::vector<std::string> fixes;  // shell commands to run once
    std::string summary;
};

struct PowerStatus {
    RailStatus ext_5v{"EXT 5V  pin 6"};
    RailStatus grove_5v{"Grove 5V"};
    RailStatus ext_gpio{"Pins 1/3 GPIO"};
    UartStatus uart;
    bool expander_ok{false};
    std::string expander_note;
    long checked_ms{0};
};

class IoPower {
public:
    static IoPower& instance();

    // Applies the wanted rail states and checks the UART. Safe to call often;
    // it only writes when a register differs.
    PowerStatus bring_up(const PowerWants& wants, bool simulate);
    // Reads the current state without changing anything.
    PowerStatus check(const PowerWants& wants, bool simulate);
    PowerStatus last() const { return last_; }

    // Remembers that the app turned G14/G15 into plain GPIO (soft UART,
    // clock, wire test): the kernel never switches them back to the UART.
    void note_uart_pins_used();
    // Tries to put G14/G15 back on the UART function (needs /dev/gpiomem,
    // which spkg's sandbox does not bind). Returns true on success.
    bool restore_uart_pins(std::string& error);

private:
    PowerStatus run(const PowerWants& wants, bool simulate, bool apply);
    PowerStatus last_;
    bool uart_pins_dirty_{false};
};

} // namespace hw
