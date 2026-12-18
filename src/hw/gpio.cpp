/*
 * RTX Analyzer - GPIO access through the Linux GPIO character device (v2 uAPI).
 *
 * SPDX-License-Identifier: MIT
 */

#include "gpio.h"
#include "power.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>

#if !USE_DESKTOP
#include <cerrno>
#include <fcntl.h>
#include <linux/gpio.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace hw {

const char* bias_name(Bias bias) {
    switch (bias) {
        case Bias::Up:
            return "UP";
        case Bias::Down:
            return "DOWN";
        case Bias::Off:
        default:
            return "OFF";
    }
}

std::vector<std::string> list_gpio_chips() {
    std::vector<std::string> chips;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator("/dev", ec)) {
        const auto name = entry.path().filename().string();
        if (name.rfind("gpiochip", 0) == 0) {
            chips.push_back(entry.path().string());
        }
    }
    std::sort(chips.begin(), chips.end());
    return chips;
}

Gpio& Gpio::instance() {
    static Gpio gpio;
    return gpio;
}

Gpio::~Gpio() {
    release_all();
#if !USE_DESKTOP
    if (chip_fd_ >= 0) {
        close(chip_fd_);
    }
#endif
}

#if !USE_DESKTOP
namespace {

uint64_t line_flags(const LineConfig& config) {
    uint64_t flags = 0;
    switch (config.direction) {
        case Direction::Input:
            flags |= GPIO_V2_LINE_FLAG_INPUT;
            break;
        case Direction::Output:
            flags |= GPIO_V2_LINE_FLAG_OUTPUT;
            break;
        case Direction::OpenDrain:
            flags |= GPIO_V2_LINE_FLAG_OUTPUT | GPIO_V2_LINE_FLAG_OPEN_DRAIN;
            break;
    }
    switch (config.bias) {
        case Bias::Up:
            flags |= GPIO_V2_LINE_FLAG_BIAS_PULL_UP;
            break;
        case Bias::Down:
            flags |= GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN;
            break;
        case Bias::Off:
            flags |= GPIO_V2_LINE_FLAG_BIAS_DISABLED;
            break;
    }
    if (config.direction == Direction::Input) {
        if (config.edge == Edge::Rising || config.edge == Edge::Both) {
            flags |= GPIO_V2_LINE_FLAG_EDGE_RISING;
        }
        if (config.edge == Edge::Falling || config.edge == Edge::Both) {
            flags |= GPIO_V2_LINE_FLAG_EDGE_FALLING;
        }
    }
    return flags;
}

void fill_config(gpio_v2_line_config& out, const LineConfig& config) {
    std::memset(&out, 0, sizeof(out));
    out.flags = line_flags(config);
    if (config.direction != Direction::Input) {
        out.num_attrs = 1;
        out.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
        out.attrs[0].attr.values = config.initial ? 1 : 0;
        out.attrs[0].mask = 1;
    }
}

bool chip_label(int fd, std::string& label, unsigned& lines) {
    gpiochip_info info{};
    if (ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &info) < 0) {
        return false;
    }
    label = info.label;
    lines = info.lines;
    return true;
}

} // namespace
#endif

bool Gpio::open_chip(const std::string& path, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    tried_open_ = true;
#if USE_DESKTOP
    (void)path;
    error = "desktop build: GPIO simulated";
    chip_label_ = "simulator";
    return false;
#else
    if (chip_fd_ >= 0) {
        close(chip_fd_);
        chip_fd_ = -1;
    }

    std::vector<std::string> candidates;
    if (!path.empty() && path != "auto") {
        candidates.push_back(path);
    } else {
        candidates = list_gpio_chips();
    }

    // Prefer the SoC pin controller (BCM283x / RP3A0), else the chip with
    // the most lines (at least 28 so G0..G27 are addressable).
    int best_fd = -1;
    unsigned best_lines = 0;
    std::string best_path;
    std::string best_label;
    bool best_is_soc = false;
    for (const auto& candidate : candidates) {
        const int fd = open(candidate.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            error = candidate + ": " + std::strerror(errno);
            continue;
        }
        std::string label;
        unsigned lines = 0;
        if (!chip_label(fd, label, lines)) {
            close(fd);
            continue;
        }
        const bool is_soc = label.find("bcm") != std::string::npos ||
                            label.find("pinctrl") != std::string::npos;
        const bool better = best_fd < 0 || (is_soc && !best_is_soc) ||
                            (is_soc == best_is_soc && lines > best_lines);
        if (!path.empty() && path != "auto") {
            best_fd = fd;
            best_lines = lines;
            best_path = candidate;
            best_label = label;
            break;
        }
        if (lines >= 28 && better) {
            if (best_fd >= 0) {
                close(best_fd);
            }
            best_fd = fd;
            best_lines = lines;
            best_path = candidate;
            best_label = label;
            best_is_soc = is_soc;
        } else {
            close(fd);
        }
    }

    if (best_fd < 0) {
        if (error.empty()) {
            error = "no usable /dev/gpiochip*";
        }
        chip_label_ = "simulated (" + error + ")";
        return false;
    }

    chip_fd_ = best_fd;
    chip_path_ = best_path;
    chip_label_ = best_label + " (" + std::to_string(best_lines) + " lines)";
    error.clear();
    return true;
#endif
}

