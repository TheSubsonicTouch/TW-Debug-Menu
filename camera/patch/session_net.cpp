// session_net.cpp - UDP and the poll thread behind the Session panel.
//
// See session_net.h. The shape is small on purpose: one socket, one thread, one mutex, and
// the protocol itself in session_core.cpp where it can be tested without a network.
//
//   host   bind(port). On every HELLO, check the id and password, add or refresh the member,
//          answer ACK, and send STATE to every member. Every tick, also send STATE to the
//          roster so a joiner's panel and map refresh even when nothing was asked.
//   join   ephemeral socket. Every tick until an ACK/STATE arrives, send HELLO to the address
//          the panel was given. A refusal is reported once and stops the retries; a silence
//          keeps trying, because the host may have started the game after us.
//
// Both sides time a member out after a few missed seconds, so a player who alt-F4s falls off
// the roster instead of sitting there as a ghost rival.
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "session_net.h"

#pragma comment(lib, "ws2_32.lib")

namespace tw {
namespace session {
namespace {

const unsigned kTickMs = 250;
const unsigned kStateEveryMs = 1000;
const unsigned kMemberTimeoutMs = 12000;
const unsigned kRetryHelloMs = 1000;
const int kSocketTimeoutMs = 50;

struct Member {
    Peer peer;
    sockaddr_in addr{};
    unsigned last_hello_ms = 0;
};

void CloseSocket();      // defined below the packet handlers that use it

std::mutex g_lock;
SOCKET g_sock = INVALID_SOCKET;
std::thread g_thread;
bool g_thread_running = false;
bool g_net_up = false;

Status g_status;
Peer g_self;
std::vector<Member> g_members;      // host side: the roster
sockaddr_in g_join_addr{};          // join side: where the host is
unsigned g_tick = 0;                // milliseconds since the thread started
unsigned g_last_state_ms = 0;
unsigned g_last_hello_ms = 0;
unsigned g_roster_version = 0;

unsigned NowMs() {
    using namespace std::chrono;
    static const steady_clock::time_point start = steady_clock::now();
    return static_cast<unsigned>(
        duration_cast<milliseconds>(steady_clock::now() - start).count());
}

std::string AddressOf(const sockaddr_in& addr) {
    char ip[64] = { 0 };
    inet_ntop(AF_INET, const_cast<in_addr*>(&addr.sin_addr), ip, sizeof ip);
    char buf[96];
    std::snprintf(buf, sizeof buf, "%s:%u", ip, static_cast<unsigned>(ntohs(addr.sin_port)));
    return buf;
}

// "1.2.3.4" or "1.2.3.4:27700" -> a sockaddr. A bare address gets the default port.
bool Resolve(const std::string& text, sockaddr_in& out) {
    std::string host = text;
    unsigned port = kDefaultPort;
    const std::size_t colon = text.rfind(':');
    if (colon != std::string::npos) {
        host = text.substr(0, colon);
        port = static_cast<unsigned>(std::atoi(text.c_str() + colon + 1));
        if (port == 0 || port > 65535) port = kDefaultPort;
    }
    if (host.empty()) return false;
    std::memset(&out, 0, sizeof out);
    out.sin_family = AF_INET;
    out.sin_port = htons(static_cast<unsigned short>(port));
    if (inet_pton(AF_INET, host.c_str(), &out.sin_addr) == 1) return true;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* found = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &found) != 0 || !found) return false;
    out.sin_addr = reinterpret_cast<sockaddr_in*>(found->ai_addr)->sin_addr;
    freeaddrinfo(found);
    return true;
}

void SendTo(const std::string& text, const sockaddr_in& to) {
    if (g_sock == INVALID_SOCKET) return;
    sendto(g_sock, text.data(), static_cast<int>(text.size()), 0,
           reinterpret_cast<const sockaddr*>(&to), sizeof to);
}

Peer SelfWithIdentity() {
    Peer self = g_self;                       // under the lock by the caller
    self.name = self.name.empty() ? std::string("Player") : self.name;
    return self;
}

void PushRosterLocked() {
    // The panel's roster: the host first (when hosting), then the members by name.
    g_status.roster.clear();
    Peer host = SelfWithIdentity();
    host.address = std::string("host");
    g_status.roster.push_back(host);
    std::vector<Peer> others;
    for (const Member& m : g_members) others.push_back(m.peer);
    std::sort(others.begin(), others.end(),
              [](const Peer& a, const Peer& b) { return a.name < b.name; });
    for (const Peer& p : others) g_status.roster.push_back(p);
    g_status.peers = static_cast<unsigned>(g_status.roster.size());
    ++g_roster_version;
}

void SendStateLocked() {
    StatePacket packet;
    packet.session_id = g_status.session_id;
    packet.host_name = SelfWithIdentity().name;
    Peer host = SelfWithIdentity();
    host.name = host.name + " (host)";
    packet.members.push_back(host);
    for (const Member& m : g_members) packet.members.push_back(m.peer);
    const std::string text = Encode(packet);
    for (const Member& m : g_members) SendTo(text, m.addr);
}

void HandleHello(const std::string& text, const sockaddr_in& from) {
    HelloPacket hello;
    Type type;
    if (!Decode(text, type, hello)) return;
    {
        std::lock_guard<std::mutex> guard(g_lock);
        if (!g_status.hosting) return;
        AckPacket ack;
        ack.session_id = g_status.session_id;
        if (hello.session_id != g_status.session_id) return;      // not for us: stay quiet
        if (g_members.size() >= kMaxMembers - 1) {
            ack.ok = false;
            ack.reason = "session full";
            SendTo(Encode(ack), from);
            return;
        }
        if (!g_status.password.empty() && hello.password != g_status.password) {
            ack.ok = false;
            ack.reason = "wrong password";
            SendTo(Encode(ack), from);
            g_status.message = "a player was refused: wrong password";
            return;
        }
        // An existing member re-HELLOs every second; refresh it in place, keeping its index
        // so the roster order does not jump around.
        const std::string member_id = RivalId(hello.self.session_uuid, hello.name);
        Member* existing = nullptr;
        for (Member& m : g_members) {
            if (m.peer.session_uuid == member_id) existing = &m;
            else if (m.addr.sin_addr.s_addr == from.sin_addr.s_addr &&
                     m.addr.sin_port == from.sin_port) existing = &m;
        }
        if (!existing) {
            Member member;
            member.addr = from;
            member.peer.name = hello.name;
            member.peer.session_uuid = member_id;
            member.peer.address = AddressOf(from);
            existing = &g_members.emplace_back(member);
            g_status.message = hello.name + " joined";
            PushRosterLocked();
        }
        existing->last_hello_ms = g_tick;
        existing->addr = from;
        // What the member published this second: its name and what is on its turf. A member
        // that built a racket while in the session has it on the next HELLO, so the host's
        // map catches up the same way a Face change does.
        if (!hello.self.turf.empty() || hello.self.face || hello.self.level)
            existing->peer = hello.self;
        existing->peer.name = hello.name;
        existing->peer.session_uuid = member_id;
        existing->peer.address = AddressOf(from);
        ack.ok = true;
        SendTo(Encode(ack), from);
        SendStateLocked();
    }
}

void HandleAck(const std::string& text) {
    AckPacket ack;
    Type type;
    if (!Decode(text, type, ack)) return;
    std::lock_guard<std::mutex> guard(g_lock);
    if (g_status.hosting) return;
    if (!g_status.joined || ack.session_id != g_status.session_id) return;
    if (ack.ok) {
        g_status.message = "connected";
    } else {
        g_status.joined = false;                 // stop the retries
        CloseSocket();
        g_status.message = ack.reason.empty() ? "refused" : ack.reason;
        ++g_roster_version;
    }
}

void HandleState(const std::string& text) {
    StatePacket state;
    Type type;
    if (!Decode(text, type, state)) return;
    std::lock_guard<std::mutex> guard(g_lock);
    if (g_status.hosting) return;
    if (!g_status.joined) return;
    if (!g_status.session_id.empty() && state.session_id != g_status.session_id) return;
    g_status.session_id = state.session_id;
    g_status.roster = state.members;
    g_status.peers = static_cast<unsigned>(state.members.size());
    g_status.message = "connected";
    ++g_roster_version;
}

void HostTick() {
    std::lock_guard<std::mutex> guard(g_lock);
    if (!g_status.hosting) return;
    // fall a silent member off the roster
    bool dropped = false;
    for (std::size_t i = 0; i < g_members.size();) {
        if (g_tick - g_members[i].last_hello_ms > kMemberTimeoutMs) {
            g_status.message = g_members[i].peer.name + " left";
            g_members.erase(g_members.begin() + i);
            dropped = true;
        } else {
            ++i;
        }
    }
    if (dropped) PushRosterLocked();
    g_status.peers = static_cast<unsigned>(g_members.size()) + 1;
    if (g_tick - g_last_state_ms >= kStateEveryMs) {
        g_last_state_ms = g_tick;
        SendStateLocked();
    }
}

void JoinTick() {
    {
        std::lock_guard<std::mutex> guard(g_lock);
        if (g_status.hosting || !g_status.joined) return;
        if (g_tick - g_last_hello_ms < kRetryHelloMs) return;
        g_last_hello_ms = g_tick;
        HelloPacket hello;
        hello.session_id = g_status.session_id;
        hello.password = g_status.password;
        hello.self = SelfWithIdentity();
        hello.name = hello.self.name;
        // The host serves the map, so this is the only place this player's turf can reach
        // it: every HELLO carries it, so a racket built mid-session shows up within a second.
        hello.self.session_uuid = g_self.session_uuid;
        const std::string text = Encode(hello);
        SendTo(text, g_join_addr);
    }
}

void ThreadMain() {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::lock_guard<std::mutex> guard(g_lock);
        g_status.message = "winsock did not start";
        return;
    }
    {
        std::lock_guard<std::mutex> guard(g_lock);
        g_net_up = true;
    }
    char buffer[2048];
    while (true) {
        {
            std::lock_guard<std::mutex> guard(g_lock);
            g_tick = NowMs();
        }
        SOCKET sock;
        {
            std::lock_guard<std::mutex> guard(g_lock);
            sock = g_sock;
        }
        if (sock != INVALID_SOCKET) {
            sockaddr_in from{};
            int from_len = sizeof from;
            const int n = recvfrom(sock, buffer, sizeof buffer - 1, 0,
                                   reinterpret_cast<sockaddr*>(&from), &from_len);
            if (n > 0) {
                buffer[n] = 0;
                const std::string text(buffer, static_cast<std::size_t>(n));
                Type type;
                if (PeekType(text, type)) {
                    switch (type) {
                    case Type::Hello: HandleHello(text, from); break;
                    case Type::Ack: HandleAck(text); break;
                    case Type::State: HandleState(text); break;
                    }
                }
            }
        }
        HostTick();
        JoinTick();
        std::this_thread::sleep_for(std::chrono::milliseconds(kTickMs));
    }
    WSACleanup();
}

