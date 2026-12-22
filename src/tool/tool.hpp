// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// What OMOS's XODK UI tools share (the flash tool, apps/flash_tool/, and the diagnostic, apps/diag/): a log file beside the tool
// (E:\ when its folder cannot be written) whose lines also go to the debug output with the tool's prefix, a progress
// dialog, notices, questions whose first answer is the safe one, and leaving for the dashboard.
#pragma once

#include <cstdint>
#include <string>
#include <xodk.hpp>

#include "../layout/layout.hpp"

namespace omos::tool {

// Opens the log NAME beside the tool (D:\NAME), else E:\NAME, and writes its first line: "---- TITLE VERSION, run from
// ...". Serial lines are "PREFIX: line".
void OpenLog(const char *name, const char *prefix, const char *title, const char *version);
// A line to the log file and the debug output.
void Log(const char *format, ...) __attribute__((format(printf, 1, 2)));
void LogLine(const std::string &line);
// Where the log is written: "" when nowhere could be.
[[nodiscard]] const std::string &LogPath();
void CloseLog();

// "1a2b..." for bytes; "64 KB".
[[nodiscard]] std::string Hex(const uint8_t *bytes, size_t count);
[[nodiscard]] std::string Kilobytes(uint32_t bytes);

// Draws a WAIT dialog with progress over the screen, at most every tenth of a second, from inside a long step.
class ProgressDialog {
public:
    ProgressDialog(const layout::ToolScreen &screen, std::string title);
    void Update(const char *step, uint32_t done, uint32_t total);

private:
    const layout::ToolScreen &screen_;
    xodk::ui::Dialog dialog_;
    float lastShown_ = -1;
};

// A notice to dismiss: problem draws the detail as an alert.
void Notice(const layout::ToolScreen &screen, const std::string &title, const std::string &detail, bool problem);
// A question whose first answer (the one under the cursor) is the safe one: choosing it, or B, gives false.
[[nodiscard]] bool Confirm(layout::ToolScreen &screen, const std::string &title, const std::string &no, const std::string &yes);
// Closes the log and goes back to the dashboard that started the tool.
[[noreturn]] void Leave();

}  // namespace omos::tool
