/*
 * RTX Analyzer - the open UART. Background threads read and write the port,
 * so it keeps up at high baud rates whatever the screen is doing, and the
 * terminal page and the live stream see the same bytes.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "serial.h"
#include "settings.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace core {

class UartSession {
public:
    enum class Kind {
        Rx,
        Tx,
        Error,
    };
    struct Event {
        Kind kind;
        uint64_t at_ms;  // hw::now_ms()
        std::vector<uint8_t> data;
    };

    static UartSession& instance();

    bool open(const hw::SerialConfig& config, bool simulate, std::string& error);
    void close();
    bool is_open() const { return open_; }
    std::string describe() const { return describe_; }  // UI thread

    // Queues bytes for the port; they come back as a Tx event once written.
    bool send(std::vector<uint8_t> data, std::string& error);
    // Line ending given to lines typed in an attached terminal.
    void set_line_ending(LineEnding eol) { eol_ = eol; }

    std::vector<Event> take_events();

private:
    UartSession();
    ~UartSession();

    void read_loop();
    void write_loop();
    void push(Kind kind, std::vector<uint8_t> data);

    std::unique_ptr<hw::SerialLink> link_;
    std::string describe_;
    size_t write_chunk_{64};
    std::atomic<bool> open_{false};
    std::atomic<LineEnding> eol_{LineEnding::CrLf};
    std::thread reader_;
    std::thread writer_;

    std::mutex tx_mutex_;
    std::condition_variable tx_cv_;
    std::deque<std::vector<uint8_t>> tx_queue_;
    size_t tx_bytes_{0};

    std::mutex event_mutex_;
    std::vector<Event> events_;
    size_t event_bytes_{0};
};

void append_line_ending(std::vector<uint8_t>& data, LineEnding eol);

} // namespace core
