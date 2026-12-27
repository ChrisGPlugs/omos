// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors

#include "http.hpp"

#include <algorithm>
#include <cstdio>

namespace omos::http {

namespace {

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

bool Same(std::string_view a, std::string_view b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return Lower(x) == Lower(y); });
}

int Hex(char c) { return c >= '0' && c <= '9' ? c - '0' : Lower(c) >= 'a' && Lower(c) <= 'f' ? Lower(c) - 'a' + 10 : -1; }

bool Decode(std::string_view text, std::string *out)
{
    out->clear();
    for (size_t i = 0; i < text.size(); i++) {
        char c = text[i];
        if (c == '%') {
            if (i + 2 >= text.size() || Hex(text[i + 1]) < 0 || Hex(text[i + 2]) < 0)
                return false;
            c = static_cast<char>(Hex(text[i + 1]) * 16 + Hex(text[i + 2]));
            i += 2;
        } else if (c == '+') {
            c = ' ';
        }
        if (c == 0)
            return false;
        *out += c;
    }
    return true;
}

bool Digits(std::string_view text, size_t most, uint64_t *value)
{
    if (text.empty() || text.size() > most)
        return false;
    *value = 0;
    for (char c : text) {
        if (c < '0' || c > '9')
            return false;
        *value = *value * 10 + static_cast<uint64_t>(c - '0');
    }
    return true;
}

}  // namespace

std::string Request::Get(const std::string &name) const
{
    auto found = query.find(name);
    return found == query.end() ? "" : found->second;
}

long Request::Number(const std::string &name, long maximum) const
{
    uint64_t value = 0;
    return Digits(Get(name), 9, &value) && value <= static_cast<uint64_t>(maximum) ? static_cast<long>(value) : -1;
}

int Parse(std::string_view head, Request *request)
{
    *request = {};
    size_t end = head.find("\r\n");
    if (head.size() > MAX_HEAD)
        return 431;
    if (end == std::string_view::npos || !head.ends_with("\r\n\r\n"))
        return 400;
    std::string_view line = head.substr(0, end);
    size_t space = line.find(' '), last = line.rfind(' ');
    if (space == std::string_view::npos || last == space || !line.substr(last + 1).starts_with("HTTP/1."))
        return 400;
    request->method = line.substr(0, space);
    std::string_view target = line.substr(space + 1, last - space - 1);
    size_t mark = target.find('?');
    if (target.empty() || target[0] != '/' || target.find(' ') != std::string_view::npos || !Decode(target.substr(0, mark), &request->path))
        return 400;
    for (std::string_view rest = mark == std::string_view::npos ? "" : target.substr(mark + 1); !rest.empty();) {
        std::string_view pair = rest.substr(0, rest.find('&'));
        rest.remove_prefix(std::min(rest.size(), pair.size() + 1));
        size_t equals = pair.find('=');
        std::string name, value;
        if (!Decode(pair.substr(0, equals), &name) || !Decode(equals == std::string_view::npos ? "" : pair.substr(equals + 1), &value) ||
            !request->query.emplace(name, value).second)
            return 400;  // a name twice: which one counts would be a guess
    }
    bool length = false;
    for (std::string_view rest = head.substr(end + 2); rest != "\r\n";) {
        line = rest.substr(0, rest.find("\r\n"));
        rest.remove_prefix(line.size() + 2);
        size_t colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0 || line[0] == ' ' || line[0] == '\t')
            return 400;
        std::string_view name = line.substr(0, colon), value = line.substr(colon + 1);
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
            value.remove_prefix(1);
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
            value.remove_suffix(1);
        if (Same(name, "content-length")) {
            if (length || !Digits(value, 10, &request->length))
                return 400;
            length = true;
        } else if (Same(name, "transfer-encoding")) {
            return 501;
        } else if (Same(name, "host")) {
            if (!request->host.empty())
                return 400;
            request->host = value;
        } else if (Same(name, OWN_HEADER)) {
            request->own = value;
        } else if (Same(name, "expect")) {
            request->expectContinue = Same(value, "100-continue");
        }
    }
    return 0;
}

int CheckOrigin(const Request &request, std::string_view address, bool changes)
{
    std::string_view host = request.host;
    if (host != address && host != std::string(address) + ":80")
        return 403;
    return changes && request.own.empty() ? 403 : 0;
}

std::string Quote(std::string_view text)
{
    std::string out = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\')
            out += '\\';
        if (static_cast<uint8_t>(c) < 0x20) {
            char code[8];
            std::snprintf(code, sizeof(code), "\\u%04x", static_cast<unsigned>(c));
            out += code;
        } else {
            out += c;
        }
    }
    return out + "\"";
}

const char *StatusText(int status)
{
    switch (status) {
    case 200: return "OK";
    case 202: return "Accepted";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 413: return "Content Too Large";
    case 431: return "Request Header Fields Too Large";
    case 501: return "Not Implemented";
    default: return "Error";
    }
}

}  // namespace omos::http
