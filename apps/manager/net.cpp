// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The manager's network (net.hpp). The page and its requests follow the design of OXOS's upload server (its spec 31); no code of it is used.

#include "net.hpp"

#include <xodk.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <xodk/network/network.hpp>
#include <xodk/network/settings.hpp>
#include <xodk/network/sockets.hpp>

#include "../../src/console/console.hpp"
#include "../../src/network/sntp.hpp"
#include "banks.hpp"
#include "web_page.hpp"

namespace omos::net {

namespace {

namespace network = xodk::network;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

constexpr int MAX_CONNECTIONS = 4;
constexpr auto SLICE = 250ms;           // how long a wait goes on before it looks whether the network is to stop
constexpr auto QUIET_LIMIT = 10s;       // without a byte from the browser
constexpr auto ANSWER_LIMIT = 20s;      // for the manager's thread to answer a command
constexpr auto DISK_LIMIT = 5s;         // for the hard disk's network settings
constexpr auto CLOCK_RETRY = 60s;

std::mutex lock;                        // everything below
std::condition_variable changed;
settings::Network wanted;
unsigned generation = 0;                // counts Apply
bool clockAsked = false, finished = false;
Status status;
std::string state = "{}", busy = "starting";
std::vector<uint32_t> sizes;
enum class Turn : uint8_t { FREE, ASKED, TAKEN, ANSWERED } turn = Turn::FREE;
Command command;
Answer answer;

std::atomic<bool> stopping{false}, closing{false};  // closing: every connection ends, for a restart of the network
std::atomic<int> connections{0};

// --- The address

// The hard disk's network settings, read once on a thread of its own: a disk that hangs keeps only that thread.
struct DiskRead {
    std::mutex lock;
    std::condition_variable done;
    bool finished = false, good = false;
    network::NetworkSettings settings{};
};
bool ReadDiskSettings(network::NetworkSettings *out)
{
    static bool tried = false, good = false;
    static network::NetworkSettings kept{};
    if (!tried) {
        tried = true;
        auto read = std::make_shared<DiskRead>();
        std::thread([read] {
            network::NetworkSettings settings{};
            bool ok = network::LoadNetworkSettings(&settings);
            std::scoped_lock held(read->lock);
            read->settings = settings;
            read->good = ok;
            read->finished = true;
            read->done.notify_all();
        }).detach();
        std::unique_lock held(read->lock);
        good = read->done.wait_for(held, DISK_LIMIT, [&] { return read->finished; }) && read->good;
        kept = read->settings;
        std::printf("OMOS: net: hard disk settings %s\n", good ? "read" : read->finished ? "none" : "not read in time");
    }
    *out = kept;
    return good;
}

network::Ipv4Address Address(const std::array<uint8_t, 4> &octets) { return network::Ipv4Address{octets}; }

network::Ipv4Settings ChooseAddress(const settings::Network &own, const char **source)
{
    network::Ipv4Settings chosen{};
    chosen.mode = network::AddressMode::DHCP;
    *source = "DHCP";
    if (own.fixedAddress) {
        chosen = {network::AddressMode::STATIC, Address(own.address), Address(own.gateway), Address(own.mask), Address(own.dns1), Address(own.dns2)};
        *source = "OMOS SETTINGS";
        return chosen;
    }
    network::NetworkSettings disk{};
    if (!ReadDiskSettings(&disk))
        return chosen;
    const network::Ipv4Configuration manual = disk.manual;
    if ((disk.flags & network::SETTINGS_MANUAL_DNS) != 0) {
        chosen.primaryDns = manual.primaryDns;
        chosen.secondaryDns = manual.secondaryDns;
    }
    if ((disk.flags & network::SETTINGS_MANUAL_ADDRESS) != 0 && settings::IsAddressUsable(manual.address.octets, manual.subnetMask.octets)) {
        chosen.mode = network::AddressMode::STATIC;
        chosen.address = manual.address;
        chosen.subnetMask = manual.subnetMask;
        chosen.gateway = manual.gateway;
        *source = "HARD DISK SETTINGS";
    }
    return chosen;
}

// --- The clock

bool AskTime(const std::string &server, int64_t *time)
{
    network::Ipv4Address address{};
    if (auto written = network::ParseAddress(server))
        address = *written;
    else if (network::ResolveHost(server.c_str(), &address) != network::Result::SUCCESS)
        return false;
    for (int attempt = 0; attempt < 2 && !stopping; attempt++) {
        network::UdpSocket socket;
        uint64_t nonce = static_cast<uint64_t>(Clock::now().time_since_epoch().count()) * 0x9E3779B97F4A7C15ull;
        auto request = sntp::MakeRequest(nonce);
        if (network::Bind(socket, 0) != network::Result::SUCCESS ||
            network::SendTo(socket, {address, sntp::PORT}, std::as_bytes(std::span(request))) != network::Result::SUCCESS)
            return false;
        std::array<uint8_t, 128> packet;
        network::Endpoint from{};
        size_t length = 0;
        for (Clock::time_point end = Clock::now() + 2s; Clock::now() < end;) {
            auto left = std::chrono::ceil<std::chrono::milliseconds>(end - Clock::now());
            if (network::ReceiveFrom(socket, std::as_writable_bytes(std::span(packet)), &length, &from, left) != network::Result::SUCCESS)
                break;
            if (from.address == address && sntp::ReadAnswer(std::span(packet).first(length), nonce, time))
                return true;
        }
    }
    return false;
}

void SetClock(const settings::Network &own)
{
    std::string server = own.timeServer[0] != 0 ? own.timeServer.data() : sntp::DEFAULT_SERVER;
    int64_t time = 0;
    bool set = AskTime(server, &time) && console::SetClock(time);
    std::printf("OMOS: net: clock %s (%s)\n", set ? "set" : "not set", server.c_str());
    std::scoped_lock held(lock);
    status.clock = set ? ClockState::SET : ClockState::FAILED;
    status.timeServer = server;
}

// --- The web server

// Receives what comes, for at most QUIET_LIMIT without a byte. False when the connection is over.
bool ReceiveSome(network::TcpConnection &connection, std::span<char> buffer, size_t *received)
{
    for (Clock::time_point end = Clock::now() + QUIET_LIMIT; Clock::now() < end && !closing;) {
        network::Result result = network::Receive(connection, std::as_writable_bytes(buffer), received, SLICE);
        if (result == network::Result::SUCCESS)
            return *received > 0;
        if (result != network::Result::TIMED_OUT)
            return false;
    }
    return false;
}

void Respond(network::TcpConnection &connection, int code, const char *type, std::string_view body)
{
    char head[320];
    std::snprintf(head, sizeof(head),
                  "HTTP/1.1 %d %s\r\nContent-Type: %s; charset=utf-8\r\nContent-Length: %zu\r\nConnection: close\r\nCache-Control: no-store\r\n"
                  "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n\r\n",
                  code, http::StatusText(code), type, body.size());
    if (network::Send(connection, std::string_view(head), nullptr, 5s) == network::Result::SUCCESS)
        (void)network::Send(connection, body, nullptr, 10s);
}

// Hands request to the manager's thread and waits for its answer. One at a time.
Answer Ask(Command asked)
{
    std::unique_lock held(lock);
    if (!busy.empty())
        return {409, busy};
    if (turn != Turn::FREE)
        return {409, "another request is being answered: try again"};
    command = std::move(asked);
    turn = Turn::ASKED;
    bool answered = changed.wait_for(held, ANSWER_LIMIT, [] { return turn == Turn::ANSWERED || closing; }) && turn == Turn::ANSWERED;
    if (!answered && turn == Turn::ASKED) {
        command = {};
        turn = Turn::FREE;
        return {409, busy.empty() ? "the console did not answer: try again" : busy};
    }
    // Taken and not answered yet: the manager's thread always answers, so the turn ends with that answer.
    if (!answered)
        changed.wait_for(held, ANSWER_LIMIT, [] { return turn == Turn::ANSWERED; });
    turn = Turn::FREE;
    return std::move(answer);
}

// Receives an upload's body, begun by rest, into command. 0 or the refusal's status with *why; -1 when the connection ended.
int ReceiveImage(network::TcpConnection &connection, std::string_view rest, Command *upload, std::string *why)
{
    {
        std::scoped_lock held(lock);
        if (!busy.empty()) {
            *why = busy;
            return 409;
        }
        if (std::find(sizes.begin(), sizes.end(), upload->request.length) == sizes.end()) {
            *why = sizes.size() == 1 ? "this chip takes images of 256 KB" : "a bank takes 256 KB, 512 KB or 1 MB";
            return 413;
        }
    }
    static std::atomic<bool> receiving{false};
    if (receiving.exchange(true)) {
        *why = "another upload is running";
        return 409;
    }
    struct Release {
        ~Release() { receiving = false; }
    } release;
    if (upload->request.expectContinue)
        (void)network::Send(connection, std::string_view("HTTP/1.1 100 Continue\r\n\r\n"), nullptr, 5s);
    size_t length = static_cast<size_t>(upload->request.length);
    std::vector<uint8_t> image(length);
    size_t done = std::min(rest.size(), length);
    std::copy_n(rest.begin(), done, image.begin());
    while (done < length) {
        size_t received = 0;
        if (!ReceiveSome(connection, std::span(reinterpret_cast<char *>(image.data()) + done, std::min<size_t>(length - done, 0x8000)), &received)) {
            std::printf("OMOS: web: upload cut off after %zu of %zu bytes\n", done, length);
            return -1;
        }
        done += received;
    }
    if (std::all_of(image.begin(), image.end(), [](uint8_t byte) { return byte == 0xFF; })) {
        *why = "this image is empty: every byte is FF";
        return 400;
    }
    if (std::string want = upload->request.Get("sha256"); !want.empty()) {
        char hex[65];
        banks::FormatHash(banks::Sha256(image).data(), 32, hex);
        std::transform(want.begin(), want.end(), want.begin(), [](char c) { return c >= 'A' && c <= 'F' ? static_cast<char>(c + 32) : c; });
        if (want != hex) {
            *why = "the SHA-256 does not match: the file is damaged, or not the one it belongs to";
            return 400;
        }
    }
    upload->image = std::move(image);
    return 0;
}

void Serve(network::TcpConnection &connection, const network::Endpoint &peer)
{
    std::string head;
    char buffer[1460];
    size_t end;
    while ((end = head.find("\r\n\r\n")) == std::string::npos) {
        size_t received = 0;
        if (head.size() > http::MAX_HEAD) {
            Respond(connection, 431, "text/plain", "the request is too long");
            return;
        }
        if (!ReceiveSome(connection, buffer, &received))
            return;
        head.append(buffer, received);
    }
    std::string rest = head.substr(end + 4);
    head.resize(end + 4);
    Command asked;
    asked.peer = network::FormatAddress(peer.address);
    http::Request &request = asked.request;
    int refused = http::Parse(head, &request);
    bool changes = request.method != "GET";
    if (refused == 0)
        refused = http::CheckOrigin(request, GetStatus().address, changes);
    if (refused != 0) {
        std::printf("OMOS: web: refused with %d\n", refused);
        Respond(connection, refused, "text/plain", refused == 403 ? "open this page by the console's address" : http::StatusText(refused));
        return;
    }
    if (!changes) {
        if (request.path == "/") {
            Respond(connection, 200, "text/html", WEB_PAGE);
        } else if (request.path == "/api/state") {
            std::string text;
            {
                std::scoped_lock held(lock);
                text = state;
            }
            Respond(connection, 200, "application/json", text);
        } else {
            Respond(connection, 404, "text/plain", "there is nothing here");
        }
        return;
    }
    if (request.method != "POST") {
        Respond(connection, 405, "text/plain", "only GET and POST");
        return;
    }
    static constexpr const char *COMMANDS[] = {"/api/upload", "/api/pick", "/api/apply", "/api/cancel", "/api/erase", "/api/rename", "/api/autoboot", "/api/stay"};
    if (std::none_of(std::begin(COMMANDS), std::end(COMMANDS), [&](const char *path) { return request.path == path; })) {
        Respond(connection, 404, "text/plain", "there is nothing here");
        return;
    }
    if (request.path == "/api/upload") {
        std::string why;
        if (int code = ReceiveImage(connection, rest, &asked, &why); code != 0) {
            if (code > 0)
                Respond(connection, code, "text/plain", why);
            return;
        }
    }
    Answer given = Ask(std::move(asked));
    Respond(connection, given.status, given.status < 300 ? "application/json" : "text/plain", given.body);
}

// Takes one connection, when one comes within SLICE, and gives it a thread.
void AcceptOne(network::TcpListener &listener)
{
    if (connections >= MAX_CONNECTIONS) {
        std::this_thread::sleep_for(20ms);
        return;
    }
    auto connection = std::make_shared<network::TcpConnection>();
    network::Endpoint peer{};
    if (network::Accept(listener, *connection, &peer, SLICE) != network::Result::SUCCESS)
        return;
    connections++;
    std::thread([connection, peer] {
        Serve(*connection, peer);
        network::Close(*connection);
        connections--;
    }).detach();
}

// --- The network's thread

void ShowAddresses(const char *source)
{
    network::InterfaceAddresses now = network::GetAddresses();
    auto text = [](network::Ipv4Address address) { return address == network::ANY_ADDRESS ? std::string() : network::FormatAddress(address); };
    std::scoped_lock held(lock);
    status.link = now.linkUp ? Link::UP : Link::NO_CABLE;
    status.source = source;
    status.address = text(now.address);
    status.mask = text(now.subnetMask);
    status.gateway = text(now.gateway);
    status.dns1 = text(now.primaryDns);
    status.dns2 = text(now.secondaryDns);
}

// Runs the network with one set of settings, until they change or OMOS stops.
void RunWith(settings::Network own, unsigned from)
{
    const char *source = "";
    network::Ipv4Settings chosen = ChooseAddress(own, &source);
    network::InitializeResult started = network::Initialize(&chosen);
    if (started != network::InitializeResult::SUCCESS) {
        std::printf("OMOS: net: %s\n", network::DescribeInitializeResult(started));
        std::unique_lock held(lock);
        status.link = Link::NO_ADDRESS;
        changed.wait_for(held, 2s, [&] { return stopping || generation != from; });
        return;
    }
    ShowAddresses(source);
    std::printf("OMOS: net: address %s (%s)\n", GetStatus().address.c_str(), source);
    network::TcpListener listener;
    Clock::time_point nextClock = Clock::now(), nextLook = Clock::now();
    while (!stopping) {
        {
            std::scoped_lock held(lock);
            settings::Network now = wanted;
            now.webServer = own.webServer;
            if (generation != from && now != own)
                break;  // another address or time server: from the start
            own.webServer = wanted.webServer;
            from = generation;
            if (clockAsked) {
                clockAsked = false;
                status.clock = ClockState::WAITING;
                nextClock = Clock::now();
            }
        }
        if (own.webServer != listener.IsOpen()) {
            if (!own.webServer)
                network::Close(listener);
            bool open = own.webServer && network::Listen(listener, 80, MAX_CONNECTIONS) == network::Result::SUCCESS;
            std::printf("OMOS: web: %s\n", open ? "on" : own.webServer ? "port 80 did not open" : "off");
            std::scoped_lock held(lock);
            status.serving = open;
        }
        if (nextClock != Clock::time_point::max() && Clock::now() >= nextClock) {
            // On a thread of its own: a name that is looked up in vain must not keep the page waiting.
            static std::atomic<bool> asking{false};
            nextClock = Clock::time_point::max();
            if (!asking.exchange(true)) {
                connections++;  // the network does not stop under it
                std::thread([own] {
                    SetClock(own);
                    asking = false;
                    connections--;
                }).detach();
            }
        }
        if (Clock::now() >= nextLook) {
            nextLook = Clock::now() + 1s;
            ShowAddresses(source);
            if (nextClock == Clock::time_point::max() && GetStatus().clock == ClockState::FAILED)
                nextClock = Clock::now() + CLOCK_RETRY;
        }
        if (listener.IsOpen()) {
            AcceptOne(listener);
        } else {
            std::unique_lock held(lock);
            changed.wait_for(held, SLICE);
        }
    }
    closing = true;
    changed.notify_all();
    network::Close(listener);
    {
        std::scoped_lock held(lock);
        status.serving = false;
        status.link = Link::STARTING;
    }
    while (connections > 0)
        std::this_thread::sleep_for(10ms);
    network::Shutdown(true);
    closing = false;
}

void Run()
{
    while (!stopping) {
        settings::Network own;
        unsigned from;
        {
            std::scoped_lock held(lock);
            own = wanted;
            from = generation;
        }
        RunWith(own, from);
    }
    std::scoped_lock held(lock);
    finished = true;
    changed.notify_all();
}

}  // namespace

void Start(const settings::Network &network)
{
    {
        std::scoped_lock held(lock);
        wanted = network;
        status.timeServer = network.timeServer[0] != 0 ? network.timeServer.data() : sntp::DEFAULT_SERVER;
    }
    std::thread(Run).detach();
}

void Apply(const settings::Network &network)
{
    std::scoped_lock held(lock);
    if (network == wanted)
        return;
    wanted = network;
    generation++;
    changed.notify_all();
}

void SetClockNow()
{
    std::scoped_lock held(lock);
    clockAsked = true;
    status.clock = ClockState::WAITING;
    changed.notify_all();
}

void Stop()
{
    std::unique_lock held(lock);
    stopping = true;
    busy = "the console restarts";
    changed.notify_all();
    bool ended = changed.wait_for(held, 1s, [] { return finished; });
    std::printf("OMOS: net: %s\n", ended ? "stopped" : "still stopping: left to the restart");
}

Status GetStatus()
{
    std::scoped_lock held(lock);
    return status;
}

void Publish(std::string newState, std::string newBusy, std::vector<uint32_t> uploadSizes)
{
    std::scoped_lock held(lock);
    state = std::move(newState);
    busy = std::move(newBusy);
    sizes = std::move(uploadSizes);
}

std::optional<Command> Take()
{
    std::scoped_lock held(lock);
    if (turn != Turn::ASKED)
        return std::nullopt;
    turn = Turn::TAKEN;
    return std::move(command);
}

void Reply(Answer given)
{
    std::scoped_lock held(lock);
    if (turn != Turn::TAKEN)
        return;  // the browser's connection gave up
    answer = std::move(given);
    turn = Turn::ANSWERED;
    changed.notify_all();
}

}  // namespace omos::net
