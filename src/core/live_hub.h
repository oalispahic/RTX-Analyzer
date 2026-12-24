/*
 * RTX Analyzer - live stream: everything the app reads (UART, I2C, SPI, GPIO
 * edges, script output) is published here, and a background thread serves it
 * on a Unix socket to `rtx_analyzer attach`, typically run over SSH.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "live_protocol.h"

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace live {

// The socket: $RTX_SOCKET, else in $SPKG_DATA_DIR (visible outside the spkg
// sandbox), else /tmp.
std::string socket_path();

class Hub {
public:
    static Hub& instance();

    // Serving on the socket. Data published before start() is still kept as
    // history, so a client sees what happened just before it attached.
    bool start(std::string& error);
    void stop();
    bool running() const { return running_; }
    int clients() const { return client_count_; }

    // Safe from any thread; never waits for a client.
    void publish(FrameType type, Channel channel, const void* data, size_t size);
    void line(Channel channel, const std::string& text);
    // What is open on a channel, e.g. "/dev/ttyAMA0 115200 8N1"; empty: closed.
    void state(Channel channel, const std::string& text);

    // Gets UART data typed in a client; called on the hub thread. `raw` is
    // false for a text line that still needs its line ending.
    using SendHandler = std::function<bool(const std::string& data, bool raw, std::string& error)>;
    void set_send_handler(SendHandler handler);

private:
    struct Client {
        int fd{-1};
        std::string in;
        std::string out;
        size_t sent{0};
        size_t dropped{0};
        bool dead{false};
    };

    Hub() = default;
    ~Hub();

    void loop();
    void wake();
    void accept_client();
    void read_client(Client& client);
    void flush_client(Client& client);
    void queue(Client& client, const std::string& frame);

    std::mutex mutex_;  // history_, states_, clients_ and their buffers, seq_, handler_
    std::deque<std::string> history_;
    size_t history_bytes_{0};
    std::map<Channel, std::string> states_;
    std::vector<std::unique_ptr<Client>> clients_;
    uint64_t seq_{0};
    SendHandler handler_;

    std::atomic<bool> running_{false};
    std::atomic<int> client_count_{0};
    std::thread thread_;
    std::string path_;
    int listen_fd_{-1};
    int wake_read_{-1};
    int wake_write_{-1};
};

// How to reach this device from a laptop, for the on-screen panel.
struct AttachInfo {
    std::string login;    // "pi@192.168.1.10"; empty when the address is unknown
    std::string command;  // "rtx"
    bool first_time{false};  // `command` is a one-time setup; afterwards it is "rtx"
    bool ssh_off{false};  // nothing listens on port 22
};
AttachInfo attach_info();

} // namespace live
