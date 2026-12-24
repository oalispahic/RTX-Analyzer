/*
 * RTX Analyzer - the open UART.
 *
 * SPDX-License-Identifier: MIT
 */

#include "uart_session.h"

#include "live_hub.h"
#include "timing.h"

#include <algorithm>

namespace core {
namespace {

constexpr size_t kMaxQueuedTx = 256 * 1024;
constexpr size_t kMaxQueuedEvents = 1024 * 1024;

} // namespace

void append_line_ending(std::vector<uint8_t>& data, LineEnding eol) {
    if (eol == LineEnding::Cr || eol == LineEnding::CrLf) {
        data.push_back('\r');
    }
    if (eol == LineEnding::Lf || eol == LineEnding::CrLf) {
        data.push_back('\n');
    }
}

UartSession& UartSession::instance() {
    static UartSession session;
    return session;
}

UartSession::UartSession() {
    live::Hub::instance().set_send_handler([this](const std::string& text, bool raw, std::string& error) {
        std::vector<uint8_t> data(text.begin(), text.end());
        if (!raw) {
            append_line_ending(data, eol_);
        }
        return send(std::move(data), error);
    });
}

UartSession::~UartSession() {
    live::Hub::instance().set_send_handler(nullptr);
    close();
}

bool UartSession::open(const hw::SerialConfig& config, bool simulate, std::string& error) {
    close();
    auto link = hw::make_serial_for(config, simulate);
    if (!link->open(config, error)) {
        return false;
    }
    link_ = std::move(link);
    describe_ = link_->describe();
    // Each chunk gets the link's full write timeout: about 50 ms of data.
    write_chunk_ = std::clamp<size_t>(config.baud / 200, 8, 4096);
    {
        std::lock_guard<std::mutex> lock(event_mutex_);
        events_.clear();
        event_bytes_ = 0;
    }
    live::Hub::instance().state(live::Channel::Uart,
                                describe_ + " " + std::to_string(config.baud) + " " + hw::serial_format(config));
    {
        std::lock_guard<std::mutex> lock(tx_mutex_);
        open_ = true;
    }
    reader_ = std::thread([this] { read_loop(); });
    writer_ = std::thread([this] { write_loop(); });
    return true;
}

void UartSession::close() {
    {
        std::lock_guard<std::mutex> lock(tx_mutex_);
        if (!open_) {
            return;
        }
        open_ = false;
        tx_queue_.clear();
        tx_bytes_ = 0;
    }
    tx_cv_.notify_all();
    reader_.join();
    writer_.join();
    link_->close();
    link_.reset();
    live::Hub::instance().state(live::Channel::Uart, "");
}

bool UartSession::send(std::vector<uint8_t> data, std::string& error) {
    {
        std::lock_guard<std::mutex> lock(tx_mutex_);
        if (!open_) {
            error = "the UART terminal is not open on the device";
            return false;
        }
        if (tx_bytes_ + data.size() > kMaxQueuedTx) {
            error = "still sending, try again";
            return false;
        }
        if (data.empty()) {
            return true;
        }
        tx_bytes_ += data.size();
        tx_queue_.push_back(std::move(data));
    }
    tx_cv_.notify_one();
    return true;
}

std::vector<UartSession::Event> UartSession::take_events() {
    std::lock_guard<std::mutex> lock(event_mutex_);
    std::vector<Event> out;
    out.swap(events_);
    event_bytes_ = 0;
    return out;
}

void UartSession::push(Kind kind, std::vector<uint8_t> data) {
    std::lock_guard<std::mutex> lock(event_mutex_);
    if (event_bytes_ + data.size() > kMaxQueuedEvents) {
        return;  // the screen stalled; the live stream still has it
    }
    event_bytes_ += data.size();
    events_.push_back({kind, hw::now_ms(), std::move(data)});
}

void UartSession::read_loop() {
    uint8_t buffer[4096];
    while (open_) {
        const size_t got = link_->read(buffer, sizeof(buffer));
        if (got == 0) {
            link_->wait_readable(20);
            // Let a few more bytes arrive instead of waking for each one.
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }
        live::Hub::instance().publish(live::FrameType::Rx, live::Channel::Uart, buffer, got);
        push(Kind::Rx, std::vector<uint8_t>(buffer, buffer + got));
    }
}

void UartSession::write_loop() {
    while (true) {
        std::vector<uint8_t> data;
        {
            std::unique_lock<std::mutex> lock(tx_mutex_);
            tx_cv_.wait(lock, [this] { return !open_ || !tx_queue_.empty(); });
            if (!open_) {
                return;
            }
            data = std::move(tx_queue_.front());
            tx_queue_.pop_front();
            tx_bytes_ -= data.size();
        }
        // Shown before it is written, so an answer never precedes it.
        for (size_t at = 0; at < data.size(); at += live::kMaxPayload) {
            live::Hub::instance().publish(live::FrameType::Tx, live::Channel::Uart, data.data() + at,
                                          std::min<size_t>(data.size() - at, live::kMaxPayload));
        }
        push(Kind::Tx, data);
        std::string error;
        for (size_t at = 0; at < data.size() && open_; at += write_chunk_) {
            if (!link_->write(data.data() + at, std::min(write_chunk_, data.size() - at), error)) {
                live::Hub::instance().line(live::Channel::Uart, "TX failed: " + error);
                push(Kind::Error, std::vector<uint8_t>(error.begin(), error.end()));
                break;
            }
        }
    }
}

} // namespace core
