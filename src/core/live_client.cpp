/*
 * RTX Analyzer - terminal client of the live stream.
 *
 * SPDX-License-Identifier: MIT
 */

#include "live_client.h"

#include "live_hub.h"

#include <cstdio>

#if defined(_WIN32)

namespace live {
int run_attach(int, char**) {
    std::fprintf(stderr, "attach is not available on Windows\n");
    return 1;
}
} // namespace live

#else

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <poll.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <termios.h>
#include <unistd.h>
#include <vector>

namespace live {
namespace {

const char* const kUsage =
    "Usage: rtx [options] [uart|i2c|spi|gpio|script ...]\n"
    "       (short for rtx_analyzer attach)\n"
    "\n"
    "Follows the RTX Analyzer app running on this device. Turn on \"Open to SSH\"\n"
    "there first (Ctrl+O, or Settings). Naming streams shows only those.\n"
    "Lines you type go to the open UART, with the line ending set on the device.\n"
    "\n"
    "  -x, --hex          show UART data as a hex dump\n"
    "  -r, --raw          plain serial console: bytes go through untouched both ways\n"
    "                     (Ctrl+] quits)\n"
    "  -l, --log FILE     also append the output to FILE\n"
    "  -T, --no-time      no timestamps\n"
    "  -n, --no-input     only watch, never send\n"
    "      --no-history   skip what was received before attaching\n"
    "      --once         exit when the app closes instead of waiting for it\n"
    "  -h, --help         this text\n"
    "\n"
    "While attached: /send AA 55  hex bytes   /hex  /time  toggle views\n"
    "                /quit or Ctrl+C          //x   sends \"/x\"\n";

volatile std::sig_atomic_t g_quit = 0;

void on_signal(int) {
    g_quit = 1;
}

uint64_t steady_ms() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
}

bool write_all(int fd, const std::string& data) {
    size_t at = 0;
    while (at < data.size()) {
        const auto wrote = ::write(fd, data.data() + at, data.size() - at);
        if (wrote > 0) {
            at += static_cast<size_t>(wrote);
        } else if (wrote < 0 && errno == EAGAIN) {
            pollfd pfd{fd, POLLOUT, 0};
            ::poll(&pfd, 1, 100);
        } else if (!(wrote < 0 && errno == EINTR)) {
            return false;
        }
        if (g_quit) {
            return false;
        }
    }
    return true;
}

// Length of the printable UTF-8 character at text[at], 0 when it is not one.
size_t utf8_length(const std::string& text, size_t at) {
    const auto lead = static_cast<unsigned char>(text[at]);
    size_t length = 0;
    uint32_t code = 0;
    if (lead >= 0xC2 && lead <= 0xDF) {
        length = 2;
        code = lead & 0x1F;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        length = 3;
        code = lead & 0x0F;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        length = 4;
        code = lead & 0x07;
    } else {
        return 0;
    }
    if (at + length > text.size()) {
        return 0;
    }
    for (size_t i = 1; i < length; ++i) {
        const auto next = static_cast<unsigned char>(text[at + i]);
        if ((next & 0xC0) != 0x80) {
            return 0;
        }
        code = (code << 6) | (next & 0x3F);
    }
    const bool overlong = (length == 3 && code < 0x800) || (length == 4 && code < 0x10000);
    const bool surrogate = code >= 0xD800 && code <= 0xDFFF;
    return code < 0xA0 || overlong || surrogate || code > 0x10FFFF ? 0 : length;
}

// Text that is safe to print: firmware colours survive (when `color`), any
// other control byte is shown as \xNN so noise cannot upset the terminal.
std::string printable(const std::string& text, bool color) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        const auto byte = static_cast<unsigned char>(c);
        if (c == '\t' || (byte >= 32 && byte < 127)) {
            out += c;
            continue;
        }
        if (c == '\x1b' && i + 1 < text.size() && text[i + 1] == '[') {
            size_t end = i + 2;
            while (end < text.size() && (std::isdigit(static_cast<unsigned char>(text[end])) || text[end] == ';')) {
                ++end;
            }
            if (end < text.size() && text[end] == 'm') {
                if (color) {
                    out.append(text, i, end - i + 1);
                }
                i = end;
                continue;
            }
        }
        if (const size_t length = utf8_length(text, i)) {
            out.append(text, i, length);
            i += length - 1;
            continue;
        }
        char hex[8];
        std::snprintf(hex, sizeof(hex), "\\x%02X", byte);
        out += hex;
    }
    return out;
}

