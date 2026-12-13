/*
 * RTX Analyzer - pin scripts.
 *
 * Two kinds of script are supported:
 *  - .pcs  "pin config script", a tiny indentation based language interpreted
 *          natively in a real-time thread (see docs/SCRIPTING.md);
 *  - .py   Python 3 run by the system interpreter with a bundled
 *          MicroPython-style `machine` / `utime` module.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace engine {

struct ScriptPin {
    int gpio{-1};
    std::string alias;
    std::string mode;  // "OUT", "IN", "PWM"
    int level{-1};
};

enum class ScriptState {
    Idle,
    Running,
    Finished,
    Failed,
    Stopped,
};

struct ParseResult {
    bool ok{true};
    int line{0};
    std::string message;
    std::vector<ScriptPin> pins;
};

// Validates a .pcs source without running it.
ParseResult check_pcs(const std::string& source);

class ScriptHost {
public:
    static ScriptHost& instance();

    // `path` decides the language; `source` is the text to run for .pcs.
    bool start(const std::string& path, const std::string& source, std::string& error);
    void stop();
    void poll();  // call from the UI loop (collects Python output)

    ScriptState state() const;
    bool running() const;
    std::string name() const;
    int current_line() const;
    uint64_t ticks() const;
    std::string status_line() const;
    std::vector<ScriptPin> pins() const;
    std::vector<std::string> log_tail(size_t count) const;
    void clear_log();

    void set_python_path(const std::string& module_dir);
    void log(const std::string& line);

    struct Impl;

private:
    ScriptHost();
    ~ScriptHost();

    std::unique_ptr<Impl> impl_;
};

} // namespace engine
