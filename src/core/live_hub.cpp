/*
 * RTX Analyzer - live stream server.
 *
 * SPDX-License-Identifier: MIT
 */

#include "live_hub.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>

#if !defined(_WIN32)
#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <grp.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <pwd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#endif

namespace live {
namespace {

constexpr size_t kHistoryBytes = 256 * 1024;
constexpr size_t kClientBuffer = 4 * 1024 * 1024;  // a slow link may lag this far behind

uint64_t wall_ms() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::system_clock::now().time_since_epoch())
                                     .count());
}

} // namespace

std::string socket_path() {
    if (const char* path = std::getenv("RTX_SOCKET"); path && path[0] == '/') {
        return path;
    }
    if (const char* data = std::getenv("SPKG_DATA_DIR"); data && data[0] == '/') {
        return std::string(data) + "/live.sock";
    }
    return "/tmp/rtx-analyzer.sock";
}

Hub& Hub::instance() {
    static Hub hub;
    return hub;
}

Hub::~Hub() {
    stop();
}

void Hub::set_send_handler(SendHandler handler) {
    std::lock_guard<std::mutex> lock(mutex_);
    handler_ = std::move(handler);
}

void Hub::publish(FrameType type, Channel channel, const void* data, size_t size) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto frame =
            make_frame(type, channel, ++seq_, wall_ms(), data, std::min<size_t>(size, kMaxPayload));
        history_bytes_ += frame.size();
        history_.push_back(frame);
        while (history_bytes_ > kHistoryBytes) {
            history_bytes_ -= history_.front().size();
            history_.pop_front();
        }
        for (auto& client : clients_) {
            queue(*client, frame);
        }
        if (!clients_.empty()) {
            wake();  // under the lock: stop() closes the pipe under it too
        }
    }
}

void Hub::line(Channel channel, const std::string& text) {
    publish(FrameType::Line, channel, text.data(), text.size());
}

void Hub::state(Channel channel, const std::string& text) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& current = states_[channel];
        if (current == text) {
            return;
        }
        current = text;
    }
    const std::string message = text.empty() ? "closed" : "open " + text;
    publish(FrameType::State, channel, message.data(), message.size());
}

void Hub::queue(Client& client, const std::string& frame) {
    if (client.out.size() - client.sent > kClientBuffer) {
        client.dropped += frame.size() - sizeof(FrameHeader);
        return;
    }
    client.out += frame;
}

#if defined(_WIN32)

bool Hub::start(std::string& error) {
    error = "not available on Windows";
    return false;
}
void Hub::stop() {}
void Hub::loop() {}
void Hub::wake() {}
void Hub::accept_client() {}
void Hub::read_client(Client&) {}
void Hub::flush_client(Client&) {}
AttachInfo attach_info() {
    return {"", "rtx_analyzer attach", false, false};
}

#else

namespace {

void refresh_sandbox_script();

void set_flags(int fd) {
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);  // Python scripts must not inherit it
#ifdef SO_NOSIGPIPE
    int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
}

} // namespace

bool Hub::start(std::string& error) {
    if (running_) {
        return true;
    }
    path_ = socket_path();
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path_.size() >= sizeof(address.sun_path)) {
        error = "socket path too long";
        return false;
    }
    std::memcpy(address.sun_path, path_.c_str(), path_.size() + 1);
    const auto* generic = reinterpret_cast<const sockaddr*>(&address);

    // A socket file left by a crash refuses connections; a live one answers.
    struct stat info {};
    if (lstat(path_.c_str(), &info) == 0 && S_ISSOCK(info.st_mode)) {
        const int probe = ::socket(AF_UNIX, SOCK_STREAM, 0);
        const bool alive = probe >= 0 && ::connect(probe, generic, sizeof(address)) == 0;
        if (probe >= 0) {
            ::close(probe);
        }
        if (alive) {
            error = "another RTX Analyzer is already sharing";
            return false;
        }
        ::unlink(path_.c_str());
    }

    int fds[2];
    if (pipe(fds) < 0) {
        error = std::string("pipe: ") + std::strerror(errno);
        return false;
    }
    wake_read_ = fds[0];
    wake_write_ = fds[1];
    listen_fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
    for (int fd : {wake_read_, wake_write_, listen_fd_}) {
        if (fd >= 0) {
            set_flags(fd);
        }
    }
    // Private from the first moment: a client can type into the UART. On
    // Linux the mode set here is the one bind() gives the socket file.
    if (listen_fd_ >= 0) {
        fchmod(listen_fd_, 0600);
    }
    if (listen_fd_ < 0 || ::bind(listen_fd_, generic, sizeof(address)) < 0 || ::listen(listen_fd_, 4) < 0) {
        error = path_ + ": " + std::strerror(errno);
        for (int* fd : {&wake_read_, &wake_write_, &listen_fd_}) {
            if (*fd >= 0) {
                ::close(*fd);
            }
            *fd = -1;
        }
        return false;
    }
    // The launcher may run the app as another user than the SSH login. Anyone
    // who may use the serial ports anyway (group dialout) may attach.
    mode_t mode = 0600;
    if (const group* dialout = getgrnam("dialout")) {
        if (::chown(path_.c_str(), static_cast<uid_t>(-1), dialout->gr_gid) == 0) {
            mode = 0660;
        }
    }
    ::chmod(path_.c_str(), mode);

    refresh_sandbox_script();
    running_ = true;
    thread_ = std::thread([this] { loop(); });
    error.clear();
    return true;
}

