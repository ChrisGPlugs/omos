// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The text side of the manager's web server (docs/network.md section 5): a request's head taken apart, the rule that keeps other web sites'
// pages out, and JSON. No sockets, no flash.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace omos::http {

constexpr size_t MAX_HEAD = 8192;     // a request's first line and headers
constexpr char OWN_HEADER[] = "x-omos";  // sent by OMOS's own page with every request that changes something

struct Request {
    std::string method, path;                  // "POST", "/api/rename"
    std::map<std::string, std::string> query;  // percent-decoded
    std::string host, own;                     // the Host and X-OMOS headers
    uint64_t length = 0;                       // the body's
    bool expectContinue = false;
    // query[name], or "".
    [[nodiscard]] std::string Get(const std::string &name) const;
    // query[name] as a number from 0 to maximum; -1 when it is none.
    [[nodiscard]] long Number(const std::string &name, long maximum) const;
};

// Takes apart head (up to and with the empty line). 0, or the HTTP status that refuses it.
[[nodiscard]] int Parse(std::string_view head, Request *request);

// Whether request may be answered by the console at address ("192.168.1.50"): 0, or the status that refuses it. A page of another web site
// can make a browser send requests here, but not with our header (the browser asks first, and gets no yes), nor under our address from a
// name that it points at us. changes: the request changes something.
[[nodiscard]] int CheckOrigin(const Request &request, std::string_view address, bool changes);

// text as a JSON string, with its quotes.
[[nodiscard]] std::string Quote(std::string_view text);

[[nodiscard]] const char *StatusText(int status);

}  // namespace omos::http
