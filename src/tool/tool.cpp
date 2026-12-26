// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The tools' shared parts (tool.hpp).

#include "tool.hpp"
#include "../pad_log/pad_log.hpp"

#include <cstdarg>
#include <cstdio>

namespace omos::tool {

namespace ui = xodk::ui;

namespace {

constexpr float PROGRESS_INTERVAL = 0.1f;  // seconds between progress frames

FILE *logFile = nullptr;   // the log, or null when neither place could be written
std::string logPath;       // where it is
std::string logPrefix = "OMOS_TOOL";

}  // namespace

void OpenLog(const char *name, const char *prefix, const char *title, const char *version)
{
    logPrefix = prefix;
    std::string beside = std::string("D:\\") + name;
    std::string fallback = std::string("E:\\") + name;
    logFile = std::fopen(beside.c_str(), "a");
    logPath = beside;
    if (logFile == nullptr) {
        logFile = std::fopen(fallback.c_str(), "a");
        logPath = fallback;
    }
    if (logFile == nullptr)
        logPath.clear();
    char image[256] = {};
    Log("---- %s %s, run from %s; log %s", title, version, xodk::title::GetImagePath(image, sizeof(image)) ? image : "?",
        logPath.empty() ? "not written (no writable folder)" : logPath.c_str());
}

void Log(const char *format, ...)
{
    char line[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    std::printf("%s: %s\n", logPrefix.c_str(), line);
    if (logFile != nullptr) {
        std::fprintf(logFile, "%s\n", line);
        std::fflush(logFile);
    }
}

void LogLine(const std::string &line)
{
    Log("%s", line.c_str());
}

const std::string &LogPath()
{
    return logPath;
}

void CloseLog()
{
    if (logFile != nullptr)
        std::fclose(logFile);
    logFile = nullptr;
}

std::string Hex(const uint8_t *bytes, size_t count)
{
    std::string text;
    char pair[3];
    for (size_t i = 0; i < count; i++) {
        std::snprintf(pair, sizeof(pair), "%02x", bytes[i]);
        text += pair;
    }
    return text;
}

std::string Kilobytes(uint32_t bytes)
{
    char text[24];
    std::snprintf(text, sizeof(text), "%u KB", static_cast<unsigned>(bytes / 1024));
    return text;
}

ProgressDialog::ProgressDialog(const layout::ToolScreen &screen, std::string title) : screen_(screen)
{
    dialog_.kind = ui::DialogKind::WAIT;
    dialog_.title = std::move(title);
}

void ProgressDialog::Update(const char *step, uint32_t done, uint32_t total)
{
    float now = ui::GetTime();
    if (now - lastShown_ < PROGRESS_INTERVAL && done != total)
        return;
    lastShown_ = now;
    dialog_.body = step;
    dialog_.progress = total == 0 ? 1.0f : static_cast<float>(done) / static_cast<float>(total);
    ui::BeginFrame();
    screen_.Draw();
    ui::DrawDialog(ui::GetScreenArea(), dialog_);
    ui::EndFrame();
}

void Notice(const layout::ToolScreen &screen, const std::string &title, const std::string &detail, bool problem)
{
    ui::Dialog dialog;
    dialog.kind = ui::DialogKind::NOTICE;
    dialog.title = title;
    if (problem)
        dialog.alert = detail;
    else
        dialog.detail = detail;
    screen.Notify(dialog);
}

bool Confirm(layout::ToolScreen &screen, const std::string &title, const std::string &no, const std::string &yes)
{
    return screen.Choose(title, {no, yes}) == 1;
}

void Leave()
{
    Log("leaving for the dashboard");
    CloseLog();
    pad_log::Off();
    xodk::title::ReturnToCaller();
}

}  // namespace omos::tool
