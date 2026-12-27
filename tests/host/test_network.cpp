// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The network's portable parts: SNTP, HTTP (src/network), and the settings record's version 2 (docs/network.md, docs/settings_format.md).

#include <algorithm>
#include <random>
#include <string>
#include <vector>

#include "../../src/network/http.hpp"
#include "../../src/network/sntp.hpp"
#include "../../src/settings/settings.hpp"
#include "../../src/xenium/xenium.hpp"
#include "sim_xenium.hpp"
#include "test.hpp"

using namespace omos;

namespace {

constexpr uint64_t NONCE = 0x0123456789ABCDEF;

// A good answer to NONCE at seconds since 1970.
std::vector<uint8_t> Answer(uint64_t seconds, uint32_t fraction = 0)
{
    std::vector<uint8_t> a(48);
    a[0] = 0x24;  // no leap second, version 4, a server
    a[1] = 3;
    auto put = [&](size_t at, uint32_t v) {
        for (size_t i = 0; i < 4; i++)
            a[at + i] = static_cast<uint8_t>(v >> (24 - 8 * i));
    };
    put(24, static_cast<uint32_t>(NONCE >> 32));
    put(28, static_cast<uint32_t>(NONCE));
    put(40, static_cast<uint32_t>(seconds + 2208988800u));
    put(44, fraction);
    return a;
}

}  // namespace

TEST(SntpTakesOnlyAnAnswerToItsOwnRequest)
{
    auto request = sntp::MakeRequest(NONCE);
    CHECK(request[0] == 0x23 && request[40] == 0x01 && request[47] == 0xEF);
    int64_t time = 0;
    CHECK(sntp::ReadAnswer(Answer(1798286400, 0x80000000), NONCE, &time));       // 2026-12-26 12:00:00.5 UTC
    CHECK(time == (1798286400LL + 11644473600LL) * 10000000 + 5000000);
    CHECK(sntp::ReadAnswer(Answer(2200000000), NONCE, &time));                   // 2039: NTP's second era
    CHECK(time == (2200000000LL + 11644473600LL) * 10000000);
    CHECK(!sntp::ReadAnswer(Answer(1798286400), NONCE + 1, &time));              // another request's
    auto bad = [&](size_t at, uint8_t value) {
        auto a = Answer(1798286400);
        a[at] = value;
        return !sntp::ReadAnswer(a, NONCE, &time);
    };
    CHECK(bad(0, 0x23) && bad(0, 0xE4) && bad(1, 0) && bad(1, 16) && bad(24, 0xFF));
    CHECK(!sntp::ReadAnswer(Answer(1767225599), NONCE, &time));                  // 2025
    CHECK(!sntp::ReadAnswer(Answer(4102444800), NONCE, &time));                  // 2100
    auto shortOne = Answer(1798286400);
    shortOne.pop_back();
    CHECK(!sntp::ReadAnswer(shortOne, NONCE, &time) && !sntp::ReadAnswer({}, NONCE, &time));
}

TEST(HttpRequestsAreTakenApart)
{
    http::Request r;
    CHECK(Parse("POST /api/rename?slot=3&name=Red%20%22OXOS%22+2&empty= HTTP/1.1\r\nHost: 10.0.2.15\r\nX-OMOS: 1\r\ncontent-LENGTH:  42 \r\n\r\n", &r) == 0);
    CHECK(r.method == "POST" && r.path == "/api/rename" && r.Get("name") == "Red \"OXOS\" 2" && r.Number("slot", 9) == 3 && r.length == 42);
    CHECK(r.host == "10.0.2.15" && r.own == "1" && r.Get("other").empty() && r.Number("empty", 9) == -1 && r.Number("name", 9) == -1);
    CHECK(r.Number("slot", 2) == -1);
    for (const char *bad : {"", "GET / HTTP/1.1\r\n", "GET\r\n\r\n", "GET / FTP/1\r\n\r\n", "GET x HTTP/1.1\r\n\r\n", "GET /a b HTTP/1.1\r\n\r\n", "GET /%4 HTTP/1.1\r\n\r\n",
                            "GET /%zz HTTP/1.1\r\n\r\n", "GET /%00 HTTP/1.1\r\n\r\n", "GET /?a=1&a=2 HTTP/1.1\r\n\r\n", "GET / HTTP/1.1\r\nno colon\r\n\r\n",
                            "GET / HTTP/1.1\r\n folded: x\r\n\r\n", "GET / HTTP/1.1\r\nContent-Length: -1\r\n\r\n", "GET / HTTP/1.1\r\nContent-Length: 99999999999\r\n\r\n",
                            "GET / HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\n", "GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n"})
        CHECK(Parse(bad, &r) == 400);
    CHECK(Parse("GET / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n", &r) == 501);
    CHECK(Parse("GET / HTTP/1.1\r\nA: " + std::string(9000, 'x') + "\r\n\r\n", &r) == 431);
    // Damaged heads: an answer each time (the sanitizers watch).
    std::mt19937 random(1);
    const std::string good = "POST /api/upload?name=a%20b&sha256=00 HTTP/1.1\r\nHost: 10.0.2.15\r\nX-OMOS: 1\r\nContent-Length: 262144\r\n\r\n";
    for (int i = 0; i < 20000; i++) {
        std::string head = good;
        for (unsigned n = random() % 4 + 1; n > 0; n--)
            head[random() % head.size()] = static_cast<char>(random());
        head.resize(random() % 4 != 0 ? head.size() : random() % head.size());
        (void)http::Parse(head, &r);
    }
}

