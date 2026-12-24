/*
 * RTX Analyzer - UART: setup form and terminal.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "board.h"
#include "gpio.h"
#include "serial.h"
#include "timing.h"
#include "live_hub.h"
#include "uart_session.h"

#include <algorithm>
#include <cstdio>
#include <deque>

namespace ui {
namespace {

enum class Kind {
    Rx,
    Tx,
    Sys,
};

struct LogEntry {
    uint64_t at_ms;
    Kind kind;
    std::vector<uint8_t> data;
};

// One wrapped display line of the terminal.
struct Line {
    std::string text;
    uint32_t color;
    uint32_t bar;
    uint32_t bg;
    std::string stamp;  // first line of an entry only
};

enum class View {
    Setup,
    Compact,
    Console,
};

// Ctrl+letter arrives as 1..26; some of those collide with LVGL key codes,
// so the terminal only uses free ones.
constexpr uint32_t kCtrlA = 1;   // text size
constexpr uint32_t kCtrlD = 4;   // timestamps
constexpr uint32_t kCtrlE = 5;   // line ending
constexpr uint32_t kCtrlF = 6;   // full screen / compact
constexpr uint32_t kCtrlL = 12;  // clear
constexpr uint32_t kCtrlX = 24;  // hex view

class UartScreen final : public Screen {
public:
    using Screen::Screen;
    ~UartScreen() override { close_link(); }

    const char* tab_name() const override { return "UART"; }

    // The terminal's TX line takes typed text, so F/X/Z/C stay letters.
    bool captures_keys() const override { return view_ != View::Setup; }

    Chrome chrome() const override {
        switch (view_) {
            case View::Setup: return Chrome::Standard;
            case View::Compact: return Chrome::Bare;
            case View::Console: return Chrome::None;
        }
        return Chrome::Standard;
    }

    std::string title() const override { return "UART setup"; }
    std::string subtitle() const override {
        const auto& c = ctx_.settings.uart;
        if (c.port == hw::SerialPort::Soft) {
            return "soft " + hw::gpio_name(c.tx_gpio) + " · " + hw::gpio_name(c.rx_gpio);
        }
        return c.device;
    }
    uint32_t pad_color(int number) const override {
        const auto& c = ctx_.settings.uart;
        const auto& t = theme();
        if (c.port == hw::SerialPort::Header) {
            if (number == 12 || number == 14) return t.accent;
            if (number == 4) return t.link;
        }
        if (c.port == hw::SerialPort::Soft) {
            const int g = hw::ext_header()[static_cast<size_t>(number - 1)].gpio;
            if (g == c.tx_gpio || g == c.rx_gpio) return t.accent;
        }
        return usage_color(number);
    }
    PinMapMode pin_map_mode() const override { return PinMapMode::Uart; }

    void build(lv_obj_t* root) override {
        switch (view_) {
            case View::Setup: build_setup(root); break;
            case View::Compact: build_compact(root); break;
            case View::Console: build_console(root); break;
        }
    }

    std::vector<Hint> hints() const override {
        if (view_ == View::Compact) {
            if (scroll_back_ > 0) {
                return {{"↵", "Live", true}, {"↑↓", "Scroll"}, {"‹ ›", "Page"}, {"^F", "Full"}, {"Esc", "Close"}};
            }
            return {{"↵", "Send", true}, {"↑↓", ""}, {"^F", "Full"}, {"^O", "SSH"}, {"Esc", "Close"}};
        }
        return {{"↑↓", "Row"}, {"‹ ›", "Change"}, {"↵", "Open", true}, {"Esc", "Home"}};
    }

    bool on_key(const Key& key) override {
        return view_ == View::Setup ? setup_key(key) : terminal_key(key);
    }

    void on_tick() override {
        if (!session_.is_open()) {
            return;
        }
        bool got_any = false;
        for (auto& event : session_.take_events()) {
            switch (event.kind) {
                case core::UartSession::Kind::Rx:
                    got_any = true;
                    receive(event.data);
                    break;
                case core::UartSession::Kind::Tx:  // typed here or in an attached terminal
                    tx_bytes_ += event.data.size();
                    last_tx_ = hw::now_ms();
                    if (ctx_.settings.uart_options.echo) {
                        flush_pending();
                        push({event.at_ms, Kind::Tx, event.data});
                    }
                    break;
                case core::UartSession::Kind::Error:
                    toast("TX: " + std::string(event.data.begin(), event.data.end()), Tone::Error);
                    break;
            }
        }
        const uint64_t now = hw::now_ms();
        if (got_any) {
            last_rx_ = now;
        }
        if (!pending_.empty() && now - last_rx_ > 80) {
            flush_pending();
        }
        // Activity lamps go dark after a moment.
        const bool lamps = now - last_rx_ < 250 || now - last_tx_ < 250;
        const int attached = live::Hub::instance().clients();
        if (got_any || dirty_log_ || lamps != lamps_lit_ || attached != attached_) {
            lamps_lit_ = lamps;
            attached_ = attached;
            dirty_log_ = false;
            invalidate();
        }
    }

private:
    void receive(const std::vector<uint8_t>& data) {
        rx_bytes_ += data.size();
        for (uint8_t byte : data) {
            pending_.push_back(byte);
            const bool line_done = byte == '\n' && !ctx_.settings.uart_options.hex_view;
            if (line_done || pending_.size() >= 512) {
                flush_pending();
            }
        }
        if (pending_.size() >= 64) {
            flush_pending();
        }
    }

    // ------------------------------------------------------------------ setup
    std::vector<Field> fields() {
        auto& c = ctx_.settings.uart;
        auto& o = ctx_.settings.uart_options;
        std::vector<Field> list;

        Field port{"Port"};
        port.options = {"Header", "Grove", "USB", "Soft"};
        port.selected = static_cast<int>(c.port);
        port.change = [this, &c](int d) {
            c.port = static_cast<hw::SerialPort>((static_cast<int>(c.port) + d + 4) % 4);
            const auto devices = hw::list_serial_devices(c.port);
            if (c.port == hw::SerialPort::Usb) {
                c.device = devices.empty() ? "/dev/ttyUSB0" : devices.front();
            } else if (c.port != hw::SerialPort::Soft) {
                c.device = devices.empty() ? "/dev/serial0" : devices.front();
            }
            save_soon();
        };
        list.push_back(port);

        if (c.port == hw::SerialPort::Soft) {
            Field tx{"TX pin", hw::gpio_with_pin(c.tx_gpio)};
            tx.change = [this, &c](int d) {
                c.tx_gpio = hw::cycle_gpio(c.tx_gpio, d);
                save_soon();
            };
            list.push_back(tx);
            Field rx{"RX pin", hw::gpio_with_pin(c.rx_gpio)};
            rx.change = [this, &c](int d) {
                c.rx_gpio = hw::cycle_gpio(c.rx_gpio, d);
                save_soon();
            };
            list.push_back(rx);
        } else {
            const auto devices = hw::list_serial_devices(c.port);
            Field dev{"Device", c.device};
            dev.note = devices.empty() ? "none found" : std::to_string(devices.size()) + " found";
            dev.change = [this, &c, devices](int d) {
                if (devices.empty()) {
                    return;
                }
                auto it = std::find(devices.begin(), devices.end(), c.device);
                int index = it == devices.end() ? 0 : static_cast<int>(it - devices.begin()) + d;
                index = (index % static_cast<int>(devices.size()) + static_cast<int>(devices.size())) %
                        static_cast<int>(devices.size());
                c.device = devices[static_cast<size_t>(index)];
                save_soon();
            };
            dev.activate = [this, &c] {
                ctx_.shell->prompt("Serial device path", c.device, "e.g. /dev/ttyACM0", [this, &c](const std::string& v) {
                    if (!v.empty()) {
                        c.device = v;
                        save_soon();
                    }
                });
            };
            list.push_back(dev);
        }

        Field baud{"Baud", std::to_string(c.baud)};
        baud.note = c.port == hw::SerialPort::Soft ? "max " + std::to_string(hw::soft_uart_max_baud()) : "E to type";
        baud.change = [this, &c](int d) {
            c.baud = cycle_preset(hw::standard_bauds(), c.baud, d);
            save_soon();
        };
        baud.activate = [this, &c] {
            ctx_.shell->prompt("Custom baud rate", std::to_string(c.baud), "any integer, e.g. 31250 or 250k",
                               [this, &c](const std::string& v) {
                                   const uint32_t value = parse_number(v, 0);
                                   if (value >= 50 && value <= 4000000) {
                                       c.baud = value;
                                       save_soon();
                                   } else {
                                       toast("baud must be 50..4000000", Tone::Error);
                                   }
                               });
        };
        list.push_back(baud);

        Field bits{"Data bits"};
        bits.options = {"5", "6", "7", "8"};
        bits.selected = c.data_bits - 5;
        bits.change = [this, &c](int d) {
            c.data_bits = std::clamp(c.data_bits + d, 5, 8);
            save_soon();
        };
        list.push_back(bits);

        Field parity{"Parity"};
        parity.options = {"None", "Even", "Odd"};
        parity.selected = static_cast<int>(c.parity);
        parity.change = [this, &c](int d) {
            c.parity = static_cast<hw::Parity>((static_cast<int>(c.parity) + d + 3) % 3);
            save_soon();
        };
        list.push_back(parity);

        Field stop{"Stop bits"};
        stop.options = {"1", "2"};
        stop.selected = c.stop_bits - 1;
        stop.change = [this, &c](int) {
            c.stop_bits = c.stop_bits == 1 ? 2 : 1;
            save_soon();
        };
        list.push_back(stop);

        Field flow{"Flow"};
        flow.options = {"None", "RTS/CTS", "XON"};
        flow.selected = static_cast<int>(c.flow);
        flow.enabled = c.port != hw::SerialPort::Soft;
        flow.change = [this, &c](int d) {
            c.flow = static_cast<hw::FlowControl>((static_cast<int>(c.flow) + d + 3) % 3);
            save_soon();
        };
        list.push_back(flow);

        Field eol{"TX end"};
        eol.options = {"none", "CR", "LF", "CRLF"};
        eol.selected = static_cast<int>(o.eol);
        eol.change = [this, &o](int d) {
            o.eol = static_cast<core::LineEnding>((static_cast<int>(o.eol) + d + 4) % 4);
            save_soon();
        };
        list.push_back(eol);

        Field view{"View"};
        view.options = {"ASCII", "Hex"};
        view.selected = o.hex_view ? 1 : 0;
        view.change = [this, &o](int) {
            o.hex_view = !o.hex_view;
            save_soon();
        };
        list.push_back(view);

        Field send{"Send as"};
        send.options = {"Text", "Hex"};
        send.selected = o.hex_send ? 1 : 0;
        send.change = [this, &o](int) {
            o.hex_send = !o.hex_send;
            save_soon();
        };
        list.push_back(send);

        Field echo{"Echo TX"};
        echo.options = {"On", "Off"};
        echo.selected = o.echo ? 0 : 1;
        echo.change = [this, &o](int) {
            o.echo = !o.echo;
            save_soon();
        };
        list.push_back(echo);

        return list;
    }

    void build_setup(lv_obj_t* root) {
        const auto& t = theme();
        const auto& c = ctx_.settings.uart;
        auto list = fields();
        focus_ = std::clamp(focus_, 0, static_cast<int>(list.size()) - 1);
        constexpr int kVisible = 3;
        scroll_ = clamp_scroll(focus_, scroll_, kVisible, static_cast<int>(list.size()));
        draw_form(root, 8, kContentY + 1, 302, 72, kVisible, list, focus_, scroll_, 25);

        // Wiring and the Open button stay put below the form.
        std::string wiring;
        switch (c.port) {
            case hw::SerialPort::Header: wiring = "TX → 12 · RX ← 14 · GND 4"; break;
            case hw::SerialPort::Grove: wiring = "TX yellow · RX white · GND"; break;
            case hw::SerialPort::Usb: wiring = "USB serial adapter"; break;
            case hw::SerialPort::Soft:
                wiring = "TX → " + hw::gpio_name(c.tx_gpio) + " · RX ← " + hw::gpio_name(c.rx_gpio);
                break;
        }
        const int y = kContentY + 77;
        const int bw = text_width("Open", t.strong) + 26;
        if (!status_.empty()) {
            text_dots(root, 8, y + (24 - line_height(t.font)) / 2, status_, t.error, t.font, 300 - bw);
        } else {
            text_dots(root, 8, y + (24 - line_height(t.value)) / 2, wiring, t.text, t.value, 300 - bw);
        }
        button(root, kScreenW - 8 - bw, y, bw, 24, "Open", ButtonKind::Primary);
    }

    bool setup_key(const Key& key) {
        auto list = fields();
        const int count = static_cast<int>(list.size());
        switch (key.code) {
            case kKeyUp:
                focus_ = (focus_ - 1 + count) % count;
                return true;
            case kKeyDown:
                focus_ = (focus_ + 1) % count;
                return true;
            case kKeyLeft:
            case kKeyRight: {
                auto& f = list[static_cast<size_t>(focus_)];
                if (f.change && f.enabled) {
                    f.change(key.code == kKeyRight ? 1 : -1);
                }
                return true;
            }
            case kKeyEnter: {
                auto& f = list[static_cast<size_t>(focus_)];
                if (f.activate && !f.change) {
                    f.activate();
                } else {
                    open_terminal();
                }
                return true;
            }
            default:
                break;
        }
        if (key.is('e') && list[static_cast<size_t>(focus_)].activate) {
            list[static_cast<size_t>(focus_)].activate();  // type a custom value
            return true;
        }
        if (key.is('o')) {
            open_terminal();
            return true;
        }
        return false;
    }

    void save_soon() {
        status_.clear();
        ctx_.save();
    }

    // --------------------------------------------------------------- terminal
    void open_terminal() {
        close_link();
        auto& c = ctx_.settings.uart;
        std::string error;
        if (c.port == hw::SerialPort::Grove && !ctx_.simulate) {
            if (!set_grove_mux(ctx_, false, error)) {
                status_ = "Grove mux: " + error;
                toast(status_, Tone::Error);
                return;
            }
        }
        session_.set_line_ending(ctx_.settings.uart_options.eol);
        if (!session_.open(c, ctx_.simulate, error)) {
            status_ = error;
            toast(error, Tone::Error);
            release_grove_mux();
            return;
        }
        status_.clear();
        view_ = View::Compact;
        log_.clear();
        rx_bytes_ = tx_bytes_ = 0;
        scroll_back_ = 0;
        last_total_ = 0;
        opened_at_ = hw::now_ms();
        add_info("port open · " + session_.describe() + " · " + std::to_string(c.baud) + " " + hw::serial_format(c));
        toast("UART open", Tone::Good);
    }

    void close_link() {
        flush_pending();
        session_.close();
        release_grove_mux();
    }

    void add_info(const std::string& message) {
        push({hw::now_ms(), Kind::Sys, std::vector<uint8_t>(message.begin(), message.end())});
    }

    void push(const LogEntry& entry) {
        log_.push_back(entry);
        while (log_.size() > kMaxEntries) {
            log_.pop_front();
        }
        dirty_log_ = true;
    }

    void flush_pending() {
        if (pending_.empty()) {
            return;
        }
        push({hw::now_ms(), Kind::Rx, pending_});
        pending_.clear();
    }

    std::string render_entry(const LogEntry& e) const {
        if (e.kind == Kind::Sys) {
            return "# " + std::string(e.data.begin(), e.data.end());
        }
        std::string out = e.kind == Kind::Tx ? "› " : "";
        if (ctx_.settings.uart_options.hex_view) {
            return out + hex_bytes(e.data, 4096);
        }
        for (uint8_t b : e.data) {
            if (b == '\r' || b == '\n') {
                continue;
            }
            if (b == '\t') {
                out += "  ";
            } else if (b >= 32 && b < 127) {
                out += static_cast<char>(b);
            } else {
                out += "\\x" + hex_byte(b);
            }
        }
        return out;
    }

    static bool contains(const std::string& text, const char* word) { return text.find(word) != std::string::npos; }

    // Wraps every log entry into display lines `cols` characters wide.
    std::vector<Line> wrap(int cols, bool stamps) const {
        const auto& t = theme();
        std::vector<Line> lines;
        cols = std::max(cols, 8);
        for (const auto& e : log_) {
            const std::string body = render_entry(e);
            uint32_t color = t.text;
            uint32_t bar = t.link;
            uint32_t bg = kNone;
            if (e.kind == Kind::Tx) {
                color = t.accent;
                bar = t.accent;
            } else if (e.kind == Kind::Sys) {
                color = t.dim;
                bar = t.pad_pwr_bd;
            } else if (contains(body, "ERR") || contains(body, "FAIL") || contains(body, "panic")) {
                color = t.error;
                bar = t.error;
                bg = 0x2A1A2A;
            } else if (contains(body, "WARN")) {
                color = t.warn;
                bar = t.warn;
                bg = 0x2A2430;
            }
            std::string stamp;
            if (stamps) {
                const uint64_t rel = e.at_ms - opened_at_;
                char buffer[16];
                std::snprintf(buffer, sizeof(buffer), "%02u:%02u.%u", static_cast<unsigned>(rel / 60000 % 100),
                              static_cast<unsigned>(rel / 1000 % 60), static_cast<unsigned>(rel / 100 % 10));
                stamp = buffer;
            }
            if (body.empty()) {
                lines.push_back({"", color, bar, bg, stamp});
                continue;
            }
            for (size_t at = 0; at < body.size(); at += static_cast<size_t>(cols)) {
                lines.push_back({body.substr(at, static_cast<size_t>(cols)), color, bar, bg, at == 0 ? stamp : ""});
            }
        }
        return lines;
    }

    // Keeps the view still while new lines arrive and the user reads back.
    void anchor(int total) {
        if (scroll_back_ > 0 && last_total_ > 0 && total > last_total_) {
            scroll_back_ += total - last_total_;
        }
        last_total_ = total;
    }

    const lv_font_t* term_font() const {
        const auto& t = theme();
        if (view_ == View::Compact) {
            return t.term_compact;
        }
        return t.term[std::clamp(ctx_.settings.text_size, 0, 2)];
    }

    // Draws the log into [top, bottom) and returns nothing; shared by both views.
    void draw_log(lv_obj_t* root, int top, int bottom, int line_h, int right_pad, int extra_bottom_lines) {
        const auto& t = theme();
        const lv_font_t* f = term_font();
        const bool stamps = ctx_.settings.uart_options.timestamps;
        const int char_w = std::max(1, text_width("0", f));
        const int stamp_w = stamps ? text_width("00:00.0", t.mono_s) + 6 : 0;
        const int text_x = 8 + stamp_w;
        const int cols = (kScreenW - text_x - right_pad) / char_w;
        const auto lines = wrap(cols, stamps);
        const int total = static_cast<int>(lines.size());
        anchor(total);
        const int rows = (bottom - top) / line_h - extra_bottom_lines;
        scroll_back_ = std::clamp(scroll_back_, 0, std::max(0, total - rows));
        const int end = total - scroll_back_;
        const int first = std::max(0, end - rows);
        // Bottom aligned, like a real terminal.
        int y = top + (rows - (end - first)) * line_h;
        lv_obj_t* clip = box(root, 0, top, kScreenW, bottom - top, kNone);
        for (int i = first; i < end; ++i) {
            const auto& l = lines[static_cast<size_t>(i)];
            const int ly = y - top;
            if (l.bg != kNone) {
                box(clip, 0, ly, kScreenW - right_pad + 4, line_h, l.bg);
            }
            box(clip, 0, ly, 3, line_h, l.bar);
            if (!l.stamp.empty()) {
                text_mid(clip, 8, ly, line_h, l.stamp, t.faint, t.mono_s);
            }
            text_mid(clip, text_x, ly, line_h, l.text, l.color, f);
            y += line_h;
        }
        visible_rows_ = rows;
        total_lines_ = total;
        scroll_thumb(root, kScreenW - 4, top + 2, rows * line_h - 4, first, rows, total);
    }

    void build_compact(lv_obj_t* root) {
        const auto& t = theme();
        const auto& c = ctx_.settings.uart;
        const auto& o = ctx_.settings.uart_options;
        // Top bar.
        box(root, 0, 0, kScreenW, 24, t.bar);
        box(root, 0, 24, kScreenW, 1, t.border);
        box(root, 4, 3, 18, 18, t.btn, kNone, 4);
        text_mid(root, 4, 3, 18, "‹", t.text, t.big, 18, LV_TEXT_ALIGN_CENTER);
        int x = 28;
        text_mid(root, x, 0, 24, "UART", t.text, t.title);
        x += text_width("UART", t.title) + 6;
        std::string pins = "USB";
        switch (c.port) {
            case hw::SerialPort::Header: pins = "12·14"; break;
            case hw::SerialPort::Grove: pins = "GRV"; break;
            case hw::SerialPort::Soft: pins = std::to_string(c.tx_gpio) + "·" + std::to_string(c.rx_gpio); break;
            case hw::SerialPort::Usb: break;
        }
        // With terminals attached over SSH the pill counts them, in place of the pins.
        const int attached = live::Hub::instance().clients();
        if (!attached) {
            text_mid(root, x, 0, 24, pins, t.dim, t.mono_s);
            x += text_width(pins, t.mono_s) + 6;
        }
        const bool open = session_.is_open();
        const std::string state = !open ? "closed" : (attached ? "SSH " + std::to_string(attached) : "open");
        const int pw = text_width(state, t.small) + 16;
        box(root, x, 5, pw, 15, open ? t.ok_bg : t.warn_bg, kNone, 8);
        box(root, x + 5, 10, 5, 5, open ? t.out : t.warn, kNone, 3);
        text_mid(root, x + 12, 5, 15, state, open ? t.out : t.warn, t.small);

        // Baud box at the right, lamps before it.
        const std::string baud = std::to_string(c.baud);
        const std::string fmt = hw::serial_format(c);
        const int bw = text_width(baud, t.mono_l) + text_width(fmt, t.mono_s) + 16;
        const int bx = kScreenW - 6 - bw;
        box(root, bx, 3, bw, 18, t.warn_bg, t.accent, 5);
        text_mid(root, bx + 6, 3, 18, baud, t.accent, t.mono_l);
        text_mid(root, bx + 10 + text_width(baud, t.mono_l), 4, 18, fmt, t.soft, t.mono_s);
        const uint64_t now = hw::now_ms();
        int lx = bx - 6 - text_width("TX", t.small);
        text_mid(root, lx, 0, 24, "TX", t.dim, t.small);
        box(root, lx - 9, 9, 6, 6, now - last_tx_ < 250 ? t.accent : t.key_bg, kNone, 3);
        lx -= 15 + text_width("RX", t.small);
        text_mid(root, lx, 0, 24, "RX", t.dim, t.small);
        box(root, lx - 9, 9, 6, 6, now - last_rx_ < 250 ? t.link : t.key_bg, kNone, 3);

        // Log.
        draw_log(root, 26, 124, 16, 8, 0);
        if (scroll_back_ > 0) {
            live_pill(root, 104);
        }

        // Input box.
        box(root, 6, 126, 308, 20, t.field, t.border, 6);
        text_mid(root, 13, 126, 20, "›", t.accent, t.mono);
        const int hex_w = text_width("HEX", t.mono_s) + 8;
        const std::string eol = core::line_ending_name(o.eol);
        const int eol_w = text_width(eol, t.mono_s) + 8;
        const int chips_x = 314 - 4 - hex_w - 3 - eol_w;
        chip(root, chips_x, 129, eol, t.key_bg, t.key_fg, t.mono_s, 4, 14);
        chip(root, chips_x + eol_w + 3, 129, "HEX", o.hex_send ? t.accent : t.key_bg,
             o.hex_send ? t.accent_fg : t.key_fg, t.mono_s, 4, 14);
        draw_input(root, 24, 126, 20, chips_x - 6 - 24, t.mono);
    }

    void build_console(lv_obj_t* root) {
        const auto& t = theme();
        const auto& c = ctx_.settings.uart;
        const auto& o = ctx_.settings.uart_options;
        box(root, 0, 0, kScreenW, 15, t.bar);
        box(root, 0, 15, kScreenW, 1, t.border);
        box(root, 2, 1, 13, 13, t.btn, kNone, 3);
        text_mid(root, 2, 1, 13, "‹", t.text, t.value, 13, LV_TEXT_ALIGN_CENTER);
        const bool open = session_.is_open();
        box(root, 19, 5, 6, 6, open ? t.out : t.warn, kNone, 3);
        std::string dev = open ? session_.describe() : c.device;
        if (dev.rfind("/dev/", 0) == 0) {
            dev = dev.substr(5);
        }
        if (dev.size() > 9) {
            dev = dev.substr(0, 9);
        }
        text_mid(root, 28, 0, 15, dev, t.text, t.mono_s);
        int x = 28 + text_width(dev, t.mono_s) + 5;
        const bool paused = scroll_back_ > 0;
        const int attached = live::Hub::instance().clients();
        const std::string live_text = attached ? "SSH " + std::to_string(attached) : "LIVE";
        x += chip(root, x, 2, paused ? "PAUSED" : live_text, paused ? t.accent : t.out, t.bg, t.mono_s, 3, 12) + 5;
        text_mid(root, x, 0, 15, std::to_string(total_lines_), t.faint, t.mono_s);

        // Right side: T  Aa M  ▭  115200 8N1
        const std::string baud = std::to_string(c.baud);
        const std::string fmt = hw::serial_format(c);
        int rx = kScreenW - 4 - text_width(fmt, t.mono_s);
        text_mid(root, rx, 0, 15, fmt, t.soft, t.mono_s);
        rx -= 4 + text_width(baud, t.mono);
        text_mid(root, rx, 0, 15, baud, t.accent, t.mono);
        static const char* sizes[] = {"Aa S", "Aa M", "Aa L"};
        const std::string sz = sizes[std::clamp(ctx_.settings.text_size, 0, 2)];
        rx -= 5 + text_width("^F", t.mono_s) + 6;
        chip(root, rx, 2, "^F", t.key_bg, t.key_fg, t.mono_s, 3, 12);
        rx -= 4 + text_width(sz, t.mono_s) + 6;
        chip(root, rx, 2, sz, t.key_bg, t.key_fg, t.mono_s, 3, 12);
        rx -= 4 + text_width("T", t.mono_s) + 6;
        chip(root, rx, 2, "T", o.timestamps ? t.accent : t.key_bg, o.timestamps ? t.accent_fg : t.key_fg, t.mono_s, 3,
             12);

        // Log, then the input line at the bottom of the flow.
        const lv_font_t* f = term_font();
        const int lh = line_height(f) + 1;
        draw_log(root, 17, kScreenH - 1, lh, 7, 1);
        const int input_y = 17 + visible_rows_ * lh;
        text_mid(root, 8, input_y, lh, "›", t.accent, f);
        draw_input(root, 8 + text_width("› ", f), input_y, lh, kScreenW - 30, f);
        if (paused) {
            live_pill(root, kScreenH - 22);
        }
    }

    void live_pill(lv_obj_t* root, int y) {
        const auto& t = theme();
        const std::string label = "↓ live  +" + std::to_string(scroll_back_);
        const int w = text_width(label, t.small) + 14;
        box(root, kScreenW - 10 - w, y, w, 16, t.accent, kNone, 8);
        text_mid(root, kScreenW - 10 - w, y, 16, label, t.accent_fg, t.small, w, LV_TEXT_ALIGN_CENTER);
    }

    // Single-line input, scrolled so the cursor stays visible.
    void draw_input(lv_obj_t* root, int x, int y, int h, int width, const lv_font_t* f) {
        const auto& t = theme();
        const int w = text_width(input_, f);
        lv_obj_t* clip = box(root, x, y, width, h, kNone);
        const int room = width - 9;
        const int shift = w > room ? room - w : 0;
        text_mid(clip, shift, 0, h, input_, view_ == View::Compact ? t.text : t.accent, f);
        const int ch = std::min(h - 4, line_height(f));
        box(clip, shift + w + 1, (h - ch) / 2, 7, ch, t.text);
    }

    bool terminal_key(const Key& key) {
        auto& o = ctx_.settings.uart_options;
        const int page = std::max(1, visible_rows_ - 1);
        switch (key.code) {
            case kKeyEsc:
                if (view_ == View::Console) {
                    view_ = View::Compact;
                } else {
                    close_link();
                    view_ = View::Setup;
                }
                return true;
            case kKeyEnter:
                if (input_.empty() && scroll_back_ > 0) {
                    scroll_back_ = 0;  // jump back to live
                } else {
                    send_input();
                }
                return true;
            case kKeyBackspace:
            case kKeyDelete:
                if (!input_.empty()) {
                    input_.pop_back();
                }
                return true;
            case kKeyUp:
                scroll_back_ = std::min(scroll_back_ + 1, std::max(0, total_lines_ - visible_rows_));
                return true;
            case kKeyDown:
                scroll_back_ = std::max(0, scroll_back_ - 1);
                return true;
            case kKeyLeft:
            case kKeyBackTab:
                scroll_back_ = std::min(scroll_back_ + page, std::max(0, total_lines_ - visible_rows_));
                return true;
            case kKeyRight:
            case kKeyTab:
                scroll_back_ = std::max(0, scroll_back_ - page);
                return true;
            case kKeyHome:
                scroll_back_ = std::max(0, total_lines_ - visible_rows_);
                return true;
            case kKeyEnd:
                scroll_back_ = 0;
                return true;
            case kCtrlF:
                view_ = view_ == View::Console ? View::Compact : View::Console;
                return true;
            case kCtrlD:
                o.timestamps = !o.timestamps;
                ctx_.save();
                return true;
            case kCtrlX:
                o.hex_view = !o.hex_view;
                ctx_.save();
                return true;
            case kCtrlA:
                ctx_.settings.text_size = (ctx_.settings.text_size + 1) % 3;
                ctx_.save();
                return true;
            case kCtrlE:
                o.eol = static_cast<core::LineEnding>((static_cast<int>(o.eol) + 1) % 4);
                session_.set_line_ending(o.eol);
                ctx_.save();
                return true;
            case kCtrlL:
                log_.clear();
                scroll_back_ = 0;
                last_total_ = 0;
                return true;
            default:
                break;
        }
        if (key.is_char() && input_.size() < 200) {
            input_ += key.ch();
            return true;
        }
        return false;
    }

    void send_input() {
        auto& o = ctx_.settings.uart_options;
        if (!input_.empty() && input_[0] == '/') {
            command(input_);
            input_.clear();
            return;
        }
        std::vector<uint8_t> data;
        if (o.hex_send) {
            std::string error;
            if (!parse_hex_bytes(input_, data, error)) {
                toast(error, Tone::Error);
                return;
            }
        } else {
            data.assign(input_.begin(), input_.end());
            core::append_line_ending(data, o.eol);
        }
        std::string error;
        if (!session_.send(std::move(data), error)) {
            toast("TX: " + error, Tone::Error);
            return;
        }
        input_.clear();
        scroll_back_ = 0;
    }

    void command(const std::string& line) {
        auto& o = ctx_.settings.uart_options;
        if (line == "/hex") {
            o.hex_view = true;
        } else if (line == "/ascii") {
            o.hex_view = false;
        } else if (line == "/clear" || line == "/clr") {
            log_.clear();
            last_total_ = 0;
        } else if (line == "/time") {
            o.timestamps = !o.timestamps;
        } else if (line == "/echo") {
            o.echo = !o.echo;
        } else if (line == "/full") {
            view_ = view_ == View::Console ? View::Compact : View::Console;
        } else if (line == "/send hex" || line == "/hexsend") {
            o.hex_send = !o.hex_send;
        } else if (line.rfind("/eol", 0) == 0) {
            const std::string v = line.size() > 5 ? line.substr(5) : "";
            if (v == "none") o.eol = core::LineEnding::None;
            else if (v == "cr") o.eol = core::LineEnding::Cr;
            else if (v == "lf") o.eol = core::LineEnding::Lf;
            else o.eol = core::LineEnding::CrLf;
            session_.set_line_ending(o.eol);
        } else if (line.rfind("/baud ", 0) == 0) {
            const uint32_t baud = parse_number(line.substr(6), 0);
            if (baud >= 50) {
                ctx_.settings.uart.baud = baud;
                const View keep = view_;
                open_terminal();
                view_ = keep;
            }
        } else {
            add_info("keys: ↑↓ line  ‹ › page  ^F full  ^D time  ^X hex  ^A size  ^E eol  ^L clear  ^O ssh");
            add_info("cmds: /hex /ascii /clear /time /echo /full /hexsend /eol cr|lf|crlf|none /baud N");
            return;
        }
        ctx_.save();
        add_info("ok " + line);
    }

    static constexpr size_t kMaxEntries = 2000;

    View view_{View::Setup};
    int focus_{0};
    int scroll_{0};
    std::string status_;
    core::UartSession& session_{core::UartSession::instance()};
    int attached_{0};
    std::deque<LogEntry> log_;
    std::vector<uint8_t> pending_;
    uint64_t last_rx_{0};
    uint64_t last_tx_{0};
    bool lamps_lit_{false};
    int last_total_{0};
    int visible_rows_{6};
    int total_lines_{0};
    uint64_t opened_at_{0};
    size_t rx_bytes_{0};
    size_t tx_bytes_{0};
    int scroll_back_{0};
    bool dirty_log_{false};
    std::string input_;
};

} // namespace

std::unique_ptr<Screen> make_uart_screen(AppContext& ctx) {
    return std::make_unique<UartScreen>(ctx);
}

} // namespace ui
