/*
 * RTX Analyzer - `rtx_analyzer attach`: follows the running app's live
 * stream in a terminal and types into its UART.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

namespace live {

// argv[0] is "attach". Returns the process exit code.
int run_attach(int argc, char** argv);

} // namespace live