bool Gpio::simulated() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return chip_fd_ < 0;
}

std::string Gpio::chip_description() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (chip_fd_ < 0) {
        return chip_label_.empty() ? "simulated" : chip_label_;
    }
    return chip_path_ + " " + chip_label_;
}

bool Gpio::claim(int gpio, const LineConfig& config, const std::string& owner, std::string& error) {
    if (gpio < 0 || gpio > 53) {
        error = "invalid GPIO";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = lines_.find(gpio);
        if (it != lines_.end()) {
            if (it->second.owner != owner) {
                error = "G" + std::to_string(gpio) + " busy (" + it->second.owner + ")";
                return false;
            }
        }
    }
    if (claimed(gpio)) {
        return reconfigure(gpio, config, error);
    }

    std::lock_guard<std::mutex> lock(mutex_);
    Line line;
    line.owner = owner;
    line.config = config;
    line.sim_value = config.direction == Direction::Input ? 0 : (config.initial ? 1 : 0);

#if !USE_DESKTOP
    if (chip_fd_ >= 0) {
        gpio_v2_line_request request{};
        request.offsets[0] = static_cast<uint32_t>(gpio);
        request.num_lines = 1;
        std::snprintf(request.consumer, sizeof(request.consumer), "rtx:%s", owner.c_str());
        fill_config(request.config, config);
        if (config.edge != Edge::None) {
            request.event_buffer_size = 1024;
        }
        if (ioctl(chip_fd_, GPIO_V2_GET_LINE_IOCTL, &request) < 0) {
            error = "G" + std::to_string(gpio) + ": " + std::strerror(errno);
            if (errno == EBUSY) {
                error += " (used by kernel/another app)";
            }
            return false;
        }
        line.fd = request.fd;
        const int flags = fcntl(line.fd, F_GETFL);
        fcntl(line.fd, F_SETFL, flags | O_NONBLOCK);
        if (gpio == 14 || gpio == 15) {
            // The pin is now a plain GPIO; the kernel will not give it back
            // to the UART on release.
            IoPower::instance().note_uart_pins_used();
        }
    }
#endif
    lines_[gpio] = line;
    error.clear();
    return true;
}

bool Gpio::reconfigure(int gpio, const LineConfig& config, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = lines_.find(gpio);
    if (it == lines_.end()) {
        error = "line not claimed";
        return false;
    }
#if !USE_DESKTOP
    if (it->second.fd >= 0) {
        // Edge detection changes need a fresh request; plain direction/bias
        // changes are applied in place.
        if ((config.edge != Edge::None) != (it->second.config.edge != Edge::None) ||
            config.edge != it->second.config.edge) {
            close(it->second.fd);
            it->second.fd = -1;
            gpio_v2_line_request request{};
            request.offsets[0] = static_cast<uint32_t>(gpio);
            request.num_lines = 1;
            std::snprintf(request.consumer, sizeof(request.consumer), "rtx:%s", it->second.owner.c_str());
            fill_config(request.config, config);
            if (config.edge != Edge::None) {
                request.event_buffer_size = 1024;
            }
            if (ioctl(chip_fd_, GPIO_V2_GET_LINE_IOCTL, &request) < 0) {
                error = std::strerror(errno);
                lines_.erase(it);
                return false;
            }
            it->second.fd = request.fd;
            const int flags = fcntl(request.fd, F_GETFL);
            fcntl(request.fd, F_SETFL, flags | O_NONBLOCK);
        } else {
            gpio_v2_line_config line_config{};
            fill_config(line_config, config);
            if (ioctl(it->second.fd, GPIO_V2_LINE_SET_CONFIG_IOCTL, &line_config) < 0) {
                error = std::strerror(errno);
                return false;
            }
        }
    }
#endif
    it->second.config = config;
    if (config.direction != Direction::Input) {
        it->second.sim_value = config.initial ? 1 : 0;
    }
    error.clear();
    return true;
}

void Gpio::release(int gpio) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = lines_.find(gpio);
    if (it == lines_.end()) {
        return;
    }