bool parse_hex(const std::string& text, std::string& out) {
    std::string digits;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '0' && i + 1 < text.size() && (text[i + 1] == 'x' || text[i + 1] == 'X')) {
            ++i;
        } else if (std::isxdigit(static_cast<unsigned char>(text[i]))) {
            digits += text[i];
        } else if (text[i] != ' ' && text[i] != ',') {
            return false;
        }
    }
    if (digits.empty() || digits.size() % 2) {
        return false;
    }
    for (size_t i = 0; i < digits.size(); i += 2) {
        out += static_cast<char>(std::strtoul(digits.substr(i, 2).c_str(), nullptr, 16));
    }
    return true;
}

struct Options {
    bool hex{false};
    bool raw{false};
    bool time{true};
    bool input{true};
    bool history{true};
    bool once{false};
    std::string log;
    bool show[kChannelCount]{true, true, true, true, true, true};
};

class Client {
public:
    explicit Client(const Options& options) : o_(options) {}
    ~Client() {
        restore_terminal();
        if (log_) {
            std::fclose(log_);
        }
        disconnect();
    }

    int run() {
        out_tty_ = isatty(STDOUT_FILENO) != 0;
        const bool in_tty = isatty(STDIN_FILENO) != 0;
        if (in_tty && tcgetpgrp(STDIN_FILENO) != getpgrp()) {
            o_.input = false;  // started in the background with &
        }
        color_ = out_tty_ && !std::getenv("NO_COLOR");
        if (!o_.log.empty()) {
            log_ = std::fopen(o_.log.c_str(), "ab");
            if (!log_) {
                std::fprintf(stderr, "%s: %s\n", o_.log.c_str(), std::strerror(errno));
                return 1;
            }
        }
        struct sigaction action {};
        action.sa_handler = on_signal;
        for (int sig : {SIGINT, SIGTERM, SIGHUP}) {
            sigaction(sig, &action, nullptr);
        }
        std::signal(SIGPIPE, SIG_IGN);

        // The prompt needs a terminal both ways; raw mode only on the input.
        edit_ = !o_.raw && o_.input && in_tty && out_tty_;
        if (edit_ || (o_.raw && o_.input && in_tty)) {
            setup_terminal();
        }
        stdin_open_ = o_.input;

        bool told_waiting = false;
        while (!g_quit) {
            if (fd_ < 0) {
                std::string why;
                if (!connect_app(why)) {
                    if (o_.once) {
                        status(why);
                        finish();
                        return 1;
                    }
                    if (!told_waiting) {
                        status(why);
                        status("waiting for it, Ctrl+C to stop");
                        told_waiting = true;
                    }
                }
            }
            if (fd_ >= 0) {
                told_waiting = false;
            }
            if (!step()) {
                break;
            }
            if (fd_ < 0 && o_.once) {
                break;
            }
        }
        flush_partial();
        finish();
        return 0;
    }

private:
    // ------------------------------------------------------------- terminal
    void setup_terminal() {
        if (tcgetattr(STDIN_FILENO, &saved_) < 0) {
            edit_ = false;
            return;
        }
        termios t = saved_;
        if (o_.raw) {
            cfmakeraw(&t);
            t.c_oflag = saved_.c_oflag;  // keep our own messages readable
        } else {
            t.c_lflag &= ~static_cast<tcflag_t>(ICANON | ECHO | IEXTEN);  // Ctrl+C still quits
            t.c_iflag &= ~static_cast<tcflag_t>(IXON);
        }
        t.c_cc[VMIN] = 1;
        t.c_cc[VTIME] = 0;
        changed_ = tcsetattr(STDIN_FILENO, TCSANOW, &t) == 0;
    }