bool OpenSocket(unsigned bind_port) {
    if (g_sock != INVALID_SOCKET) return true;
    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) return false;
    int timeout = kSocketTimeoutMs;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout),
               sizeof timeout);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<unsigned short>(bind_port));
    if (bind(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof addr) != 0) {
        closesocket(sock);
        return false;
    }
    g_sock = sock;
    return true;
}

void CloseSocket() {
    if (g_sock != INVALID_SOCKET) {
        closesocket(g_sock);
        g_sock = INVALID_SOCKET;
    }
}

}  // namespace

// ---- the API the menu uses --------------------------------------------------------

void NetStart() {
    std::lock_guard<std::mutex> guard(g_lock);
    if (g_thread_running) return;
    g_thread_running = true;
    g_thread = std::thread(ThreadMain);
    g_thread.detach();
}

void SetIdentity(const Peer& self) {
    std::lock_guard<std::mutex> guard(g_lock);
    const std::string name = g_self.name;
    g_self = self;
    if (name != self.name && (g_status.hosting || g_status.joined)) ++g_roster_version;
}

const Peer NetSelf() {
    std::lock_guard<std::mutex> guard(g_lock);
    return g_self;
}

bool Host(Status& status, unsigned port, std::string& error) {
    {
        std::lock_guard<std::mutex> guard(g_lock);
        CloseSocket();
        g_members.clear();
        if (!OpenSocket(port ? port : kDefaultPort)) {
            error = "port " + std::to_string(port ? port : kDefaultPort) +
                    " is busy - is another session or the game's own server on it?";
            return false;
        }
        if (!ValidSessionId(status.session_id)) status.session_id = NewSessionId(NowMs());
        if (!ValidPassword(status.password)) status.password.clear();
        g_status.hosting = true;
        g_status.joined = false;
        g_status.session_id = status.session_id;
        g_status.password = status.password;
        g_status.peers = 1;
        g_status.host_address.clear();
        g_status.message = "hosting on port " + std::to_string(port ? port : kDefaultPort);
        g_last_state_ms = 0;
        PushRosterLocked();
    }
    status.hosting = true;
    status.joined = false;
    status.peers = 1;
    status.message = "hosting on port " + std::to_string(port ? port : kDefaultPort);
    error.clear();
    return true;
}

