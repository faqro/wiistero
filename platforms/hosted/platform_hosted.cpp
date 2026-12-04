// Hosted platform: Windows, macOS, Linux and other POSIX hosts, on every CPU architecture.
#include "wiistero/spi/platform_cxx.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace wiistero_spi {

namespace {
std::mutex gNetMutex;
int gNetRefs = 0;

#if defined(_WIN32)
using NativeSock = SOCKET;
const NativeSock kBad = INVALID_SOCKET;
inline int lastErr() { return WSAGetLastError(); }
inline bool wouldBlock(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
inline void closeNative(NativeSock s) { closesocket(s); }
inline void setNonBlocking(NativeSock s) {
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
}
#else
using NativeSock = int;
const NativeSock kBad = -1;
inline int lastErr() { return errno; }
inline bool wouldBlock(int e) { return e == EWOULDBLOCK || e == EAGAIN || e == EINPROGRESS || e == EINTR; }
inline void closeNative(NativeSock s) { ::close(s); }
inline void setNonBlocking(NativeSock s) {
    int fl = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, fl | O_NONBLOCK);
}
#endif
} // namespace

bool networkInit() {
    std::lock_guard<std::mutex> lock(gNetMutex);
#if defined(_WIN32)
    if (gNetRefs == 0) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    }
#endif
    gNetRefs++;
    return true;
}

void networkShutdown() {
    std::lock_guard<std::mutex> lock(gNetMutex);
    if (gNetRefs > 0 && --gNetRefs == 0) {
#if defined(_WIN32)
        WSACleanup();
#endif
    }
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
        NativeSock s = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == kBad) continue;
        setNonBlocking(s);
        int c = ::connect(s, ai->ai_addr, static_cast<int>(ai->ai_addrlen));
        bool ok = c == 0;
        if (!ok && wouldBlock(lastErr())) {
            fd_set wfds, efds;
            FD_ZERO(&wfds);
            FD_ZERO(&efds);
            FD_SET(s, &wfds);
            FD_SET(s, &efds);
            timeval tv;
            tv.tv_sec = static_cast<long>(timeoutMs / 1000);
            tv.tv_usec = static_cast<long>((timeoutMs % 1000) * 1000);
            int sel = ::select(static_cast<int>(s) + 1, nullptr, &wfds, &efds, &tv);
            if (sel > 0 && FD_ISSET(s, &wfds)) {
                int soerr = 0;
                socklen_t len = sizeof soerr;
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
        closeNative(s);
    }
    freeaddrinfo(res);
    error = "TCP connect failed to " + host;
    return false;
}

int sockSend(intptr_t sock, const uint8_t* data, size_t len) {
    int n = ::send(static_cast<NativeSock>(sock), reinterpret_cast<const char*>(data), static_cast<int>(len), 0);
    if (n >= 0) return n;
    return wouldBlock(lastErr()) ? kWouldBlock : kSockError;
}

int sockRecv(intptr_t sock, uint8_t* buf, size_t cap) {
    int n = ::recv(static_cast<NativeSock>(sock), reinterpret_cast<char*>(buf), static_cast<int>(cap), 0);
    if (n >= 0) return n;
    return wouldBlock(lastErr()) ? kWouldBlock : kSockError;
}

void sockClose(intptr_t sock) { closeNative(static_cast<NativeSock>(sock)); }

size_t gatherEntropy(uint8_t*, size_t) { return 0; } // mbedTLS already uses the OS CSPRNG here

void sleepMs(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

std::string systemCaBundlePem() {
#if defined(_WIN32)
    static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string pem;
    HCERTSTORE store = CertOpenSystemStoreA(0, "ROOT");
    if (!store) return pem;
    PCCERT_CONTEXT ctx = nullptr;
    while ((ctx = CertEnumCertificatesInStore(store, ctx)) != nullptr) {
        pem += "-----BEGIN CERTIFICATE-----\n";
        const BYTE* d = ctx->pbCertEncoded;
        DWORD n = ctx->cbCertEncoded;
        std::string line;
        for (DWORD i = 0; i < n; i += 3) {
            uint32_t v = d[i] << 16;
            if (i + 1 < n) v |= d[i + 1] << 8;
            if (i + 2 < n) v |= d[i + 2];
            line.push_back(b64[(v >> 18) & 63]);
            line.push_back(b64[(v >> 12) & 63]);
            line.push_back(i + 1 < n ? b64[(v >> 6) & 63] : '=');
            line.push_back(i + 2 < n ? b64[v & 63] : '=');
            if (line.size() == 64) {
                pem += line + "\n";
                line.clear();
            }
        }
        if (!line.empty()) pem += line + "\n";
        pem += "-----END CERTIFICATE-----\n";
    }
    CertCloseStore(store, 0);
    return pem;
#else
    static const char* paths[] = {"/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt",
                                  "/etc/ssl/cert.pem", "/etc/ssl/ca-bundle.pem"};
    for (const char* p : paths) {
        FILE* f = std::fopen(p, "rb");
        if (!f) continue;
        std::string out;
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
        std::fclose(f);
        if (!out.empty()) return out;
    }
    return {};
#endif
}

} // namespace wiistero_spi

WIISTERO_SPI_DEFINE_PLATFORM("hosted")