    void restore_terminal() {
        if (changed_) {
            tcsetattr(STDIN_FILENO, TCSANOW, &saved_);
            changed_ = false;
        }
    }

    void finish() {
        if (edit_) {
            write_all(STDOUT_FILENO, color_ ? "\r\x1b[K\x1b[0m" : "\r\x1b[K");
        } else if (o_.raw && out_tty_) {
            write_all(STDOUT_FILENO, "\r\n");
        }
    }

    std::string prompt() const {
        winsize size{};
        size_t width = 80;
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 0) {
            width = size.ws_col;
        }
        const size_t room = width > 6 ? width - 4 : 2;
        // Show the end of a long line; count characters, not bytes.
        size_t from = input_.size();
        size_t shown = 0;
        while (from > 0 && shown < room) {
            --from;
            while (from > 0 && (static_cast<unsigned char>(input_[from]) & 0xC0) == 0x80) {
                --from;
            }
            ++shown;
        }
        return std::string("\r\x1b[K") + (color_ ? "\x1b[33m> \x1b[0m" : "> ") + input_.substr(from);
    }

    // Prints finished lines above the prompt.
    void emit(const std::string& screen, const std::string& plain) {
        pending_screen_ += screen;
        if (log_) {
            std::fwrite(plain.data(), 1, plain.size(), log_);
            std::fflush(log_);
        }
    }

    bool paint() {
        if (pending_screen_.empty() && !repaint_) {
            return true;
        }
        std::string out;
        if (edit_) {
            out = "\r\x1b[K" + pending_screen_ + prompt();
        } else {
            out = pending_screen_;
        }
        pending_screen_.clear();
        repaint_ = false;
        return write_all(STDOUT_FILENO, out);
    }

    // Client messages: on stderr when the output is raw or goes to a file.
    void status(const std::string& text) {
        const std::string safe = printable(text, false);
        if (o_.raw || !out_tty_) {
            write_all(STDERR_FILENO, "# " + safe + (changed_ ? "\r\n" : "\n"));
            return;
        }
        pending_screen_ += color_ ? "\x1b[2m# " + safe + "\x1b[0m\n" : "# " + safe + "\n";
        paint();
    }

    std::string stamp(uint64_t time_ms) const {
        if (!o_.time) {
            return "";
        }
        const auto seconds = static_cast<std::time_t>(time_ms / 1000);
        std::tm tm{};
        localtime_r(&seconds, &tm);
        char text[24];
        std::snprintf(text, sizeof(text), "%02d:%02d:%02d.%03d ", tm.tm_hour, tm.tm_min, tm.tm_sec,
                      static_cast<int>(time_ms % 1000));
        return text;
    }

    void print_line(uint64_t time_ms, const std::string& tag, const std::string& text, const char* tint) {
        const std::string time = stamp(time_ms);
        const std::string plain = time + tag + printable(text, false) + "\n";
        if (!color_) {
            emit(plain, plain);
            return;
        }
        emit("\x1b[2m" + time + "\x1b[0m" + (tag.empty() ? "" : "\x1b[36m" + tag + "\x1b[0m") + tint +
                 printable(text, true) + "\x1b[0m\n",
             plain);
    }

    // ----------------------------------------------------------------- UART
    static const char* tint_for(const std::string& text) {
        auto has = [&](const char* word) { return text.find(word) != std::string::npos; };
        if (has("ERR") || has("FAIL") || has("panic")) {
            return "\x1b[31m";
        }
        return has("WARN") ? "\x1b[33m" : "";
    }

    void hex_dump(uint64_t time_ms, const std::string& tag, const std::string& data, const char* tint) {
        for (size_t at = 0; at < data.size(); at += 16) {
            const std::string row = data.substr(at, 16);
            std::string text;
            for (size_t i = 0; i < 16; ++i) {
                char hex[8] = "   ";
                if (i < row.size()) {
                    std::snprintf(hex, sizeof(hex), "%02X ", static_cast<unsigned char>(row[i]));
                }
                text += hex;
                if (i == 7) {
                    text += ' ';
                }
            }
            text += '|';
            for (char c : row) {
                text += c >= 32 && c < 127 ? c : '.';
            }
            print_line(time_ms, tag, text + '|', tint);
        }
    }

    void receive(uint64_t time_ms, const std::string& data) {
        for (char c : data) {
            if (partial_.empty()) {
                partial_time_ = time_ms;
            }
            if (c == '\n' && !o_.hex) {
                std::string text = partial_;
                partial_.clear();
                while (!text.empty() && text.back() == '\r') {
                    text.pop_back();
                }
                if (!text.empty() || !split_) {
                    print_line(partial_time_, "", text, tint_for(text));
                }
                split_ = false;  // else: the line was already shown when it paused
                continue;
            }
            partial_ += c;
            if (partial_.size() >= (o_.hex ? 16U : 4096U)) {
                flush_partial();
            }
        }
        partial_at_ = steady_ms();
    }

    // Shows an unfinished line, such as a prompt, after a short silence.
    void flush_partial() {
        if (partial_.empty()) {
            return;
        }
        std::string text;
        text.swap(partial_);
        if (o_.hex) {
            hex_dump(partial_time_, "", text, "");
            return;
        }
        if (text.find_first_not_of('\r') == std::string::npos) {
            return;
        }
        while (text.back() == '\r') {
            text.pop_back();
        }
        print_line(partial_time_, "", text, tint_for(text));
        split_ = true;
    }

    // ----------------------------------------------------------- connection
    bool connect_app(std::string& why) {
        const std::string path = socket_path();
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        if (path.size() >= sizeof(address.sun_path)) {
            why = path + ": path too long";
            return false;
        }
        std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
        fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd_ < 0 || ::connect(fd_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) < 0) {
            why = errno == EACCES ? "no permission for " + path + ": sudo usermod -aG dialout $USER, then log in again"
                                  : "RTX Analyzer is not sharing: open it and press Ctrl+O";
            disconnect();
            return false;
        }
        fcntl(fd_, F_SETFL, fcntl(fd_, F_GETFL) | O_NONBLOCK);
        in_.clear();
        live_ = false;
        return true;
    }

    void disconnect() {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

    bool send_frame(FrameType type, const std::string& data) {
        if (fd_ < 0) {
            status("not sent: not connected");
            return false;
        }
        for (size_t at = 0; at < data.size() || at == 0; at += kMaxPayload) {
            const size_t size = std::min<size_t>(data.size() - at, kMaxPayload);
            if (!write_all(fd_, make_frame(type, Channel::Uart, 0, 0, data.data() + at, size))) {
                return false;
            }
        }
        return true;
    }

    void handle(const FrameHeader& header, const std::string& payload) {
        const auto type = static_cast<FrameType>(header.type);
        const auto channel = static_cast<Channel>(header.channel);
        if (type == FrameType::Hello) {
            if (payload != instance_) {
                instance_ = payload;
                last_seq_ = 0;  // the app was restarted
            }
            return;
        }
        if (type == FrameType::Live) {
            live_ = true;
            flush_partial();
            status(payload.empty() ? "attached, no port open yet" : "attached: " + payload);
            if (edit_ && !welcomed_) {
                status("type to send, /quit or Ctrl+C to leave, rtx --help for more");
            } else if (o_.raw && changed_ && !welcomed_) {
                status("raw console, Ctrl+] to leave");
            }
            welcomed_ = true;
            return;
        }
        if (header.seq) {
            if (header.seq <= last_seq_) {
                return;  // seen before a reconnect
            }
            last_seq_ = header.seq;
        }
        if (header.channel >= kChannelCount || (!live_ && !o_.history)) {
            return;
        }
        if (type == FrameType::Notice) {
            status(payload);
            return;
        }
        if (!o_.show[header.channel]) {
            return;
        }
        if (o_.raw) {
            if (type == FrameType::Rx) {
                emit(payload, payload);
            } else if (type == FrameType::State && live_) {
                status("uart " + payload);
            }
            return;
        }
        if (type == FrameType::Rx) {
            receive(header.time_ms, payload);
            return;
        }
        if (channel == Channel::Uart) {
            flush_partial();
        }
        const std::string tag = "[" + std::string(channel_name(channel)) + "] ";
        if (type == FrameType::Tx) {
            std::string text = payload;
            if (o_.hex) {
                hex_dump(header.time_ms, "> ", text, "\x1b[33m");
                return;
            }
            while (!text.empty() && (text.back() == '\r' || text.back() == '\n')) {
                text.pop_back();
            }
            print_line(header.time_ms, "> ", text, "\x1b[33m");
        } else if (type == FrameType::State) {
            print_line(header.time_ms, tag, payload, "\x1b[2m");
        } else if (type == FrameType::Line) {
            print_line(header.time_ms, tag, payload, tint_for(payload));
        }
    }

    // One poll round. Returns false to quit.
    bool step() {
        pollfd fds[2] = {{fd_, POLLIN, 0}, {stdin_open_ ? STDIN_FILENO : -1, POLLIN, 0}};
        // Piped input waits until someone is there to take it.
        if (fd_ < 0 && !edit_ && !(o_.raw && changed_)) {
            fds[1].fd = -1;
        }
        const int timeout = fd_ < 0 ? 500 : (partial_.empty() ? 1000 : 50);
        if (::poll(fds, 2, timeout) < 0) {
            return errno == EINTR;
        }
        if (fd_ >= 0 && fds[0].revents) {
            char buffer[65536];
            const auto got = ::recv(fd_, buffer, sizeof(buffer), 0);
            if (got > 0) {
                in_.append(buffer, static_cast<size_t>(got));
                size_t at = 0;
                FrameHeader header;
                std::string payload;
                int result;
                while ((result = take_frame(in_, at, header, payload)) > 0) {
                    handle(header, payload);
                }
                in_.erase(0, at);
                if (result < 0) {
                    status("unexpected data from the app");
                    disconnect();
                }
            } else if (got == 0 || (errno != EAGAIN && errno != EINTR)) {
                flush_partial();
                status("the app closed or stopped sharing");
                disconnect();
            }
        }
        if (!partial_.empty() && steady_ms() - partial_at_ > 150) {
            flush_partial();
        }
        if (fds[1].fd >= 0 && fds[1].revents && !read_input()) {
            return false;
        }
        return paint();
    }

    // ---------------------------------------------------------------- input
    bool read_input() {
        char buffer[4096];
        const auto got = ::read(STDIN_FILENO, buffer, sizeof(buffer));
        if (got < 0) {
            return errno == EINTR || errno == EAGAIN;
        }
        if (got == 0) {
            stdin_open_ = false;  // end of a pipe: keep showing output
            if (!input_.empty()) {
                submit();
            }
            return true;
        }
        std::string data(buffer, static_cast<size_t>(got));
        if (o_.raw) {
            const size_t quit = changed_ ? data.find('\x1d') : std::string::npos;
            if (quit != std::string::npos) {
                data.resize(quit);
            }
            if (!data.empty()) {
                send_frame(FrameType::Send, data);
            }
            return quit == std::string::npos;
        }
        for (char c : data) {
            if (!(edit_ ? edit_key(c) : pipe_char(c))) {
                return false;
            }
        }
        repaint_ = edit_;
        return true;
    }

    bool pipe_char(char c) {
        if (c == '\n') {
            return submit();
        }
        if (c != '\r') {
            input_ += c;
        }
        return true;
    }

    bool edit_key(char c) {
        if (escape_ == 1) {
            escape_ = c == '[' || c == 'O' ? 2 : 0;
            return true;
        }
        if (escape_ == 2) {
            if (c >= '@' && c <= '~') {
                escape_ = 0;
                if (c == 'A') recall(-1);
                if (c == 'B') recall(1);
            }
            return true;
        }
        switch (c) {
            case '\x1b':
                escape_ = 1;
                return true;
            case '\r':
            case '\n':
                return submit();
            case '\x7f':
            case '\b':
                while (!input_.empty() && (static_cast<unsigned char>(input_.back()) & 0xC0) == 0x80) {
                    input_.pop_back();
                }
                if (!input_.empty()) {
                    input_.pop_back();
                }
                return true;
            case '\x04':
                return !input_.empty();  // Ctrl+D
            case '\x15':
                input_.clear();  // Ctrl+U
                return true;
            case '\x0c':
                pending_screen_ += "\x1b[H\x1b[2J";  // Ctrl+L
                return true;
            default:
                if (static_cast<unsigned char>(c) >= 32) {
                    input_ += c;
                }
                return true;
        }
    }

    void recall(int step) {
        const int count = static_cast<int>(past_.size());
        past_at_ = std::clamp(past_at_ + step, 0, count);
        input_ = past_at_ < count ? past_[static_cast<size_t>(past_at_)] : "";
    }

    // Sends or runs the typed line. Returns false to quit.
    bool submit() {
        std::string line;
        line.swap(input_);
        if (edit_ && !line.empty() && (past_.empty() || past_.back() != line)) {
            past_.push_back(line);
        }
        past_at_ = static_cast<int>(past_.size());
        // Commands are for people; piped data is sent as it is.
        if (!edit_ || line.empty() || line[0] != '/') {
            send_frame(FrameType::Line, line);
            return true;
        }
        if (line.compare(0, 2, "//") == 0) {
            send_frame(FrameType::Line, line.substr(1));
        } else if (line == "/quit" || line == "/q" || line == "/exit") {
            return false;
        } else if (line == "/hex") {
            flush_partial();
            o_.hex = !o_.hex;
            split_ = false;
            status(o_.hex ? "hex view" : "text view");
        } else if (line == "/time") {
            o_.time = !o_.time;
        } else if (line.rfind("/send ", 0) == 0) {
            std::string bytes;
            if (parse_hex(line.substr(6), bytes)) {
                send_frame(FrameType::Send, bytes);
            } else {
                status("not hex bytes, e.g. /send AA 55 0D");
            }
        } else {
            status("commands: /send AA 55   /hex   /time   /quit   (//text sends \"/text\")");
        }
        return true;
    }

    Options o_;
    int fd_{-1};
    std::string in_;
    std::string instance_;
    uint64_t last_seq_{0};
    bool live_{false};
    bool welcomed_{false};

    bool out_tty_{false};
    bool color_{false};
    bool edit_{false};
    bool changed_{false};
    termios saved_{};
    std::FILE* log_{nullptr};
    std::string pending_screen_;
    bool repaint_{false};

    std::string partial_;
    uint64_t partial_time_{0};
    uint64_t partial_at_{0};
    bool split_{false};  // the current line was shown before it ended

    bool stdin_open_{false};
    std::string input_;
    int escape_{0};
    std::vector<std::string> past_;
    int past_at_{0};
};

} // namespace

