/*
 * RTX Analyzer - GPIO access through the Linux GPIO character device (v2 uAPI).
 *
 * On the desktop simulator (or when no gpiochip can be opened) every call is
 * served by an in-memory simulation so the UI stays usable.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace hw {

enum class Direction {
    Input,
    Output,
    OpenDrain,
};

enum class Bias {
    Off,
    Up,
    Down,
};

enum class Edge {
    None,
    Rising,
    Falling,
    Both,
};

struct LineConfig {
    Direction direction{Direction::Input};
    Bias bias{Bias::Off};
    int initial{0};
    Edge edge{Edge::None};
};

struct EdgeEvent {
    uint64_t timestamp_ns{0};
    bool rising{false};
};

const char* bias_name(Bias bias);

class Gpio {
public:
    static Gpio& instance();

    // Opens a chip by path ("/dev/gpiochip0") or picks one automatically
    // when `path` is empty or "auto". Falls back to simulation on failure.
    bool open_chip(const std::string& path, std::string& error);
    bool simulated() const;
    std::string chip_description() const;

    bool claim(int gpio, const LineConfig& config, const std::string& owner, std::string& error);
    bool reconfigure(int gpio, const LineConfig& config, std::string& error);
    void release(int gpio);
    void release_owner(const std::string& owner);
    void release_all();

    bool write(int gpio, int value);
    int read(int gpio);                         // claimed line: 0/1, -1 on error
    bool read_edge(int gpio, EdgeEvent& event); // non-blocking, claimed line with edges
    int event_fd(int gpio) const;               // pollable fd, -1 when simulated

    bool claimed(int gpio) const;
    std::string owner(int gpio) const;
    LineConfig config(int gpio) const;

    // Simulation helper: drives the level seen by a simulated input.
    void sim_set_input(int gpio, int value);

private:
    Gpio() = default;
    ~Gpio();

    struct Line {
        int fd{-1};
        std::string owner;
        LineConfig config;
        int sim_value{0};
    };

    int sim_read_locked(int gpio, const Line& line) const;

    mutable std::mutex mutex_;
    std::map<int, Line> lines_;
    std::map<int, int> sim_inputs_;
    int chip_fd_{-1};
    std::string chip_path_;
    std::string chip_label_;
    bool tried_open_{false};
};

std::vector<std::string> list_gpio_chips();

} // namespace hw