#if !USE_DESKTOP
    if (it->second.fd >= 0) {
        // Closing a request leaves an output line driving its last level on
        // the BCM pin controller. Turn it back into a plain input first so
        // that "free" really lets the pin float.
        if (it->second.config.direction != Direction::Input || it->second.config.bias != Bias::Off) {
            LineConfig floating;
            floating.direction = Direction::Input;
            floating.bias = Bias::Off;
            gpio_v2_line_config line_config{};
            fill_config(line_config, floating);
            ioctl(it->second.fd, GPIO_V2_LINE_SET_CONFIG_IOCTL, &line_config);
        }
        close(it->second.fd);
        if ((gpio == 14 || gpio == 15) && lines_.count(gpio == 14 ? 15 : 14) == 0) {
            std::string ignored;
            IoPower::instance().restore_uart_pins(ignored);  // only works with /dev/gpiomem
        }
    }
#endif
    lines_.erase(it);
}

void Gpio::release_owner(const std::string& owner) {
    std::vector<int> owned;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& [gpio, line] : lines_) {
            if (line.owner == owner) {
                owned.push_back(gpio);
            }
        }
    }
    for (int gpio : owned) {
        release(gpio);
    }
}

void Gpio::release_all() {
    std::vector<int> all;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& [gpio, line] : lines_) {
            all.push_back(gpio);
        }
    }
    for (int gpio : all) {
        release(gpio);
    }
}

bool Gpio::write(int gpio, int value) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = lines_.find(gpio);
    if (it == lines_.end() || it->second.config.direction == Direction::Input) {
        return false;
    }
    it->second.sim_value = value ? 1 : 0;
#if !USE_DESKTOP
    if (it->second.fd >= 0) {
        gpio_v2_line_values values{};
        values.bits = value ? 1 : 0;
        values.mask = 1;
        return ioctl(it->second.fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &values) >= 0;
    }
#endif
    return true;
}

int Gpio::sim_read_locked(int gpio, const Line& line) const {
    if (line.config.direction == Direction::Output) {
        return line.sim_value;
    }
    if (line.config.direction == Direction::OpenDrain) {
        if (line.sim_value == 0) {
            return 0;
        }
    }
    auto forced = sim_inputs_.find(gpio);
    if (forced != sim_inputs_.end()) {
        return forced->second;
    }
    switch (line.config.bias) {
        case Bias::Up:
            return 1;
        case Bias::Down:
            return 0;
        case Bias::Off:
        default: {
            // A floating input in the simulator slowly wanders so that
            // watchers and edge triggers have something to show.
            const auto now = std::chrono::steady_clock::now().time_since_epoch();
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
            return static_cast<int>((ms / (700 + gpio * 37)) & 1);
        }
    }
}

int Gpio::read(int gpio) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = lines_.find(gpio);
    if (it == lines_.end()) {
        return -1;
    }
#if !USE_DESKTOP
    if (it->second.fd >= 0) {
        gpio_v2_line_values values{};
        values.mask = 1;
        if (ioctl(it->second.fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &values) < 0) {
            return -1;
        }
        return static_cast<int>(values.bits & 1);
    }
#endif
    return sim_read_locked(gpio, it->second);
}

bool Gpio::read_edge(int gpio, EdgeEvent& event) {
#if USE_DESKTOP
    (void)gpio;
    (void)event;
    return false;
#else
    int fd = -1;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = lines_.find(gpio);
        if (it == lines_.end()) {
            return false;
        }
        fd = it->second.fd;
    }
    if (fd < 0) {
        return false;
    }
    gpio_v2_line_event raw{};
    const auto got = ::read(fd, &raw, sizeof(raw));
    if (got != static_cast<ssize_t>(sizeof(raw))) {
        return false;
    }
    event.timestamp_ns = raw.timestamp_ns;
    event.rising = raw.id == GPIO_V2_LINE_EVENT_RISING_EDGE;
    return true;
#endif
}

int Gpio::event_fd(int gpio) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = lines_.find(gpio);
    return it == lines_.end() ? -1 : it->second.fd;
}

bool Gpio::claimed(int gpio) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lines_.count(gpio) != 0;
}

std::string Gpio::owner(int gpio) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = lines_.find(gpio);
    return it == lines_.end() ? std::string{} : it->second.owner;
}

LineConfig Gpio::config(int gpio) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = lines_.find(gpio);
    return it == lines_.end() ? LineConfig{} : it->second.config;
}

void Gpio::sim_set_input(int gpio, int value) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (value < 0) {
        sim_inputs_.erase(gpio);
    } else {
        sim_inputs_[gpio] = value ? 1 : 0;
    }
}

} // namespace hw
