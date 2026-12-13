/*
 * RTX Analyzer - SPI: setup and full-duplex transfer.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "board.h"
#include "spi.h"

#include <algorithm>

namespace ui {
namespace {

class SpiScreen final : public Screen {
public:
    using Screen::Screen;
    ~SpiScreen() override { close_bus(); }

    const char* tab_name() const override { return "SPI"; }

    void on_leave() override { close_bus(); }

    void build(lv_obj_t* root) override {
        const auto& t = theme();
        const auto& c = ctx_.settings.spi;
        const bool soft = c.port == hw::SpiPort::Soft;
        const int clk = soft ? c.sclk_gpio : hw::kSpiSclkGpio;
        const int mosi = soft ? c.mosi_gpio : hw::kSpiMosiGpio;
        const int miso = soft ? c.miso_gpio : hw::kSpiMisoGpio;
        const int cs = soft ? c.cs_gpio : (c.device.find(".0") != std::string::npos ? 8 : hw::kSpiCe1Gpio);
        draw_pin_strip(root, [&](int number) {
            const auto& pin = hw::ext_header()[static_cast<size_t>(number - 1)];
            if (pin.gpio == clk || pin.gpio == mosi || pin.gpio == miso || pin.gpio == cs) {
                return highlight_style();
            }
            return usage_style(number);
        });
        text(root, 289, 17, "no", t.muted, t.small);
        text(root, 289, 27, "GRV", t.muted, t.small);

        auto list = fields();
        focus_ = std::clamp(focus_, 0, static_cast<int>(list.size()) - 1);
        constexpr int kVisible = 5;
        scroll_ = clamp_scroll(focus_, scroll_, kVisible, static_cast<int>(list.size()));
        draw_form(root, 6, 42, 204, 50, kVisible, list, focus_, scroll_, 15);

        // Timing preview for the selected mode.
        draw_timing(root, 214, 42);

        const int y = 122;
        box(root, 6, y, 308, 32, t.code_bg, kNone, 2);
        text(root, 10, y + 2, "TX", t.accent, t.small);
        text(root, 28, y + 2, ctx_.settings.spi_tx.empty() ? "(set TX bytes)" : ctx_.settings.spi_tx, t.text, t.small, 282);
        text(root, 10, y + 12, "RX", t.out, t.small);
        text(root, 28, y + 12, rx_.empty() ? "--" : rx_, t.out, t.small, 282);
        text(root, 10, y + 22, status_.empty() ? (soft ? "soft SPI: any free pins, up to ~100 kHz" : "kernel SPI0 "
                                                                                                         "(dtparam=spi=on)")
                                               : status_,
             status_err_ ? t.warn : t.muted, t.small, 300);
    }

    std::vector<Hint> hints() const override {
        return {{LV_SYMBOL_UP LV_SYMBOL_DOWN, "row"},
                {LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, "change"},
                {"0-3", "mode"},
                {"T", "edit TX"},
                {"Spc", "xfer", true},
                {"Esc", "home"}};
    }

    bool on_key(const Key& key) override {
        auto list = fields();
        const int count = static_cast<int>(list.size());
        if (key.code >= '0' && key.code <= '3') {
            ctx_.settings.spi.mode = static_cast<int>(key.code - '0');
            changed();
            return true;
        }
        if (key.code == ' ') {
            transfer();
            return true;
        }
        if (key.is('t')) {
            edit_tx();
            return true;
        }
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
                if (f.activate) {
                    f.activate();
                } else {
                    transfer();
                }
                return true;
            }
            default:
                return false;
        }
    }

private:
    std::vector<Field> fields() {
        auto& c = ctx_.settings.spi;
        std::vector<Field> list;
        Field port{"Bus"};
        port.options = {"KERNEL", "SOFT"};
        port.selected = static_cast<int>(c.port);
        port.change = [this, &c](int) {
            c.port = c.port == hw::SpiPort::Header ? hw::SpiPort::Soft : hw::SpiPort::Header;
            if (c.port == hw::SpiPort::Soft && c.speed_hz > 100000) {
                c.speed_hz = 100000;
            }
            changed();
        };
        list.push_back(port);

        if (c.port == hw::SpiPort::Soft) {
            auto pin_field = [&](const char* label, int& gpio) {
                Field f{label, hw::gpio_with_pin(gpio)};
                f.change = [this, &gpio](int d) {
                    gpio = hw::cycle_gpio(gpio, d);
                    changed();
                };
                list.push_back(f);
            };
            pin_field("SCLK", c.sclk_gpio);
            pin_field("MOSI", c.mosi_gpio);
            pin_field("MISO", c.miso_gpio);
            pin_field("CS", c.cs_gpio);
            Field csp{"CS act"};
            csp.options = {"LOW", "HIGH"};
            csp.selected = c.cs_active_high ? 1 : 0;
            csp.change = [this, &c](int) {
                c.cs_active_high = !c.cs_active_high;
                changed();
            };
            list.push_back(csp);
        } else {
            auto devices = hw::list_spi_devices();
            if (devices.empty()) {
                devices = {"/dev/spidev0.0", "/dev/spidev0.1"};
            }
            Field dev{"Device", c.device.substr(5)};
            dev.note = c.device.find(".1") != std::string::npos ? "CE1 pin 13" : "CE0 (not on hdr)";
            dev.change = [this, &c, devices](int d) {
                auto it = std::find(devices.begin(), devices.end(), c.device);
                int i = it == devices.end() ? 0 : static_cast<int>(it - devices.begin()) + d;
                const int n = static_cast<int>(devices.size());
                c.device = devices[static_cast<size_t>((i % n + n) % n)];
                changed();
            };
            list.push_back(dev);
        }

        Field mode{"Mode"};
        mode.options = {"0", "1", "2", "3"};
        mode.selected = c.mode;
        mode.change = [this, &c](int d) {
            c.mode = (c.mode + d + 4) % 4;
            changed();
        };
        list.push_back(mode);

        Field clock{"Clock", human_hz(c.speed_hz)};
        clock.change = [this, &c](int d) {
            c.speed_hz = cycle_preset(hw::spi_speeds(), c.speed_hz, d);
            if (c.port == hw::SpiPort::Soft) {
                c.speed_hz = std::min<uint32_t>(c.speed_hz, 100000);
            }
            changed();
        };
        clock.activate = [this, &c] {
            ctx_.shell->prompt("SPI clock", std::to_string(c.speed_hz), "Hz, or with k / M suffix",
                               [this, &c](const std::string& v) {
                                   const uint32_t hz = parse_number(v, 0);
                                   if (hz >= 1000) {
                                       c.speed_hz = hz;
                                       changed();
                                   }
                               });
        };
        list.push_back(clock);

        Field order{"Order"};
        order.options = {"MSB", "LSB"};
        order.selected = c.lsb_first ? 1 : 0;
        order.change = [this, &c](int) {
            c.lsb_first = !c.lsb_first;
            changed();
        };
        list.push_back(order);

        Field bits{"Bits", std::to_string(c.bits)};
        bits.change = [this, &c](int d) {
            c.bits = std::clamp(c.bits + d, 4, 8);
            changed();
        };
        list.push_back(bits);

        Field tx{"TX", ctx_.settings.spi_tx};
        tx.activate = [this] { edit_tx(); };
        list.push_back(tx);

        Field go{"", "Transfer " LV_SYMBOL_RIGHT};
        go.activate = [this] { transfer(); };
        list.push_back(go);
        return list;
    }

    void draw_timing(lv_obj_t* root, int x, int y) {
        const auto& t = theme();
        const int mode = ctx_.settings.spi.mode;
        const int cpol = (mode >> 1) & 1;
        const int cpha = mode & 1;
        box(root, x, y, 100, 76, kNone, t.border, 2);
        text(root, x + 4, y + 2, "CPOL " + std::to_string(cpol) + "  CPHA " + std::to_string(cpha), t.dim, t.small);
        const int bx = x + 6;
        const int lo = y + 30;
        const int hi = y + 18;
        std::vector<lv_point_precise_t> clk;
        const int idle = cpol ? hi : lo;
        const int act = cpol ? lo : hi;
        clk.push_back({bx, idle});
        clk.push_back({bx + 6, idle});
        for (int k = 0; k < 4; ++k) {
            const int sx = bx + 6 + 22 * k;
            clk.push_back({sx, act});
            clk.push_back({sx + 11, act});
            clk.push_back({sx + 11, idle});
            clk.push_back({sx + 22, idle});
        }
        polyline(root, clk, t.link, 1);
        const int bits[4] = {1, 0, 1, 1};
        const int dlo = y + 52;
        const int dhi = y + 40;
        std::vector<lv_point_precise_t> data;
        int level = cpha ? dlo : (bits[0] ? dhi : dlo);
        data.push_back({bx, level});
        for (int k = 0; k < 4; ++k) {
            const int edge = cpha ? bx + 6 + 22 * k : (k == 0 ? bx : bx + 17 + 22 * (k - 1));
            const int next = bits[k] ? dhi : dlo;
            data.push_back({edge, level});
            data.push_back({edge, next});
            level = next;
        }
        data.push_back({bx + 92, level});
        polyline(root, data, t.accent, 1);
        for (int k = 0; k < 4; ++k) {
            const int sx = cpha ? bx + 17 + 22 * k : bx + 6 + 22 * k;
            box(root, sx, y + 14, 1, 42, t.out);
        }
        text(root, x + 4, y + 58, "CLK", t.link, t.small);
        text(root, x + 28, y + 58, "MOSI", t.accent, t.small);
        text(root, x + 58, y + 58, "sample", t.out, t.small);
    }

    void edit_tx() {
        ctx_.shell->prompt("TX bytes (hex)", ctx_.settings.spi_tx, "9F 00 00 00 reads a flash JEDEC id",
                           [this](const std::string& v) {
                               std::vector<uint8_t> bytes;
                               std::string error;
                               if (!parse_hex_bytes(v, bytes, error)) {
                                   toast(error, Tone::Error);
                                   return;
                               }
                               ctx_.settings.spi_tx = hex_bytes(bytes, 256);
                               ctx_.save();
                           });
    }

    void changed() {
        close_bus();
        ctx_.save();
    }

    void close_bus() {
        if (bus_) {
            bus_->close();
            bus_.reset();
        }
    }

    void transfer() {
        std::vector<uint8_t> tx;
        std::string error;
        if (!parse_hex_bytes(ctx_.settings.spi_tx, tx, error) || tx.empty()) {
            status_ = tx.empty() ? "set TX bytes first (T)" : error;
            status_err_ = true;
            return;
        }
        if (!bus_) {
            bus_ = hw::make_spi_for(ctx_.settings.spi, ctx_.simulate);
            if (!bus_->open(ctx_.settings.spi, error)) {
                status_ = error;
                status_err_ = true;
                bus_.reset();
                return;
            }
        }
        std::vector<uint8_t> rx;
        if (!bus_->transfer(tx, rx, error)) {
            status_ = error;
            status_err_ = true;
            return;
        }
        rx_ = hex_bytes(rx, 64);
        ++transfers_;
        status_ = "#" + std::to_string(transfers_) + " " + std::to_string(tx.size()) + " bytes via " + bus_->describe();
        status_err_ = false;
        if (tx[0] == 0x9F && rx.size() >= 4) {
            status_ += "  JEDEC " + hex_bytes({rx[1], rx[2], rx[3]});
        }
    }

    std::unique_ptr<hw::SpiBus> bus_;
    int focus_{0};
    int scroll_{0};
    std::string rx_;
    std::string status_;
    bool status_err_{false};
    int transfers_{0};
};

} // namespace

std::unique_ptr<Screen> make_spi_screen(AppContext& ctx) {
    return std::make_unique<SpiScreen>(ctx);
}

} // namespace ui
