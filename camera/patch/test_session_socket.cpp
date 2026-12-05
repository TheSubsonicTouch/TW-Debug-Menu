// test_session_socket.cpp - a session across a real UDP socket.
//
// The real session_net.cpp runs here (compiled against posix/winsock_shim.h), and datagrams
// go to it over the loopback the way another machine's would. What this proves, and the
// in-process tests cannot: a HELLO is accepted, the joiner's *published turf* reaches the
// host's roster - that is the piece that makes a raid on a friend their real gang - a wrong
// password is refused by name, junk does not stop the port, and leaving gives it back.
//
//     python camera/tools/run_tests.py
//
// The port is chosen per run (27711 + the process id % 1000) so two runs on one machine, or
// a rerun right after a failed one, do not collide.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

#include <unistd.h>

#include "posix/winsock_shim.h"

// session_net.cpp is compiled from the repository by run_tests.py, which renames its one
// bind() call to posix_bind() - a macro named bind would shadow std::bind in <functional>.
// The socket code above is otherwise untouched.

#include "session_core.h"
#include "session_net.h"

using namespace tw::session;

static int g_fail = 0;
static void check(bool ok, const char* what, const std::string& detail = "") {
    std::printf("%s  %-46s %s\n", ok ? "ok  " : "FAIL", what, detail.c_str());
    if (!ok) ++g_fail;
}

int main() {
    NetStart();
    Peer self;
    self.name = "Kai";
    self.session_uuid = "1001";
    self.face = 4200;
    self.level = 12;
    // the turf the host itself is raiding from: two sites
    self.turf = EncodeTurf({ Site{ 0, "518436766349603219", 3 },
                             Site{ 1, "657586769918417613", 2 } });
    self.turf_points = 2;
    SetIdentity(self);

    Status s;
    s.session_id = "123456";
    s.password = "1234";
    std::string err;
    const unsigned port = 27711u + static_cast<unsigned>(getpid() % 1000);
    if (!Host(s, port, err)) { std::printf("host: %s\n", err.c_str()); return 1; }
    check(true, "hosting", s.session_id);

    const int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(static_cast<unsigned short>(port));
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    timeval tv{3, 0};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);

    // ---- a joiner with a real turf of its own ----
    HelloPacket hello;
    hello.session_id = "123456";
    hello.password = "1234";
    hello.name = "Rex";
    hello.self.name = "Rex";
    hello.self.session_uuid = "970509";
    hello.self.face = 900;
    hello.self.level = 4;
    hello.self.turf = EncodeTurf({ Site{ 4, "681339054293160616", 5 } });
    hello.self.turf_points = 1;
    const std::string text = Encode(hello);
    sendto(sock, text.data(), static_cast<int>(text.size()), 0,
           reinterpret_cast<const sockaddr*>(&to), sizeof to);

    bool accepted = false;
    char buf[2048];
    for (int i = 0; i < 5 && !accepted; ++i) {
        const int n = static_cast<int>(recvfrom(sock, buf, sizeof buf, 0, nullptr, nullptr));
        if (n <= 0) break;
        Type type;
        AckPacket ack;
        if (Decode(std::string(buf, static_cast<std::size_t>(n)), type, ack) && type == Type::Ack)
            accepted = ack.ok;
    }
    check(accepted, "a HELLO is accepted");

    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const Status now = StatusNet();
    check(now.peers == 2, "the roster is 2", std::to_string(now.peers));
    const std::vector<Peer> rivals = NetPeers();
    check(rivals.size() == 1, "one rival on the host's map", std::to_string(rivals.size()));
    if (!rivals.empty()) {
        const Peer& rex = rivals[0];
        check(rex.name == "Rex", "the rival is Rex", rex.name);
        check(rex.face == 900 && rex.level == 4, "with its own Face and level",
              std::to_string(rex.face) + "/" + std::to_string(rex.level));
        // THE important one: the joiner's turf, not a placeholder
        const std::vector<Site> sites = DecodeTurf(rex.turf);
        check(sites.size() == 1, "the rival published its turf", std::to_string(sites.size()));
        if (!sites.empty()) {
            check(sites[0].racket_uid == "681339054293160616" && sites[0].level == 5,
                  "the racket is the one it built",
                  sites[0].racket_uid + " @ " + std::to_string(sites[0].level));
        }
        // the id the host keys it by is RivalId of the joiner's own profile id ("970509"),
        // which is the number the joiner itself writes as that rival's id in its own file
        check(rex.session_uuid == RivalId("970509", "Rex"),
              "and the host keys it by the shared rival id", rex.session_uuid);
    }

    // ---- a wrong password ----
    hello.password = "9999";
    hello.name = "Mal";
    const std::string bad = Encode(hello);
    sendto(sock, bad.data(), static_cast<int>(bad.size()), 0,
           reinterpret_cast<const sockaddr*>(&to), sizeof to);
    bool refused = false;
    for (int i = 0; i < 5 && !refused; ++i) {
        const int n = static_cast<int>(recvfrom(sock, buf, sizeof buf, 0, nullptr, nullptr));
        if (n <= 0) break;
        Type type;
        AckPacket ack;
        if (Decode(std::string(buf, static_cast<std::size_t>(n)), type, ack) && type == Type::Ack &&
            !ack.ok) {
            refused = true;
            check(ack.reason == "wrong password", "the refusal says why", ack.reason);
        }
    }
    check(refused, "a wrong password is refused");

    // ---- junk, then a valid HELLO again ----
    const char* junk = "GET / HTTP/1.1\r\n\r\n";
    sendto(sock, junk, static_cast<int>(std::strlen(junk)), 0,
           reinterpret_cast<const sockaddr*>(&to), sizeof to);
    hello.password = "1234";
    hello.name = "Rex";
    const std::string again = Encode(hello);
    sendto(sock, again.data(), static_cast<int>(again.size()), 0,
           reinterpret_cast<const sockaddr*>(&to), sizeof to);
    bool alive = false;
    for (int i = 0; i < 5 && !alive; ++i) {
        const int n = static_cast<int>(recvfrom(sock, buf, sizeof buf, 0, nullptr, nullptr));
        if (n > 0) alive = true;
    }
    check(alive, "junk did not stop the port");

    // ---- leaving ----
    Leave(s);
    check(!InSession(), "leaving ends the session");
    check(NetPeers().empty(), "and the rivals go with it");
    close(sock);
    std::printf("\n%s\n", g_fail ? "FAILURES" : "all checks passed");
    return g_fail ? 1 : 0;
}
