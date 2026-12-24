/*
 * RTX Analyzer - serial links.
 *
 * SPDX-License-Identifier: MIT
 */

#include "serial.h"

#include "gpio.h"
#include "timing.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>

#if !USE_DESKTOP
#include <asm/termbits.h>
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace hw {

const char* serial_port_name(SerialPort port) {
    switch (port) {
        case SerialPort::Header:
            return "EXT HEADER";
        case SerialPort::Grove:
            return "GROVE";
        case SerialPort::Usb:
            return "USB";
        case SerialPort::Soft:
            return "SOFT PINS";
    }
    return "?";
}

std::string serial_format(const SerialConfig& config) {
    std::string format = std::to_string(config.data_bits);
    format += config.parity == Parity::None ? 'N' : (config.parity == Parity::Even ? 'E' : 'O');
    format += std::to_string(config.stop_bits);
    return format;
}

const std::vector<uint32_t>& standard_bauds() {
    static const std::vector<uint32_t> bauds{300,    1200,   2400,   4800,   9600,    19200,   38400,
                                             57600,  74880,  115200, 230400, 250000,  460800,  500000,
                                             921600, 1000000, 1500000, 2000000, 3000000};
    return bauds;
}

uint32_t soft_uart_max_baud() {
    return 19200;
}

std::vector<std::string> list_serial_devices(SerialPort port) {
    std::vector<std::string> devices;
    std::error_code ec;
    auto add_prefix = [&](const std::string& prefix) {
        std::vector<std::string> found;
        for (const auto& entry : std::filesystem::directory_iterator("/dev", ec)) {
            const auto name = entry.path().filename().string();
            if (name.rfind(prefix, 0) == 0) {
                found.push_back(entry.path().string());
            }
        }
        std::sort(found.begin(), found.end());
        devices.insert(devices.end(), found.begin(), found.end());
    };

    switch (port) {
        case SerialPort::Header:
        case SerialPort::Grove:
            for (const char* path : {"/dev/serial0", "/dev/ttyAMA0", "/dev/ttyS0", "/dev/serial1"}) {
                if (std::filesystem::exists(path, ec)) {
                    devices.emplace_back(path);
                }
            }
            add_prefix("ttyAMA");
            break;
        case SerialPort::Usb:
            add_prefix("ttyUSB");
            add_prefix("ttyACM");
            add_prefix("ttyGS");
            break;
        case SerialPort::Soft:
            break;
    }
    std::vector<std::string> unique;
    for (auto& device : devices) {
        if (std::find(unique.begin(), unique.end(), device) == unique.end()) {
            unique.push_back(device);
        }
    }
    return unique;
}

void SerialLink::wait_readable(int timeout_ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(std::min(timeout_ms, 5)));
}

// ---------------------------------------------------------------------------
// Kernel tty (hardware UART, USB serial adapters, USB gadget)
// ---------------------------------------------------------------------------
namespace {

class TtySerial final : public SerialLink {
public:
    ~TtySerial() override { close(); }

