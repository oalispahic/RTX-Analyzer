/*
 * RTX Analyzer - SPI: setup and full-duplex transfer.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "live_hub.h"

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

    std::string title() const override {
        return ctx_.settings.spi.port == hw::SpiPort::Soft ? "Soft SPI" : "SPI0";
    }
    std::string subtitle() const override {
        const auto& c = ctx_.settings.spi;
        if (c.port == hw::SpiPort::Soft) {
            return "CS " + hw::gpio_name(c.cs_gpio) + " · max 100 kHz";
        }
        const std::string dev = c.device.rfind("/dev/", 0) == 0 ? c.device.substr(5) : c.device;
        return dev + (c.device.find(".1") != std::string::npos ? " · CS pin 13" : " · CE0");
    }
    uint32_t pad_color(int number) const override {
        const auto& c = ctx_.settings.spi;
        if (c.port == hw::SpiPort::Soft) {
            const int g = hw::ext_header()[static_cast<size_t>(number - 1)].gpio;
            if (g >= 0 && (g == c.sclk_gpio || g == c.mosi_gpio || g == c.miso_gpio || g == c.cs_gpio)) {
                return theme().accent;
            }
            return usage_color(number);
        }
        return pads_with(number, {7, 9, 11, 13});
    }
    PinMapMode pin_map_mode() const override { return PinMapMode::Spi; }

    void build(lv_obj_t* root) override {
        const auto& t = theme();
        auto list = fields();
        focus_ = std::clamp(focus_, 0, static_cast<int>(list.size()) - 1);
        constexpr int kVisible = 2;
        scroll_ = clamp_scroll(focus_, scroll_, kVisible, static_cast<int>(list.size()));
        draw_form(root, 8, kContentY + 1, 302, 72, kVisible, list, focus_, scroll_, 25);

        // DATA: TX box → RX box.
        const int y = kContentY + 51;
        form_label(root, 8, y, 22, "Data", false, 64);
        const std::string tx = ctx_.settings.spi_tx.empty() ? "--" : ctx_.settings.spi_tx;
        const std::string rx = rx_.empty() ? "-- -- -- --" : rx_;
        const int half = 104;
        box(root, 80, y, half, 22, t.field, kNone, 5);
        text_mid(root, 86, y, 22, "TX", t.dim, t.mono);
        text_dots(root, 86 + text_width("TX ", t.mono), y + (22 - line_height(t.mono)) / 2, tx, t.text, t.mono,
                  half - 12 - text_width("TX ", t.mono));
        text_mid(root, 80 + half, y, 22, "→", t.dim, t.value, 24, LV_TEXT_ALIGN_CENTER);
        box(root, 208, y, half, 22, t.field, kNone, 5);
        text_mid(root, 214, y, 22, "RX", t.dim, t.mono);
        text_dots(root, 214 + text_width("RX ", t.mono), y + (22 - line_height(t.mono)) / 2, rx,
                  rx_.empty() ? t.muted : t.accent, t.mono, half - 12 - text_width("RX ", t.mono));

        // Status and the Transfer button.
        const int by = kContentY + 77;
        const int bw = text_width("Transfer", t.strong) + 26;
        std::string note = status_;
        if (note.empty()) {
            note = ctx_.settings.spi_tx.rfind("9F", 0) == 0 ? "Sample: read flash ID" : "T edits the TX bytes";
        }
        text_dots(root, 8, by + (24 - line_height(t.value)) / 2, note, status_err_ ? t.error : t.soft, t.value,
                  300 - bw);
        button(root, kScreenW - 8 - bw, by, bw, 24, "Transfer", ButtonKind::Primary);
    }

    std::vector<Hint> hints() const override {
        return {{"0–3", "Mode"}, {"‹ ›", "Change"}, {"↵", "Transfer", true}, {"T", "TX"}, {"Esc", "Home"}};
    }

    bool on_key(const Key& key) override {
        auto list = fields();
        const int count = static_cast<int>(list.size());
        if (key.code >= '0' && key.code <= '3') {
            ctx_.settings.spi.mode = static_cast<int>(key.code - '0');
            changed();
            return true;
        }
        if (key.code == ' ' || key.code == kKeyEnter) {
            auto& f = list[static_cast<size_t>(focus_)];
            if (key.code == kKeyEnter && f.activate && !f.change) {
                f.activate();
            } else {
                transfer();
            }
            return true;
        }
        if (key.is('e') && list[static_cast<size_t>(focus_)].activate) {
            list[static_cast<size_t>(focus_)].activate();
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
        port.options = {"Kernel", "Soft"};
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
            csp.options = {"Low", "High"};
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
        mode.note = "CPOL " + std::to_string((c.mode >> 1) & 1) + " · CPHA " + std::to_string(c.mode & 1);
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
        // Mode and clock first, as on the design; the bus setup follows.
        std::stable_partition(list.begin(), list.end(),
                              [](const Field& f) { return f.label == "Mode" || f.label == "Clock"; });
        return list;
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
        live::Hub::instance().line(live::Channel::Spi, "TX " + hex_bytes(tx, 4096) + "  RX " + hex_bytes(rx, 4096));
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