void Hub::stop() {
    if (!running_) {
        return;
    }
    running_ = false;
    wake();
    if (thread_.joinable()) {
        thread_.join();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& client : clients_) {
        ::close(client->fd);
    }
    clients_.clear();
    client_count_ = 0;
    ::unlink(path_.c_str());
    for (int* fd : {&wake_read_, &wake_write_, &listen_fd_}) {
        ::close(*fd);
        *fd = -1;
    }
}

void Hub::wake() {
    // A full pipe already guarantees a wake-up.
    const char byte = 0;
    const auto ignored = ::write(wake_write_, &byte, 1);
    (void)ignored;
}

void Hub::loop() {
    std::vector<pollfd> fds;
    while (running_) {
        fds.clear();
        fds.push_back({wake_read_, POLLIN, 0});
        fds.push_back({listen_fd_, POLLIN, 0});
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& client : clients_) {
                const bool waiting = client->sent < client->out.size();
                fds.push_back({client->fd, static_cast<short>(waiting ? POLLIN | POLLOUT : POLLIN), 0});
            }
        }
        if (::poll(fds.data(), static_cast<nfds_t>(fds.size()), 1000) < 0 && errno != EINTR) {
            break;
        }
        char drain[256];
        while (::read(wake_read_, drain, sizeof(drain)) > 0) {
        }
        // Only this thread adds or removes clients, so the list is stable here.
        for (size_t i = 0; i + 2 < fds.size(); ++i) {
            if (fds[i + 2].revents & (POLLIN | POLLHUP | POLLERR)) {
                read_client(*clients_[i]);
            }
        }
        if (fds[1].revents & POLLIN) {
            accept_client();
        }
        std::lock_guard<std::mutex> lock(mutex_);
        for (size_t i = 0; i < clients_.size();) {
            flush_client(*clients_[i]);
            if (clients_[i]->dead) {
                ::close(clients_[i]->fd);
                clients_.erase(clients_.begin() + static_cast<long>(i));
            } else {
                ++i;
            }
        }
        client_count_ = static_cast<int>(clients_.size());
    }
}

void Hub::accept_client() {
    const int fd = ::accept(listen_fd_, nullptr, nullptr);
    if (fd < 0) {
        return;
    }
    set_flags(fd);
    auto client = std::make_unique<Client>();
    client->fd = fd;

    static const std::string instance = std::to_string(getpid()) + "." + std::to_string(wall_ms());
    std::lock_guard<std::mutex> lock(mutex_);
    client->out = make_frame(FrameType::Hello, Channel::App, 0, wall_ms(), instance.data(), instance.size());
    for (const auto& frame : history_) {
        client->out += frame;
    }
    std::string open;
    for (const auto& [channel, text] : states_) {
        if (!text.empty()) {
            open += (open.empty() ? "" : ", ") + std::string(channel_name(channel)) + " " + text;
        }
    }
    client->out += make_frame(FrameType::Live, Channel::App, 0, wall_ms(), open.data(), open.size());
    clients_.push_back(std::move(client));
    client_count_ = static_cast<int>(clients_.size());
}