// PROTECTED (decision 75): with no access code, this is what keeps other web sites' pages from changing banks.
TEST(OtherSitesPagesAreRefused)
{
    http::Request r;
    auto check = [&](const char *headers, bool changes) {
        CHECK(Parse(std::string("POST /api/erase?slot=3 HTTP/1.1\r\n") + headers + "\r\n", &r) == 0);
        return http::CheckOrigin(r, "192.168.1.50", changes);
    };
    CHECK(check("Host: 192.168.1.50\r\nX-OMOS: 1\r\n", true) == 0);
    CHECK(check("Host: 192.168.1.50:80\r\nX-OMOS: 1\r\n", true) == 0);
    CHECK(check("Host: 192.168.1.50\r\nOrigin: http://example.org\r\n", true) == 403);  // a form or a simple request from elsewhere
    CHECK(check("Host: example.org\r\nX-OMOS: 1\r\n", true) == 403);                    // a name pointed at the console
    CHECK(check("Host: example.org\r\n", false) == 403 && check("", false) == 403 && check("Host: 192.168.1.5\r\n", false) == 403);
    CHECK(check("Host: 192.168.1.50\r\n", false) == 0);
}

TEST(JsonTextIsEscaped)
{
    CHECK(http::Quote("a\"b\\c\n<é>") == "\"a\\\"b\\\\c\\u000a<é>\"");
}

TEST(NetworkSettingsUseVersion2OnlyWhenChanged)
{
    test::SimXenium sim;
    xenium::Driver chip(sim);
    settings::Settings s, back;
    s.defaultSlot = 4;
    settings::SetName(&s, 4, "Blue");
    std::vector<uint8_t> record(settings::RECORD_SIZE);
    settings::Encode(s, record.data());
    CHECK(record[4] == 1 && std::all_of(record.begin() + 368, record.end(), [](uint8_t b) { return b == 0; }));  // what 0.1.x reads
    settings::writer = "0.2.0";
    s.network.webServer = true;
    std::copy_n("time.example.org", 16, s.network.timeServer.begin());
    settings::Encode(s, record.data());
    settings::writer = "";
    // What decision 63 needs, so that 0.1.1 and 0.1.2 know it for a newer OMOS's: the version, the writer, the size and its CRC.
    CHECK(record[4] == 2 && std::memcmp(&record[20], "0.2.0\0", 6) == 0 && record[6] == 0 && record[7] == 2);
    CHECK(settings::Decode(record.data(), chip, &back) && back.network == s.network && back.defaultSlot == 4 && !std::strcmp(settings::NameOf(back, 4), "Blue"));
    s.network.fixedAddress = true;
    s.network.address = {192, 168, 1, 50};
    s.network.mask = {255, 255, 255, 0};
    settings::Encode(s, record.data());
    CHECK(settings::Decode(record.data(), chip, &back) && back.network == s.network);
    auto refused = [&](size_t at, uint8_t value) {
        auto bad = record;
        bad[at] = value;
        uint32_t crc = settings::Crc32(&bad[16], settings::RECORD_SIZE - 16);
        for (size_t i = 0; i < 4; i++)
            bad[12 + i] = static_cast<uint8_t>(crc >> (8 * i));
        return !settings::Decode(bad.data(), chip, &back);
    };
    CHECK(refused(368, 4) && refused(369, 1) && refused(376, 0) && refused(379, 9) && refused(392, ' ') && refused(455, 'a') && refused(456, 1) && refused(511, 1));
    CHECK(!refused(384, 7));  // a DNS server may be any address
}

TEST(AddressesAndHostNamesAreChecked)
{
    using A = std::array<uint8_t, 4>;
    CHECK(settings::IsAddressUsable(A{10, 0, 2, 15}, A{255, 255, 255, 0}) && settings::IsAddressUsable(A{172, 16, 5, 0}, A{255, 255, 0, 0}));
    for (auto [address, mask] : {std::pair<A, A>{{0, 0, 0, 0}, {255, 255, 255, 0}}, {{192, 168, 1, 0}, {255, 255, 255, 0}}, {{192, 168, 1, 255}, {255, 255, 255, 0}},
                                 {{127, 0, 0, 1}, {255, 0, 0, 0}}, {{224, 0, 0, 1}, {255, 0, 0, 0}}, {{192, 168, 1, 5}, {255, 0, 255, 0}},
                                 {{192, 168, 1, 5}, {0, 0, 0, 0}}, {{192, 168, 1, 5}, {255, 255, 255, 255}}})
        CHECK(!settings::IsAddressUsable(address, mask));
    CHECK(settings::IsHostName("time.cloudflare.com") && settings::IsHostName("10.0.2.2") && settings::IsHostName("nas"));
    for (const char *bad : {"", ".", "a..b", "-a", "a b", "a/b", "tïme", "a_b"})
        CHECK(!settings::IsHostName(bad));
    CHECK(!settings::IsHostName(std::string(64, 'a').c_str()) && settings::IsHostName(std::string(63, 'a').c_str()));
}
