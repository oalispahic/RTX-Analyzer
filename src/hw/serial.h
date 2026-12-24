/*
 * RTX Analyzer - serial links: kernel tty (hardware UART / USB serial),
 * a bit-banged soft UART on any GPIO pair, and a simulated loopback device.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace hw {

enum class Parity {
    None,
    Even,
    Odd,
};

enum class FlowControl {
    None,
    RtsCts,
    XonXoff,
};

enum class SerialPort {
    Header,  // hardware UART0 on EXT pins 12/14 (G14/G15)
    Grove,   // same UART routed to the Grove port through the G4 mux
    Usb,     // USB serial: ttyUSB / ttyACM adapters or the ttyGS gadget port
    Soft,    // bit-banged UART on any two GPIOs
};

const char* serial_port_name(SerialPort port);

struct SerialConfig {
    SerialPort port{SerialPort::Header};
    std::string device{"/dev/serial0"};
    uint32_t baud{115200};
    int data_bits{8};
    Parity parity{Parity::None};
    int stop_bits{1};
    FlowControl flow{FlowControl::None};
    int tx_gpio{14};
    int rx_gpio{15};
};

std::string serial_format(const SerialConfig& config); // "8N1"

class SerialLink {
public:
    virtual ~SerialLink() = default;
    virtual bool open(const SerialConfig& config, std::string& error) = 0;
    virtual void close() = 0;
    virtual bool is_open() const = 0;
    virtual size_t read(uint8_t* buffer, size_t capacity) = 0;
    virtual bool write(const uint8_t* data, size_t size, std::string& error) = 0;
    virtual std::string describe() const = 0;
    // Returns early when data arrives, if the link can tell. Safe to call,
    // like read(), from another thread than write().
    virtual void wait_readable(int timeout_ms);
};

std::unique_ptr<SerialLink> make_tty_serial();
std::unique_ptr<SerialLink> make_soft_serial();
std::unique_ptr<SerialLink> make_sim_serial();

// Creates the right link for a config: soft UART for SerialPort::Soft,
// a kernel tty otherwise, or the simulator when the device does not exist.
std::unique_ptr<SerialLink> make_serial_for(const SerialConfig& config, bool simulate);

std::vector<std::string> list_serial_devices(SerialPort port);
const std::vector<uint32_t>& standard_bauds();
uint32_t soft_uart_max_baud();

} // namespace hw
