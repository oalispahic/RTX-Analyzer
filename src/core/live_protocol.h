/*
 * RTX Analyzer - wire format of the live stream between the app and
 * `rtx_analyzer attach`. Both ends run on the same machine (Unix socket),
 * so integers are in host order.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>
#include <cstring>
#include <string>

namespace live {

enum class Channel : uint8_t {
    App,
    Uart,
    I2c,
    Spi,
    Gpio,
    Script,
};
constexpr int kChannelCount = 6;

inline const char* channel_name(Channel channel) {
    static const char* names[] = {"app", "uart", "i2c", "spi", "gpio", "script"};
    const auto index = static_cast<size_t>(channel);
    return index < kChannelCount ? names[index] : "?";
}

enum class FrameType : uint8_t {
    Hello = 1,   // app -> client: app instance id; the recent history follows
    Live = 2,    // app -> client: end of the history; payload: what is open now
    Rx = 3,      // raw bytes read from the target
    Tx = 4,      // raw bytes sent to the target
    Line = 5,    // app -> client: one text line; client -> app: UART text, the app adds its line ending
    State = 6,   // app -> client: a port opened or closed
    Notice = 7,  // app -> this client only: errors, dropped data
    Send = 8,    // client -> app: raw bytes for the UART
};

struct FrameHeader {
    uint8_t type{0};
    uint8_t channel{0};
    uint16_t reserved{0};
    uint32_t size{0};    // payload bytes that follow
    uint64_t seq{0};     // increasing per app run, 0 for frames meant for one client
    uint64_t time_ms{0}; // wall clock
};
static_assert(sizeof(FrameHeader) == 24, "live frame header layout");

constexpr uint32_t kMaxPayload = 64 * 1024;

inline std::string make_frame(FrameType type, Channel channel, uint64_t seq, uint64_t time_ms, const void* data,
                              size_t size) {
    FrameHeader header;
    header.type = static_cast<uint8_t>(type);
    header.channel = static_cast<uint8_t>(channel);
    header.size = static_cast<uint32_t>(size);
    header.seq = seq;
    header.time_ms = time_ms;
    std::string frame(sizeof(header) + size, '\0');
    std::memcpy(&frame[0], &header, sizeof(header));
    if (size) {
        std::memcpy(&frame[sizeof(header)], data, size);
    }
    return frame;
}

// Takes one complete frame from buffer[at..]. Returns 1 and moves `at`
// forward, 0 when more bytes are needed, -1 when the stream is broken.
inline int take_frame(const std::string& buffer, size_t& at, FrameHeader& header, std::string& payload) {
    if (buffer.size() - at < sizeof(header)) {
        return 0;
    }
    std::memcpy(&header, buffer.data() + at, sizeof(header));
    if (header.size > kMaxPayload) {
        return -1;
    }
    if (buffer.size() - at < sizeof(header) + header.size) {
        return 0;
    }
    payload.assign(buffer, at + sizeof(header), header.size);
    at += sizeof(header) + header.size;
    return 1;
}

} // namespace live
