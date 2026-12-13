/*
 * RTX Analyzer - BCM283x pad control.
 *
 * SPDX-License-Identifier: MIT
 */

#include "pads.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <vector>

#if !USE_DESKTOP
#include <cerrno>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace hw {
namespace {

[[maybe_unused]] int g_sim_drive_ma = 8;

#if !USE_DESKTOP
uint32_t be32(const unsigned char* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

uint64_t peripheral_base() {
    std::ifstream ranges("/proc/device-tree/soc/ranges", std::ios::binary);
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(ranges)), std::istreambuf_iterator<char>());
    if (data.size() >= 8) {
        const uint32_t base = be32(data.data() + 4);
        if (base != 0) {
            return base;
        }
        if (data.size() >= 12) {
            return be32(data.data() + 8);
        }
    }
    return 0x3F000000ULL;  // BCM2837 / RP3A0
}

constexpr uint64_t kPadsOffset = 0x100000;
constexpr uint32_t kPadsBank0 = 0x2C;
constexpr uint32_t kPadsPassword = 0x5A000000;

volatile uint32_t* map_pads(std::string& error, int& fd, void*& mapping) {
    fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
    if (fd < 0) {
        error = std::string("/dev/mem: ") + std::strerror(errno) + " (run as root)";
        return nullptr;
    }
    const long page = sysconf(_SC_PAGESIZE);
    mapping = mmap(nullptr, static_cast<size_t>(page), PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                   static_cast<off_t>(peripheral_base() + kPadsOffset));
    if (mapping == MAP_FAILED) {
        error = std::string("mmap pads: ") + std::strerror(errno);
        close(fd);
        fd = -1;
        return nullptr;
    }
    return reinterpret_cast<volatile uint32_t*>(static_cast<char*>(mapping) + kPadsBank0);
}

void unmap_pads(int fd, void* mapping) {
    if (mapping && mapping != MAP_FAILED) {
        munmap(mapping, static_cast<size_t>(sysconf(_SC_PAGESIZE)));
    }
    if (fd >= 0) {
        close(fd);
    }
}
#endif

} // namespace

int read_bank0_drive_ma(std::string& error) {
#if USE_DESKTOP
    error.clear();
    return g_sim_drive_ma;
#else
    int fd = -1;
    void* mapping = nullptr;
    auto* reg = map_pads(error, fd, mapping);
    if (!reg) {
        return -1;
    }
    const uint32_t value = *reg;
    unmap_pads(fd, mapping);
    return static_cast<int>((value & 7) + 1) * 2;
#endif
}

bool write_bank0_drive_ma(int milliamps, std::string& error) {
    if (milliamps < 2 || milliamps > 16 || (milliamps % 2) != 0) {
        error = "drive must be 2..16 mA";
        return false;
    }
#if USE_DESKTOP
    g_sim_drive_ma = milliamps;
    error = "simulated";
    return true;
#else
    int fd = -1;
    void* mapping = nullptr;
    auto* reg = map_pads(error, fd, mapping);
    if (!reg) {
        return false;
    }
    const uint32_t current = *reg;
    const uint32_t keep = current & 0x18;  // slew + hysteresis bits
    *reg = kPadsPassword | keep | static_cast<uint32_t>(milliamps / 2 - 1);
    unmap_pads(fd, mapping);
    error.clear();
    return true;
#endif
}

} // namespace hw