    bool open(const SerialConfig& config, std::string& error) override {
        close();
        config_ = config;
#if USE_DESKTOP
        error = "tty access is not available in the desktop build";
        return false;
#else
        // The sandbox binds ttyS*/ttyAMA* but not the /dev/serial0 alias.
        if (config.device == "/dev/serial0" && !std::filesystem::exists(config.device)) {
            for (const char* alt : {"/dev/ttyAMA0", "/dev/ttyS0"}) {
                if (std::filesystem::exists(alt)) {
                    config_.device = alt;
                    break;
                }
            }
        }
        fd_ = ::open(config_.device.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
        if (fd_ < 0) {
            error = config.device + ": " + std::strerror(errno);
            if (errno == EACCES) {
                error += " (add user to dialout)";
            }
            return false;
        }

        termios2 tio{};
        if (ioctl(fd_, TCGETS2, &tio) < 0) {
            error = std::string("TCGETS2: ") + std::strerror(errno);
            close();
            return false;
        }
        tio.c_iflag &= ~static_cast<tcflag_t>(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL |
                                              IXON | IXOFF | IXANY | INPCK);
        tio.c_oflag &= ~static_cast<tcflag_t>(OPOST);
        tio.c_lflag &= ~static_cast<tcflag_t>(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
        tio.c_cflag &= ~static_cast<tcflag_t>(CSIZE | PARENB | PARODD | CSTOPB | CRTSCTS | CBAUD |
                                              (CBAUD << IBSHIFT));
        switch (config.data_bits) {
            case 5:
                tio.c_cflag |= CS5;
                break;
            case 6:
                tio.c_cflag |= CS6;
                break;
            case 7:
                tio.c_cflag |= CS7;
                break;
            default:
                tio.c_cflag |= CS8;
                break;
        }
        if (config.parity != Parity::None) {
            tio.c_cflag |= PARENB;
            tio.c_iflag |= INPCK;
            if (config.parity == Parity::Odd) {
                tio.c_cflag |= PARODD;
            }
        }
        if (config.stop_bits == 2) {
            tio.c_cflag |= CSTOPB;
        }
        if (config.flow == FlowControl::RtsCts) {
            tio.c_cflag |= CRTSCTS;
        } else if (config.flow == FlowControl::XonXoff) {
            tio.c_iflag |= IXON | IXOFF;
        }
        tio.c_cflag |= CLOCAL | CREAD | BOTHER | (BOTHER << IBSHIFT);
        tio.c_ispeed = config.baud;
        tio.c_ospeed = config.baud;
        tio.c_cc[VMIN] = 0;
        tio.c_cc[VTIME] = 0;
        if (ioctl(fd_, TCSETS2, &tio) < 0) {
            error = std::string("baud ") + std::to_string(config.baud) + ": " + std::strerror(errno);
            close();
            return false;
        }
        ioctl(fd_, TCFLSH, TCIOFLUSH);
        error.clear();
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

    bool is_open() const override { return fd_ >= 0; }

    size_t read(uint8_t* buffer, size_t capacity) override {
#if USE_DESKTOP
        (void)buffer;
        (void)capacity;
        return 0;
#else
        if (fd_ < 0) {
            return 0;
        }
        const auto got = ::read(fd_, buffer, capacity);
        return got > 0 ? static_cast<size_t>(got) : 0;
#endif
    }

    bool write(const uint8_t* data, size_t size, std::string& error) override {
#if USE_DESKTOP
        (void)data;
        (void)size;
        error = "not open";
        return false;
#else
        size_t sent = 0;
        const uint64_t deadline = now_ms() + 500;
        while (fd_ >= 0 && sent < size) {
            const auto wrote = ::write(fd_, data + sent, size - sent);
            if (wrote > 0) {
                sent += static_cast<size_t>(wrote);
                continue;
            }
            if (wrote < 0 && errno != EAGAIN) {
                error = std::strerror(errno);
                return false;
            }
            if (now_ms() > deadline) {
                error = "tx timeout (flow control?)";
                return false;
            }
            pollfd pfd{fd_, POLLOUT, 0};
            poll(&pfd, 1, 20);
        }
        return fd_ >= 0;
#endif
    }

    std::string describe() const override { return config_.device; }

#if !USE_DESKTOP
    void wait_readable(int timeout_ms) override {
        pollfd pfd{fd_, POLLIN, 0};
        if (poll(&pfd, 1, timeout_ms) > 0 && !(pfd.revents & POLLIN)) {
            // Unplugged adapter: poll() returns at once, so do not spin.
            std::this_thread::sleep_for(std::chrono::milliseconds(timeout_ms));
        }
    }
#endif

private:
    int fd_{-1};
    SerialConfig config_;
};

// ---------------------------------------------------------------------------
// Soft UART: TX bit-banged from a worker thread, RX decoded from kernel
// timestamped edge events, so it works on any GPIO pair.
// ---------------------------------------------------------------------------
class SoftSerial final : public SerialLink {
public:
    ~SoftSerial() override { close(); }

    bool open(const SerialConfig& config, std::string& error) override {
        close();
        config_ = config;
        if (config.baud > soft_uart_max_baud()) {
            error = "soft UART max " + std::to_string(soft_uart_max_baud()) + " baud";
            return false;
        }
        if (config.tx_gpio == config.rx_gpio) {
            error = "TX and RX must differ";
            return false;
        }
        auto& gpio = Gpio::instance();
        LineConfig tx{Direction::Output, Bias::Off, 1, Edge::None};
        if (!gpio.claim(config.tx_gpio, tx, "uart-tx", error)) {
            return false;
        }
        LineConfig rx{Direction::Input, Bias::Up, 0, Edge::Both};
        if (!gpio.claim(config.rx_gpio, rx, "uart-rx", error)) {
            gpio.release(config.tx_gpio);
            return false;
        }
        bit_ns_ = 1000000000ULL / config.baud;
        frame_bits_ = 1 + config.data_bits + (config.parity != Parity::None ? 1 : 0) + config.stop_bits;
        running_ = true;
        tx_thread_ = std::thread([this] { tx_loop(); });
        rx_thread_ = std::thread([this] { rx_loop(); });
        open_ = true;
        error.clear();
        return true;
    }

    void close() override {
        if (!open_) {
            return;
        }
        running_ = false;
        tx_cv_.notify_all();
        if (tx_thread_.joinable()) {
            tx_thread_.join();
        }
        if (rx_thread_.joinable()) {
            rx_thread_.join();
        }
        Gpio::instance().release(config_.tx_gpio);
        Gpio::instance().release(config_.rx_gpio);
        open_ = false;
    }

    bool is_open() const override { return open_; }

    size_t read(uint8_t* buffer, size_t capacity) override {
        std::lock_guard<std::mutex> lock(rx_mutex_);
        size_t n = 0;
        while (n < capacity && !rx_queue_.empty()) {
            buffer[n++] = rx_queue_.front();
            rx_queue_.pop_front();
        }
        return n;
    }

    bool write(const uint8_t* data, size_t size, std::string& error) override {
        if (!open_) {
            error = "not open";
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(tx_mutex_);
            tx_queue_.insert(tx_queue_.end(), data, data + size);
        }
        tx_cv_.notify_one();
        return true;
    }

    std::string describe() const override {
        return "soft TX G" + std::to_string(config_.tx_gpio) + " RX G" + std::to_string(config_.rx_gpio);
    }

private:
    int parity_bit(uint8_t value) const {
        int ones = 0;
        for (int i = 0; i < config_.data_bits; ++i) {
            ones += (value >> i) & 1;
        }
        return config_.parity == Parity::Even ? (ones & 1) : !(ones & 1);
    }

    void tx_loop() {
        auto& gpio = Gpio::instance();
        while (running_) {
            uint8_t byte = 0;
            {
                std::unique_lock<std::mutex> lock(tx_mutex_);
                tx_cv_.wait(lock, [this] { return !running_ || !tx_queue_.empty(); });
                if (!running_) {
                    return;
                }
                byte = tx_queue_.front();
                tx_queue_.pop_front();
            }
            std::vector<int> bits;
            bits.push_back(0);
            for (int i = 0; i < config_.data_bits; ++i) {
                bits.push_back((byte >> i) & 1);
            }
            if (config_.parity != Parity::None) {
                bits.push_back(parity_bit(byte));
            }
            for (int i = 0; i < config_.stop_bits; ++i) {
                bits.push_back(1);
            }
            uint64_t t = now_ns();
            for (int bit : bits) {
                gpio.write(config_.tx_gpio, bit);
                t += bit_ns_;
                sleep_until_ns(t);
            }
        }
    }

    void push_rx(uint8_t value) {
        std::lock_guard<std::mutex> lock(rx_mutex_);
        if (rx_queue_.size() < 65536) {
            rx_queue_.push_back(value);
        }
    }

    void decode_pending(uint64_t now) {
        while (true) {
            if (!in_frame_) {
                while (!edges_.empty() && edges_.front().rising) {
                    edges_.pop_front();
                }
                if (edges_.empty()) {
                    return;
                }
                frame_start_ = edges_.front().timestamp_ns;
                edges_.pop_front();
                in_frame_ = true;
            }
            const uint64_t stop_sample = frame_start_ + bit_ns_ * (frame_bits_ - config_.stop_bits) + bit_ns_ / 2;
            const bool later_edge = !edges_.empty() && edges_.back().timestamp_ns > stop_sample;
            if (!later_edge && now < stop_sample + bit_ns_) {
                return;
            }
            int level = 0;
            size_t consumed = 0;
            uint32_t value = 0;
            int parity_seen = 0;
            for (int bit = 1; bit < frame_bits_ - config_.stop_bits + 1; ++bit) {
                const uint64_t sample = frame_start_ + bit_ns_ * static_cast<uint64_t>(bit) + bit_ns_ / 2;
                while (consumed < edges_.size() && edges_[consumed].timestamp_ns <= sample) {
                    level = edges_[consumed].rising ? 1 : 0;
                    ++consumed;
                }
                if (bit <= config_.data_bits) {
                    value |= static_cast<uint32_t>(level) << (bit - 1);
                } else if (config_.parity != Parity::None && bit == config_.data_bits + 1) {
                    parity_seen = level;
                } else if (level == 1) {
                    // stop bit ok
                }
            }
            (void)parity_seen;
            edges_.erase(edges_.begin(), edges_.begin() + static_cast<long>(consumed));
            push_rx(static_cast<uint8_t>(value));
            in_frame_ = false;
        }
    }

    void rx_loop() {
        auto& gpio = Gpio::instance();
#if !USE_DESKTOP
        const int fd = gpio.event_fd(config_.rx_gpio);
#endif
        while (running_) {
#if !USE_DESKTOP
            if (fd >= 0) {
                pollfd pfd{fd, POLLIN, 0};
                poll(&pfd, 1, 5);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
#else
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
#endif
            EdgeEvent event;
            while (gpio.read_edge(config_.rx_gpio, event)) {
                edges_.push_back(event);
            }
            decode_pending(now_ns());
        }
    }

    SerialConfig config_;
    std::atomic<bool> running_{false};
    bool open_{false};
    uint64_t bit_ns_{0};
    int frame_bits_{10};
    std::thread tx_thread_;
    std::thread rx_thread_;
    std::mutex tx_mutex_;
    std::condition_variable tx_cv_;
    std::deque<uint8_t> tx_queue_;
    std::mutex rx_mutex_;
    std::deque<uint8_t> rx_queue_;
    std::deque<EdgeEvent> edges_;
    bool in_frame_{false};
    uint64_t frame_start_{0};
};

// ---------------------------------------------------------------------------
// Simulated device: a little firmware that answers ping/led/adc and ticks.
// ---------------------------------------------------------------------------
class SimSerial final : public SerialLink {
public:
    bool open(const SerialConfig& config, std::string& error) override {
        config_ = config;
        open_ = true;
        opened_at_ = now_ms();
        last_tick_ = opened_at_;
        reply("boot ok, sim fw 0.3");
        error.clear();
        return true;
    }

    void close() override { open_ = false; }
    bool is_open() const override { return open_; }

    size_t read(uint8_t* buffer, size_t capacity) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!open_) {
            return 0;
        }
        const uint64_t now = now_ms();
        if (now - last_tick_ >= 3000) {
            last_tick_ = now;
            char text[32];
            std::snprintf(text, sizeof(text), "tick %04u", tick_++);
            reply(text);
        }
        size_t n = 0;
        while (n < capacity && !rx_.empty()) {
            buffer[n++] = rx_.front();
            rx_.pop_front();
        }
        return n;
    }

    bool write(const uint8_t* data, size_t size, std::string& error) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!open_) {
            error = "not open";
            return false;
        }
        for (size_t i = 0; i < size; ++i) {
            const char c = static_cast<char>(data[i]);
            if (c == '\r' || c == '\n') {
                if (!line_.empty()) {
                    answer(line_);
                }
                line_.clear();
            } else {
                line_ += c;
            }
        }
        return true;
    }