int run_attach(int argc, char** argv) {
    Options o;
    bool picked = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            std::fputs(kUsage, stdout);
            return 0;
        } else if (arg == "attach") {
            // "rtx attach" works too
        } else if (arg == "-x" || arg == "--hex") {
            o.hex = true;
        } else if (arg == "-r" || arg == "--raw") {
            o.raw = true;
        } else if (arg == "-T" || arg == "--no-time") {
            o.time = false;
        } else if (arg == "-n" || arg == "--no-input") {
            o.input = false;
        } else if (arg == "--no-history") {
            o.history = false;
        } else if (arg == "--once") {
            o.once = true;
        } else if ((arg == "-l" || arg == "--log") && i + 1 < argc) {
            o.log = argv[++i];
        } else {
            int found = -1;
            for (int c = 1; c < kChannelCount; ++c) {
                if (arg == channel_name(static_cast<Channel>(c))) {
                    found = c;
                }
            }
            if (found < 0) {
                std::fprintf(stderr, "attach: unknown or incomplete option \"%s\"\n\n%s", arg.c_str(), kUsage);
                return 2;
            }
            if (!picked) {
                std::fill(o.show + 1, o.show + kChannelCount, false);
                picked = true;
            }
            o.show[found] = true;
        }
    }
    if (o.raw) {
        std::fill(o.show, o.show + kChannelCount, false);
        o.show[static_cast<int>(Channel::Uart)] = true;
    }
    return Client(o).run();
}

} // namespace live

#endif
