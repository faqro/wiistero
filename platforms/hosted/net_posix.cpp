// BSD sockets networking: Linux, macOS and other POSIX hosts.
#include "wiistero/spi/platform_cxx.hpp"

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

namespace wiistero_spi {

namespace {
bool wouldBlock(int e) { return e == EWOULDBLOCK || e == EAGAIN || e == EINPROGRESS || e == EINTR; }

// A write to a socket the peer has closed must fail with EPIPE, not kill the process with SIGPIPE: Linux wants
// MSG_NOSIGNAL on every send, macOS and the BSDs want SO_NOSIGPIPE on the socket.
#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif
} // namespace

bool networkInit() { return true; }
void networkShutdown() {}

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
        int s = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s < 0) continue;
        int flags = fcntl(s, F_GETFL, 0);
        fcntl(s, F_SETFL, flags | O_NONBLOCK);
#ifdef SO_NOSIGPIPE
        int noSigPipe = 1;
        setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &noSigPipe, sizeof noSigPipe);
#endif
        bool ok = ::connect(s, ai->ai_addr, static_cast<socklen_t>(ai->ai_addrlen)) == 0;
        if (!ok && wouldBlock(errno)) {
            // poll() instead of select(): no FD_SETSIZE limit for a process with many open descriptors (a game's assets, ...)
            pollfd pfd;
            pfd.fd = s;
            pfd.events = POLLOUT;
            pfd.revents = 0;
            int ready;
            do {
                ready = ::poll(&pfd, 1, static_cast<int>(timeoutMs > 0x7fffffffu ? 0x7fffffff : timeoutMs));
            } while (ready < 0 && errno == EINTR);
            if (ready > 0) {
                int soerr = 0;
                socklen_t len = sizeof soerr;
                getsockopt(s, SOL_SOCKET, SO_ERROR, &soerr, &len);
                ok = soerr == 0;
            }
        }
        if (ok) {
            int one = 1;
            setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
            sock = static_cast<intptr_t>(s);
            freeaddrinfo(res);
            return true;
        }
        ::close(s);
    }
    freeaddrinfo(res);
    error = "TCP connect failed to " + host;
    return false;
}

int sockSend(intptr_t sock, const uint8_t* data, size_t len) {
    ssize_t n = ::send(static_cast<int>(sock), data, len, kSendFlags);
    if (n >= 0) return static_cast<int>(n);
    return wouldBlock(errno) ? kWouldBlock : kSockError;
}

int sockRecv(intptr_t sock, uint8_t* buf, size_t cap) {
    ssize_t n = ::recv(static_cast<int>(sock), buf, cap, 0);
    if (n >= 0) return static_cast<int>(n);
    return wouldBlock(errno) ? kWouldBlock : kSockError;
}

void sockClose(intptr_t sock) { ::close(static_cast<int>(sock)); }

} // namespace wiistero_spi
