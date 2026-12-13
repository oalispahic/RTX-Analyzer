/*
 * RTX Analyzer - clock outputs (see clock.h).
 *
 * SPDX-License-Identifier: MIT
 */

#include "clock.h"

#include "board.h"
#include "gpio.h"
#include "timing.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <thread>

#if !USE_DESKTOP
#include <asm/termbits.h>
#include <cerrno>
#include <fcntl.h>
#include <linux/spi/spidev.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace hw {

namespace {
constexpr const char* kOwner = "clock";
constexpr uint32_t kSpiBurst = 4096;  // spidev default bufsiz
}  // namespace

const char* clock_method_name(ClockMethod method) {
    switch (method) {
        case ClockMethod::Soft: return "SOFT";
        case ClockMethod::Uart: return "UART";
        case ClockMethod::Spi: return "SPI";
    }
    return "?";
}

std::vector<ClockMethod> clock_methods_for(int gpio) {
    if (gpio == kSpiSclkGpio) {
        return {ClockMethod::Spi, ClockMethod::Soft};
    }
    if (gpio == kUartTxGpio) {
        return {ClockMethod::Uart, ClockMethod::Soft};
    }
    return {ClockMethod::Soft};
}

uint32_t clock_min_hz(ClockMethod method) {
    switch (method) {
        case ClockMethod::Soft: return 1;
        case ClockMethod::Uart: return 150;      // 300 baud
        case ClockMethod::Spi: return 8000;      // BCM2835 SPI divider limit
    }
    return 1;
}

uint32_t clock_max_hz(ClockMethod method) {
    switch (method) {
        case ClockMethod::Soft: return 50000;
        case ClockMethod::Uart: return 2000000;  // 4 Mbaud
        case ClockMethod::Spi: return 62500000;  // core clock / 4..8; pads limit beyond
    }
    return 1;
}

const std::vector<uint32_t>& clock_presets(ClockMethod method) {
    static const std::vector<uint32_t> soft{1, 2, 5, 10, 50, 100, 500, 1000, 2000, 5000, 10000, 20000, 50000};
    static const std::vector<uint32_t> uart{150,    1200,   4800,   9600,   19200,   57600,  115200,
                                            250000, 500000, 750000, 1000000, 1500000, 2000000};
    static const std::vector<uint32_t> spi{8000,    10000,    32768,    100000,   500000,   1000000,  2000000,
                                           4000000, 8000000, 10000000, 16000000, 25000000, 32000000, 62500000};
    switch (method) {
        case ClockMethod::Soft: return soft;
        case ClockMethod::Uart: return uart;
        case ClockMethod::Spi: return spi;
    }
    return soft;
}

struct ClockOut::Impl {
    mutable std::mutex mutex;
    std::thread thread;
    std::atomic<bool> stop{false};
    ClockStatus status;
    int fd{-1};

    void join() {
        stop = true;
        if (thread.joinable()) {
            thread.join();
        }
        stop = false;
#if !USE_DESKTOP
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
#endif
        Gpio::instance().release_owner(kOwner);
    }

    static void try_realtime() {
#if !USE_DESKTOP
        sched_param param{};
        param.sched_priority = 50;
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &param);  // needs CAP_SYS_NICE; best effort
#endif
    }

    bool start_soft(const ClockConfig& c, std::string& error) {
        LineConfig line;
        line.direction = Direction::Output;
        if (!Gpio::instance().claim(c.gpio, line, kOwner, error)) {
            return false;
        }
        const uint64_t period = static_cast<uint64_t>(1e9 / c.hz);
        const uint64_t high = std::max<uint64_t>(1, period * static_cast<uint64_t>(std::clamp(c.duty, 1, 99)) / 100);
        status.actual_hz = c.hz;
        status.note = c.hz > 5000 ? "soft clock: expect some jitter" : "soft clock, any pin";
        thread = std::thread([this, gpio = c.gpio, period, high] {
            try_realtime();
            auto& io = Gpio::instance();
            // Sleeps in slices so a slow clock still stops promptly.
            auto wait_until = [this](uint64_t t) {
                while (!stop) {
                    const uint64_t now = now_ns();
                    if (now >= t) {
                        return;
                    }
                    sleep_until_ns(std::min<uint64_t>(t, now + 50000000ULL));
                }
            };
            uint64_t t = now_ns();
            while (!stop) {
                io.write(gpio, 1);
                t += high;
                wait_until(t);
                io.write(gpio, 0);
                t += period - high;
                wait_until(t);
                const uint64_t now = now_ns();
                if (t + period < now) {
                    t = now;  // fell behind: resync instead of bursting
                }
            }
            io.write(gpio, 0);
        });
        return true;
    }

    bool start_uart(const ClockConfig& c, bool simulate, std::string& error) {
        const uint32_t baud = c.hz * 2;
        status.note = "UART 0x55 stream: continuous, 50% duty";
        if (simulate) {
            status.actual_hz = c.hz;
            status.note += " (simulated)";
            return true;
        }
#if USE_DESKTOP
        (void)baud;
        error = "no UART in the desktop build";
        return false;
#else
        std::string path = c.uart_device;
        if (path == "/dev/serial0" && !std::filesystem::exists(path)) {
            for (const char* alt : {"/dev/ttyAMA0", "/dev/ttyS0"}) {
                if (std::filesystem::exists(alt)) {
                    path = alt;
                    break;
                }
            }
        }
        fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            error = path + ": " + std::strerror(errno);
            return false;
        }
        termios2 tio{};
        ioctl(fd, TCGETS2, &tio);
        tio.c_iflag = 0;
        tio.c_oflag = 0;
        tio.c_lflag = 0;
        tio.c_cflag = CS8 | CLOCAL | CREAD | BOTHER | (BOTHER << IBSHIFT);
        tio.c_ispeed = baud;
        tio.c_ospeed = baud;
        if (ioctl(fd, TCSETS2, &tio) < 0) {
            error = "baud " + std::to_string(baud) + ": " + std::strerror(errno);
            return false;
        }
        termios2 back{};
        ioctl(fd, TCGETS2, &back);
        status.actual_hz = back.c_ospeed ? back.c_ospeed / 2.0 : c.hz;
        thread = std::thread([this] {
            uint8_t buffer[1024];
            std::memset(buffer, 0x55, sizeof(buffer));
            while (!stop) {
                pollfd p{fd, POLLOUT, 0};
                if (::poll(&p, 1, 50) <= 0) {
                    continue;
                }
                if (::write(fd, buffer, sizeof(buffer)) < 0 && errno != EINTR && errno != EAGAIN) {
                    std::lock_guard<std::mutex> lock(mutex);
                    status.error = std::string("write: ") + std::strerror(errno);
                    return;
                }
            }
            ioctl(fd, TCFLSH, TCOFLUSH);
        });
        return true;
