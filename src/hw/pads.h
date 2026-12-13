/*
 * RTX Analyzer - BCM283x pad control (drive strength of the G0..G27 bank).
 *
 * The drive strength is a per-bank setting in the PADS block, so it applies to
 * every header pin at once. It needs /dev/mem, so the app must run as root.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <string>

namespace hw {

// Reads the bank 0 (G0..G27) drive strength in mA (2..16), -1 if unavailable.
int read_bank0_drive_ma(std::string& error);
bool write_bank0_drive_ma(int milliamps, std::string& error);

} // namespace hw