void Hub::read_client(Client& client) {
    char buffer[4096];
    while (true) {
        const auto got = ::recv(client.fd, buffer, sizeof(buffer), 0);
        if (got > 0) {
            client.in.append(buffer, static_cast<size_t>(got));
            if (client.in.size() > 2 * kMaxPayload) {
                break;  // take what is complete first
            }
            continue;
        }
        if (got == 0 || (errno != EAGAIN && errno != EINTR)) {
            client.dead = true;
        }
        break;
    }

    SendHandler handler;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        handler = handler_;
    }
    size_t at = 0;
    FrameHeader header;
    std::string payload;
    int result;
    while ((result = take_frame(client.in, at, header, payload)) > 0) {
        const auto type = static_cast<FrameType>(header.type);
        if (type != FrameType::Send && type != FrameType::Line) {
            continue;
        }
        std::string error = "no port is open";
        if (!handler || !handler(payload, type == FrameType::Send, error)) {
            std::lock_guard<std::mutex> lock(mutex_);
            const std::string text = "not sent: " + error;
            queue(client, make_frame(FrameType::Notice, Channel::Uart, 0, wall_ms(), text.data(), text.size()));
        }
    }
    client.in.erase(0, at);
    if (result < 0) {
        client.dead = true;
    }
}

void Hub::flush_client(Client& client) {
    while (!client.dead && client.sent < client.out.size()) {
        const auto wrote =
            ::send(client.fd, client.out.data() + client.sent, client.out.size() - client.sent, MSG_NOSIGNAL);
        if (wrote > 0) {
            client.sent += static_cast<size_t>(wrote);
        } else if (wrote < 0 && errno == EINTR) {
            continue;
        } else {
            client.dead = !(wrote < 0 && errno == EAGAIN);
            break;
        }
    }
    if (client.sent == client.out.size() || client.sent > kClientBuffer / 4) {
        client.out.erase(0, client.sent);
        client.sent = 0;
    }
    if (client.dropped && client.out.size() < kClientBuffer / 2) {
        const std::string text = "link too slow, " + std::to_string(client.dropped) + " bytes skipped";
        client.dropped = 0;
        client.out += make_frame(FrameType::Notice, Channel::App, 0, wall_ms(), text.data(), text.size());
    }
}

// ---------------------------------------------------------------------------
// Connection help
// ---------------------------------------------------------------------------
namespace {

// First non-loopback IPv4 address, Wi-Fi before the rest.
std::string local_address() {
    std::string best;
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) {
        return best;
    }
    for (auto* it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET || !(it->ifa_flags & IFF_UP) ||
            (it->ifa_flags & IFF_LOOPBACK)) {
            continue;
        }
        char text[INET_ADDRSTRLEN] = "";
        inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(it->ifa_addr)->sin_addr, text, sizeof(text));
        const bool wifi = std::string(it->ifa_name).rfind("wl", 0) == 0;
        if (best.empty() || wifi) {
            best = text;
        }
        if (wifi) {
            break;
        }
    }
    freeifaddrs(list);
    return best;
}

std::string login_name() {
    const passwd* user = getpwuid(geteuid());
    if (user && user->pw_uid != 0) {
        return user->pw_name;
    }
    // Started as root by the launcher: people log in as the first real user.
    user = getpwuid(1000);
    return user ? user->pw_name : "root";
}

bool ssh_listening() {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return true;  // cannot tell
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(22);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const bool refused =
        ::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) < 0 && errno == ECONNREFUSED;
    ::close(fd);
    return !refused;
}

// Path of a sandboxed file as seen outside the sandbox, from the bind mounts
// in mountinfo. Returns an empty string when it cannot tell.
std::string host_path(const std::string& path) {
    std::ifstream mounts("/proc/self/mountinfo");
    std::string line;
    std::string best_root;
    std::string best_point;
    while (std::getline(mounts, line)) {
        std::istringstream fields(line);
        std::string id, parent, device, root, point;
        fields >> id >> parent >> device >> root >> point;
        const bool inside =
            point == "/" || path == point || path.compare(0, point.size() + 1, point + "/") == 0;
        if (inside && point.size() >= best_point.size()) {
            best_root = root;
            best_point = point;
        }
    }
    if (best_point.empty() || best_root.find('\\') != std::string::npos) {
        return "";
    }
    const std::string rest = path.substr(best_point == "/" ? 0 : best_point.size());
    return (best_root == "/" ? "" : best_root) + rest;
}

std::string quoted(const std::string& text) {
    std::string out = "'";
    for (char c : text) {
        out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    }
    return out + "'";
}

