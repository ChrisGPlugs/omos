// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The manager's network (docs/network.md): started once, in the background, for as long as OMOS runs. It gets an address, sets the
// console's clock, and serves the web page while the owner has the web server on. Nothing here waits for the network but its own threads.
//
// The web server has no way to the chip: what a browser asks is a Command, which the manager's own thread takes, checks and answers.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../../src/network/http.hpp"
#include "../../src/settings/settings.hpp"

namespace omos::net {

enum class Link : uint8_t { STARTING, NO_ADDRESS, NO_CABLE, UP };
enum class ClockState : uint8_t { WAITING, SET, FAILED };

struct Status {
    Link link = Link::STARTING;
    const char *source = "";       // where the address came from: "DHCP", "OMOS SETTINGS", "HARD DISK SETTINGS"
    std::string address, mask, gateway, dns1, dns2;
    bool serving = false;          // the web page can be opened
    ClockState clock = ClockState::WAITING;
    std::string timeServer;
};

struct Command {
    http::Request request;
    std::string peer;              // the browser's address
    std::vector<uint8_t> image;    // an upload's body
};

struct Answer {
    int status = 200;
    std::string body;              // JSON for 200 and 202, else a text for the page
};

// Starts the network's thread with the owner's settings.
void Start(const settings::Network &network);
// The settings changed: the web server follows at once, an address by starting the network again.
void Apply(const settings::Network &network);
void SetClockNow();
// Before the console restarts: closes the connections and gives the DHCP address back. Waits a second at most.
void Stop();

[[nodiscard]] Status GetStatus();

// What GET /api/state answers. busy: why no command is taken now, or "". uploadSizes: the image sizes the chip has banks of.
void Publish(std::string state, std::string busy, std::vector<uint32_t> uploadSizes);

// The next command, for the manager's thread; every one taken is answered.
[[nodiscard]] std::optional<Command> Take();
void Reply(Answer answer);

}  // namespace omos::net