bool Join(Status& status, const std::string& address, std::string& error) {
    if (!ValidSessionId(status.session_id)) {
        error = "the Session ID must be six digits";
        return false;
    }
    if (!ValidPassword(status.password)) {
        error = "the Password must be four digits (or empty if the host set none)";
        return false;
    }
    {
        std::lock_guard<std::mutex> guard(g_lock);
        if (!Resolve(address, g_join_addr)) {
            error = "could not read the host address";
            return false;
        }
        CloseSocket();
        if (!OpenSocket(0)) {                  // ephemeral port; the host answers here
            error = "could not open a socket";
            return false;
        }
        g_members.clear();
        g_status.hosting = false;
        g_status.joined = true;
        g_status.host_address = address;
        g_status.session_id = status.session_id;
        g_status.password = status.password;
        g_status.roster.clear();
        g_status.peers = 0;
        g_status.message = "looking for " + status.session_id + "...";
        g_last_hello_ms = 0;
        ++g_roster_version;
    }
    status.joined = true;
    status.hosting = false;
    status.host_address = address;
    status.message = "looking for " + status.session_id + "...";
    error.clear();
    return true;
}

void Leave(Status& status) {
    {
        std::lock_guard<std::mutex> guard(g_lock);
        g_status.hosting = false;
        g_status.joined = false;
        g_status.password.clear();
        g_status.roster.clear();
        g_status.peers = 1;
        g_status.message = "left the session";
        g_members.clear();
        CloseSocket();
        ++g_roster_version;
    }
    status.hosting = false;
    status.joined = false;
    status.roster.clear();
    status.peers = 1;
    status.message = "left the session";
}