// Inside spkg nothing can be put on the PATH. Instead the app keeps a script
// in its data folder that attaches from outside the sandbox and, the first
// time, adds the short `rtx` command. `rtx` calls this script, which the app
// rewrites at every start, so it survives app updates that move the binary.
const char* const kScriptBody = R"SH(
short='#!/bin/sh
# rtx: follow RTX Analyzer from a terminal
exec sh "'"$data"'/rtx-attach" "$@"'

ours() { [ -f "$1" ] && [ "$(cat "$1")" = "$short" ]; }
free() { [ ! -e "$1" ] || grep -q '^# rtx: follow RTX Analyzer' "$1" 2>/dev/null; }

add_command() {
    system=/usr/local/bin/rtx
    if free "$system"; then
        if [ -w /usr/local/bin ]; then
            printf '%s\n' "$short" > "$system" && chmod 755 "$system"
        elif command -v sudo >/dev/null 2>&1; then
            if ! sudo -n true 2>/dev/null && [ -t 0 ]; then
                echo "Adding the short command rtx to /usr/local/bin (asks for your password once)" >&2
                sudo -v
            fi
            printf '%s\n' "$short" | sudo -n sh -c 'cat > "$1" && chmod 755 "$1"' sh "$system" 2>/dev/null
        fi
        ours "$system" && return 0
    fi
    own="$HOME/.local/bin/rtx"
    free "$own" && mkdir -p "$HOME/.local/bin" && printf '%s\n' "$short" > "$own" && chmod 755 "$own"
}

if ! ours /usr/local/bin/rtx && ! ours "$HOME/.local/bin/rtx"; then
    if add_command; then
        if ours /usr/local/bin/rtx; then
            echo "Done. From now on just type: rtx" >&2
        else
            echo "Done. From your next login on, just type: rtx" >&2
        fi
    fi
fi
if ours /usr/local/bin/rtx || ours "$HOME/.local/bin/rtx"; then
    [ -e "$data/rtx-ready" ] || : > "$data/rtx-ready"
fi 2>/dev/null

RTX_SOCKET="$data/live.sock" exec "$app" attach "$@"
)SH";

// Returns the script's path outside the sandbox, empty when it is unknown.
std::string write_sandbox_script(const std::string& data_dir) {
    char exe[4096];
    const auto size = readlink("/proc/self/exe", exe, sizeof(exe));
    if (size <= 0) {
        return "";
    }
    const std::string host_exe = host_path(std::string(exe, static_cast<size_t>(size)));
    const std::string host_data = host_path(data_dir);
    // The path ends up inside double quotes in the `rtx` command.
    if (host_exe.empty() || host_data.empty() || host_data.find_first_of("\"$`\\'") != std::string::npos) {
        return "";
    }
    const std::string text = "#!/bin/sh\n# Written by RTX Analyzer: follow the live session from a terminal.\ndata=" +
                             quoted(host_data) + "\napp=" + quoted(host_exe) + "\n" + kScriptBody;
    const std::string script = data_dir + "/rtx-attach";
    std::ifstream in(script);
    const std::string current((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (current != text) {
        // Replaced in one step: `rtx` may be reading it right now.
        const std::string fresh = script + ".new";
        std::ofstream out(fresh, std::ios::trunc);
        out << text;
        out.close();
        if (!out || std::rename(fresh.c_str(), script.c_str()) != 0) {
            return "";
        }
        ::unlink((data_dir + "/attach").c_str());  // 1.5.0 name
    }
    return host_data + "/rtx-attach";
}

void refresh_sandbox_script() {
    if (const char* data = std::getenv("SPKG_DATA_DIR"); data && data[0] == '/') {
        write_sandbox_script(data);
    }
}

} // namespace

AttachInfo attach_info() {
    AttachInfo info;
    info.command = "rtx";
    if (std::getenv("RTX_TOUR")) {
        info.login = "pi@192.168.1.10";  // same picture on every machine
        return info;
    }
    const std::string address = local_address();
    if (!address.empty()) {
        info.login = login_name() + "@" + address;
    }
    const char* data = std::getenv("SPKG_DATA_DIR");
    if (data && data[0] == '/') {
        const std::string script = write_sandbox_script(data);
        info.first_time = !script.empty() && ::access((std::string(data) + "/rtx-ready").c_str(), F_OK) != 0;
        if (info.first_time) {
            info.command = "sh " + script;
        }
        return info;  // the sandbox may hide the network: no SSH check
    }
    info.ssh_off = !ssh_listening();
    return info;
}

#endif

} // namespace live
