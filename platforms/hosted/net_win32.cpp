// Winsock networking: desktop Windows and UWP (the Winsock calls used here are available in both).
#include "wiistero/spi/platform_cxx.hpp"

#include <mutex>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

namespace wiistero_spi {

namespace {
std::mutex gNetMutex;
int gNetRefs = 0;

bool wouldBlock(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
} // namespace

bool networkInit() {
    std::lock_guard<std::mutex> lock(gNetMutex);
    if (gNetRefs == 0) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    }
    gNetRefs++;
    return true;
}

void networkShutdown() {
    std::lock_guard<std::mutex> lock(gNetMutex);
    if (gNetRefs > 0 && --gNetRefs == 0) WSACleanup();
}

bool connectTcp(const std::string& host, uint16_t port, uint32_t timeoutMs, intptr_t& sock, std::string& error) {
    addrinfo hints;
    std::memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    char portStr[8];
    std::snprintf(portStr, sizeof portStr, "%u", port);
    int rc = getaddrinfo(host.c_str(), portStr, &hints, &res);
    if (rc != 0 || !res) {
        error = "DNS resolution failed for " + host;
        return false;
    }
    for (addrinfo* ai = res; ai; ai = ai->ai_next) {
        SOCKET s = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET) continue;
        u_long nonBlocking = 1;
        ioctlsocket(s, FIONBIO, &nonBlocking);
        int c = ::connect(s, ai->ai_addr, static_cast<int>(ai->ai_addrlen));
        bool ok = c == 0;
        if (!ok && wouldBlock(WSAGetLastError())) {
            fd_set wfds, efds;
            FD_ZERO(&wfds);
            FD_ZERO(&efds);
            FD_SET(s, &wfds);
            FD_SET(s, &efds);
            timeval tv;
            tv.tv_sec = static_cast<long>(timeoutMs / 1000);
            tv.tv_usec = static_cast<long>((timeoutMs % 1000) * 1000);
            int sel = ::select(0, nullptr, &wfds, &efds, &tv);
            if (sel > 0 && FD_ISSET(s, &wfds)) {
                int soerr = 0;
                int len = sizeof soerr;
                getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soerr), &len);
                ok = soerr == 0;
            }
        }
        if (ok) {
            int one = 1;
            setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof one);
            sock = static_cast<intptr_t>(s);
            freeaddrinfo(res);
            return true;
        }
        closesocket(s);
    }
    freeaddrinfo(res);
    error = "TCP connect failed to " + host;
    return false;
}

int sockSend(intptr_t sock, const uint8_t* data, size_t len) {
    int n = ::send(static_cast<SOCKET>(sock), reinterpret_cast<const char*>(data), static_cast<int>(len), 0);
    if (n >= 0) return n;
    return wouldBlock(WSAGetLastError()) ? kWouldBlock : kSockError;
}

int sockRecv(intptr_t sock, uint8_t* buf, size_t cap) {
    int n = ::recv(static_cast<SOCKET>(sock), reinterpret_cast<char*>(buf), static_cast<int>(cap), 0);
    if (n >= 0) return n;
    return wouldBlock(WSAGetLastError()) ? kWouldBlock : kSockError;
}

void sockClose(intptr_t sock) { closesocket(static_cast<SOCKET>(sock)); }

} // namespace wiistero_spi
