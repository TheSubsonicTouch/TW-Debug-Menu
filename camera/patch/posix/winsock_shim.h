// winsock_shim.h - just enough Winsock for session_net.cpp to run on this machine.
//
// Not a port: the real camera/patch/session_net.cpp is compiled unchanged, with only the
// Windows spellings mapped onto the POSIX calls, so the host half of a session can be
// exercised across a real UDP socket here. camera/tools/run_tests.py builds that as the
// "session over a socket" binary; it is the one test that proves a HELLO and a published
// turf actually cross a network, which no amount of in-process packet encoding does.
#pragma once

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>

typedef int SOCKET;
#define INVALID_SOCKET (-1)

typedef int WSADATA;
#define MAKEWORD(a, b) (((a) << 8) | (b))

static inline int WSAStartup(int, WSADATA*) { return 0; }
static inline int WSACleanup() { return 0; }

static inline int posix_closesocket(SOCKET s) { return close(s); }
static inline int posix_setsockopt(SOCKET s, int level, int name, const void* value, int len) {
    return setsockopt(s, level, name, value, static_cast<socklen_t>(len));
}
static inline int posix_bind(SOCKET s, const sockaddr* addr, int len) {
    return bind(s, addr, static_cast<socklen_t>(len));
}
static inline int posix_sendto(SOCKET s, const char* data, int len, int flags, const sockaddr* to,
                               int tolen) {
    return static_cast<int>(
        sendto(s, data, static_cast<std::size_t>(len), flags, to, static_cast<socklen_t>(tolen)));
}
static inline int posix_recvfrom(SOCKET s, char* buffer, int len, int flags, sockaddr* from,
                                 int* fromlen) {
    socklen_t in_len = fromlen ? static_cast<socklen_t>(*fromlen) : 0;
    const int n =
        static_cast<int>(recvfrom(s, buffer, static_cast<std::size_t>(len), flags, from, &in_len));
    if (fromlen) *fromlen = static_cast<int>(in_len);
    return n;
}
static inline bool posix_inet_pton(int family, const char* text, void* out) {
    return inet_pton(family, text, out) == 1;
}
static inline const char* posix_inet_ntop(int family, const void* addr, char* out, int len) {
    return inet_ntop(family, addr, out, static_cast<socklen_t>(len));
}
static inline int posix_getaddrinfo(const char* node, const char* service, const addrinfo* hints,
                                    addrinfo** out) {
    return getaddrinfo(node, service, hints, out);
}

// (bind is not mapped: a macro named bind shadows std::bind inside <functional>. The one
// call site in session_net.cpp names posix_bind directly, which run_tests.py substitutes.)
#define closesocket(s) posix_closesocket(s)
#define setsockopt(s, level, name, value, len) posix_setsockopt(s, level, name, value, len)
#define sendto(s, data, len, flags, to, tolen) posix_sendto(s, data, len, flags, to, tolen)
#define recvfrom(s, buffer, len, flags, from, fromlen) \
    posix_recvfrom(s, buffer, len, flags, from, fromlen)
#define inet_pton(family, text, out) posix_inet_pton(family, text, out)
#define inet_ntop(family, addr, out, len) posix_inet_ntop(family, addr, out, len)
#define getaddrinfo(node, service, hints, out) posix_getaddrinfo(node, service, hints, out)