Status StatusNet() {
    std::lock_guard<std::mutex> guard(g_lock);
    Status copy = g_status;
    if (copy.roster.empty() && (copy.hosting || copy.joined)) {
        Peer self = SelfWithIdentity();
        copy.roster.push_back(self);
        copy.peers = 1;
    }
    return copy;
}

bool InSession() {
    std::lock_guard<std::mutex> guard(g_lock);
    return g_status.hosting || g_status.joined;
}

bool RosterChanged(unsigned& seen) {
    std::lock_guard<std::mutex> guard(g_lock);
    if (seen == g_roster_version) return false;
    seen = g_roster_version;
    return true;
}

std::vector<Peer> NetPeers() {
    std::lock_guard<std::mutex> guard(g_lock);
    std::vector<Peer> out;
    if (g_status.hosting) {
        for (const Member& m : g_members) out.push_back(m.peer);
    } else {
        for (std::size_t i = 1; i < g_status.roster.size(); ++i)  // [0] is the host
            out.push_back(g_status.roster[i]);
    }
    return out;
}

bool IsSessionRival(const std::string& player_data_id) {
    std::lock_guard<std::mutex> guard(g_lock);
    for (const Peer& peer : g_status.roster)
        if (!peer.session_uuid.empty() && player_data_id == peer.session_uuid) return true;
    for (const Member& m : g_members)
        if (m.peer.session_uuid == player_data_id) return true;
    return false;
}

}  // namespace session
}  // namespace tw