#endif
    }

    bool start_spi(const ClockConfig& c, bool simulate, std::string& error) {
        status.note = "SPI SCLK: bursts of 32768 cycles";
        if (simulate) {
            status.actual_hz = c.hz;
            status.note += " (simulated)";
            return true;
        }
#if USE_DESKTOP
        error = "no SPI in the desktop build";
        return false;
#else
        fd = ::open(c.spi_device.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            error = c.spi_device + ": " + std::strerror(errno);
            return false;
        }
        uint8_t mode = SPI_MODE_0 | SPI_NO_CS;
        if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0) {
            mode = SPI_MODE_0;  // controller without NO_CS: CE toggles too
            ioctl(fd, SPI_IOC_WR_MODE, &mode);
            status.note += ", CE active";
        }
        uint8_t bits = 8;
        ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits);
        uint32_t speed = c.hz;
        if (ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed) < 0) {
            error = std::string("speed: ") + std::strerror(errno);
            return false;
        }
        // The BCM2835 divides the core clock by an even number; the driver
        // rounds down to the nearest rate it can make.
        status.actual_hz = c.hz;
        status.note += ", rounded by the driver";
        thread = std::thread([this, speed] {
            std::vector<uint8_t> tx(kSpiBurst, 0x00);
            spi_ioc_transfer xfer{};
            xfer.tx_buf = reinterpret_cast<uintptr_t>(tx.data());
            xfer.len = kSpiBurst;
            xfer.speed_hz = speed;
            xfer.bits_per_word = 8;
            while (!stop) {
                if (ioctl(fd, SPI_IOC_MESSAGE(1), &xfer) < 0) {
                    std::lock_guard<std::mutex> lock(mutex);
                    status.error = std::string("transfer: ") + std::strerror(errno);
                    return;
                }
            }
        });
        return true;
#endif
    }
};

ClockOut& ClockOut::instance() {
    static ClockOut clock;
    return clock;
}

ClockOut::~ClockOut() {
    if (impl_) {
        impl_->join();
        delete impl_;
    }
}

ClockOut::Impl* ClockOut::impl() {
    if (!impl_) {
        impl_ = new Impl;
    }
    return impl_;
}

bool ClockOut::start(const ClockConfig& config, bool simulate, std::string& error) {
    auto* d = impl();
    stop();
    ClockConfig c = config;
    c.hz = std::clamp(c.hz, clock_min_hz(c.method), clock_max_hz(c.method));
    const auto methods = clock_methods_for(c.gpio);
    if (std::find(methods.begin(), methods.end(), c.method) == methods.end()) {
        error = std::string(clock_method_name(c.method)) + " cannot drive " + gpio_name(c.gpio);
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(d->mutex);
        d->status = ClockStatus{};
        d->status.config = c;
    }
    bool ok = false;
    switch (c.method) {
        case ClockMethod::Soft: ok = d->start_soft(c, error); break;
        case ClockMethod::Uart: ok = d->start_uart(c, simulate, error); break;
        case ClockMethod::Spi: ok = d->start_spi(c, simulate, error); break;
    }
    std::lock_guard<std::mutex> lock(d->mutex);
    if (!ok) {
        d->status.error = error;
#if !USE_DESKTOP
        if (d->fd >= 0) {
            ::close(d->fd);
            d->fd = -1;
        }
#endif
        return false;
    }
    d->status.running = true;
    error.clear();
    return true;
}

void ClockOut::stop() {
    if (!impl_) {
        return;
    }
    impl_->join();
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->status.running = false;
}

bool ClockOut::running() const {
    if (!impl_) {
        return false;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->status.running;
}

ClockStatus ClockOut::status() const {
    if (!impl_) {
        return {};
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->status;
}

}  // namespace hw