    std::string describe() const override { return "sim:" + config_.device; }

private:
    void reply(const std::string& text) {
        for (char c : text) {
            rx_.push_back(static_cast<uint8_t>(c));
        }
        rx_.push_back('\r');
        rx_.push_back('\n');
    }

    void answer(const std::string& line) {
        if (line == "ping") {
            reply("pong");
        } else if (line == "led on") {
            reply("LED=1 OK");
        } else if (line == "led off") {
            reply("LED=0 OK");
        } else if (line.rfind("read adc", 0) == 0) {
            char text[32];
            std::snprintf(text, sizeof(text), "ADC0=0x%04X", static_cast<unsigned>(0x2F4 + (now_ms() % 16)));
            reply(text);
        } else {
            reply("ERR unknown: " + line);
        }
    }

    std::mutex mutex_;
    SerialConfig config_;
    bool open_{false};
    uint64_t opened_at_{0};
    uint64_t last_tick_{0};
    unsigned tick_{42};
    std::string line_;
    std::deque<uint8_t> rx_;
};

} // namespace

std::unique_ptr<SerialLink> make_tty_serial() {
    return std::make_unique<TtySerial>();
}

std::unique_ptr<SerialLink> make_soft_serial() {
    return std::make_unique<SoftSerial>();
}

std::unique_ptr<SerialLink> make_sim_serial() {
    return std::make_unique<SimSerial>();
}

std::unique_ptr<SerialLink> make_serial_for(const SerialConfig& config, bool simulate) {
    if (simulate) {
        return make_sim_serial();
    }
    if (config.port == SerialPort::Soft) {
        return make_soft_serial();
    }
    return make_tty_serial();
}

} // namespace hw
