/* POSIX functions that libjuice/usrsctp/libdatachannel call and libogc does not provide. Pure C and independent
 * of the rest of Wiistero: the random source is registered by the platform layer (platform_wii.cpp) before any
 * WebRTC code runs. Linked with --wrap=poll,read,write,close (see CMakeLists.txt) so that the emulated pipe()
 * below can be waited on together with real sockets. IPv4 only, like libogc. */
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <network.h>
#include <poll.h>
#include <pthread.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/filio.h>
#include <sys/ioctl.h>
#include <sys/iosupport.h>
#include <unistd.h>

/* ---------------------------------------------------------------- randomness */

typedef void (*wiistero_random_fn)(void* buf, size_t len);
static wiistero_random_fn gRandom = NULL;

void wiistero_wii_compat_set_random(wiistero_random_fn fn) { gRandom = fn; }

void arc4random_buf(void* buf, size_t len) {
    if (!gRandom) abort(); /* never hand out predictable randomness */
    gRandom(buf, len);
}

/* ---------------------------------------------------------------- interfaces */

struct WiiIfAddr {
    struct ifaddrs ifa;
    struct sockaddr_in addr;
    struct sockaddr_in mask;
    char name[8];
};

/* The Wii has exactly one network interface with one IPv4 address. */
int getifaddrs(struct ifaddrs** ifap) {
    *ifap = NULL;
    u32 ip = net_gethostip();
    if (ip == 0) return 0;
    struct WiiIfAddr* w = (struct WiiIfAddr*)calloc(1, sizeof *w);
    if (!w) return -1;
    strcpy(w->name, "wl0");
    w->addr.sin_len = sizeof w->addr;
    w->addr.sin_family = AF_INET;
    w->addr.sin_addr.s_addr = ip;
    w->mask.sin_len = sizeof w->mask;
    w->mask.sin_family = AF_INET;
    w->mask.sin_addr.s_addr = 0xFFFFFF00u; /* libogc does not expose the netmask; /24 is the common home-LAN case */
    w->ifa.ifa_name = w->name;
    w->ifa.ifa_flags = IFF_UP | IFF_RUNNING | IFF_BROADCAST;
    w->ifa.ifa_addr = (struct sockaddr*)&w->addr;
    w->ifa.ifa_netmask = (struct sockaddr*)&w->mask;
    *ifap = &w->ifa;
    return 0;
}

void freeifaddrs(struct ifaddrs* ifa) { free(ifa); }

/* ---------------------------------------------------------------- name resolution */

static pthread_mutex_t gResolveLock = PTHREAD_MUTEX_INITIALIZER; /* net_gethostbyname() returns static storage */

struct WiiAddrInfo {
    struct addrinfo ai; /* must stay first: freeaddrinfo() frees the node through this pointer */
    struct sockaddr_in sin;
};

int getaddrinfo(const char* node, const char* service, const struct addrinfo* hints, struct addrinfo** res) {
    int flags = hints ? hints->ai_flags : 0;
    int family = hints ? hints->ai_family : AF_UNSPEC;
    int socktype = hints ? hints->ai_socktype : 0;
    int protocol = hints ? hints->ai_protocol : 0;
    if (!node && !service) return EAI_NONAME;
    if (family != AF_UNSPEC && family != AF_INET) return EAI_FAMILY;

    unsigned port = 0;
    if (service) {
        char* end = NULL;
        unsigned long p = strtoul(service, &end, 10);
        if (end == service || *end || p > 65535) return EAI_SERVICE;
        port = (unsigned)p;
    }

    uint32_t addrs[8];
    int count = 0;
    if (!node) {
        addrs[count++] = (flags & AI_PASSIVE) ? INADDR_ANY : htonl(INADDR_LOOPBACK);
    } else {
        struct in_addr numeric;
        if (inet_aton(node, &numeric)) {
            addrs[count++] = numeric.s_addr;
        } else {
            if (flags & AI_NUMERICHOST) return EAI_NONAME;
            pthread_mutex_lock(&gResolveLock);
            struct hostent* he = net_gethostbyname(node);
            if (he && he->h_addrtype == AF_INET && he->h_addr_list) {
                for (int i = 0; he->h_addr_list[i] && count < 8; i++) memcpy(&addrs[count++], he->h_addr_list[i], 4);
            }
            pthread_mutex_unlock(&gResolveLock);
            if (count == 0) return EAI_NONAME;
        }
    }

    struct addrinfo* head = NULL;
    struct addrinfo** tail = &head;
    for (int i = 0; i < count; i++) {
        struct WiiAddrInfo* w = (struct WiiAddrInfo*)calloc(1, sizeof *w);
        if (!w) {
            freeaddrinfo(head);
            return EAI_MEMORY;
        }
        w->sin.sin_len = sizeof w->sin;
        w->sin.sin_family = AF_INET;
        w->sin.sin_port = htons((uint16_t)port);
        w->sin.sin_addr.s_addr = addrs[i];
        w->ai.ai_family = AF_INET;
        w->ai.ai_socktype = socktype;
        w->ai.ai_protocol = protocol;
        w->ai.ai_addrlen = sizeof w->sin;
        w->ai.ai_addr = (struct sockaddr*)&w->sin;
        *tail = &w->ai;
        tail = &w->ai.ai_next;
    }
    *res = head;
    return 0;
}

void freeaddrinfo(struct addrinfo* ai) {
    while (ai) {
        struct addrinfo* next = ai->ai_next;
        free(ai);
        ai = next;
    }
}

int getnameinfo(const struct sockaddr* sa, socklen_t salen, char* host, socklen_t hostlen, char* serv,
                socklen_t servlen, int flags) {
    (void)flags; /* no reverse DNS on the Wii: always numeric */
    /* libogc's recvfrom() may report a shorter length than sizeof(sockaddr_in): only the family, port and address
     * (8 bytes) are meaningful, so do not insist on more. */
    if (!sa || salen < 8 || sa->sa_family != AF_INET) return EAI_FAMILY;
    const struct sockaddr_in* sin = (const struct sockaddr_in*)sa;
    if (host && hostlen) {
        if (!inet_ntop(AF_INET, &sin->sin_addr, host, hostlen)) return EAI_OVERFLOW;
    }
    if (serv && servlen) {
        int n = snprintf(serv, servlen, "%u", (unsigned)ntohs(sin->sin_port));
        if (n < 0 || (socklen_t)n >= servlen) return EAI_OVERFLOW;
    }
    return 0;
}

const char* gai_strerror(int code) {
    switch (code) {
    case EAI_NONAME: return "name or service not known";
    case EAI_FAMILY: return "address family not supported";
    case EAI_SERVICE: return "service not supported";
    case EAI_MEMORY: return "out of memory";
    case EAI_OVERFLOW: return "buffer overflow";
    default: return "resolver error";
    }
}

/* ---------------------------------------------------------------- ioctl(FIONBIO)
 * libogc's POSIX socket() returns a descriptor whose handle wraps a net_socket() id; its fcntl() does not reach
 * IOS, so a socket would stay blocking. Set the mode on the wrapped id instead. */

static int soc_net_fd(int fd) {
    const __handle* h = __get_handle(fd);
    if (!h || !h->fileStruct) return -1;
    return *(const int*)h->fileStruct;
}

int ioctl(int fd, int request, ...) {
    if ((unsigned)request == (unsigned)FIONBIO) {
        __builtin_va_list ap;
        __builtin_va_start(ap, request);
        const int* on = __builtin_va_arg(ap, const int*);
        __builtin_va_end(ap);
        int netFd = soc_net_fd(fd);
        if (netFd < 0) {
            errno = EBADF;
            return -1;
        }
        u32 value = (on && *on) ? 1 : 0;
        s32 rc = net_ioctl(netFd, FIONBIO, &value);
        if (rc < 0) {
            errno = -rc;
            return -1;
        }
        return 0;
    }
    errno = ENOTSUP;
    return -1;
}

/* ---------------------------------------------------------------- pipe() emulation
 * libjuice interrupts its poll() thread by writing to a pipe. libogc's poll() only understands sockets and
 * the IOS stack may not offer loopback UDP, so pipes are in-process counters with fake descriptors that the
 * wrapped poll()/read()/write()/close() recognise. Every other descriptor goes to the real function. */

#define PIPE_FD_BASE 0x6000
#define PIPE_MAX 8

struct FakePipe {
    int used;
    int bytes;
};
static struct FakePipe gPipes[PIPE_MAX];
static pthread_mutex_t gPipeLock = PTHREAD_MUTEX_INITIALIZER;

static int fakeIndex(int fd) {
    int i = (fd - PIPE_FD_BASE) / 2;
    return (fd >= PIPE_FD_BASE && i < PIPE_MAX) ? i : -1;
}
static int fakeIsRead(int fd) { return ((fd - PIPE_FD_BASE) & 1) == 0; }

int pipe(int fds[2]) {
    pthread_mutex_lock(&gPipeLock);
    for (int i = 0; i < PIPE_MAX; i++) {
        if (!gPipes[i].used) {
            gPipes[i].used = 1;
            gPipes[i].bytes = 0;
            fds[0] = PIPE_FD_BASE + 2 * i;
            fds[1] = PIPE_FD_BASE + 2 * i + 1;
            pthread_mutex_unlock(&gPipeLock);
            return 0;
        }
    }
    pthread_mutex_unlock(&gPipeLock);
    errno = EMFILE;
    return -1;
}

extern ssize_t __real_read(int fd, void* buf, size_t len);
extern ssize_t __real_write(int fd, const void* buf, size_t len);
extern int __real_close(int fd);
extern int __real_poll(struct pollfd* fds, nfds_t nfds, int timeout);

ssize_t __wrap_read(int fd, void* buf, size_t len) {
    int i = fakeIndex(fd);
    if (i < 0) return __real_read(fd, buf, len);
    ssize_t n = -1;
    pthread_mutex_lock(&gPipeLock);
    if (gPipes[i].used && gPipes[i].bytes > 0 && len > 0) {
        n = (ssize_t)(len < (size_t)gPipes[i].bytes ? len : (size_t)gPipes[i].bytes);
        gPipes[i].bytes -= (int)n;
        memset(buf, 0, (size_t)n);
    } else {
        errno = EAGAIN;
    }
    pthread_mutex_unlock(&gPipeLock);
    return n;
}

ssize_t __wrap_write(int fd, const void* buf, size_t len) {
    int i = fakeIndex(fd);
    if (i < 0) return __real_write(fd, buf, len);
    pthread_mutex_lock(&gPipeLock);
    if (gPipes[i].bytes < 4096) gPipes[i].bytes += (int)(len ? len : 1);
    pthread_mutex_unlock(&gPipeLock);
    return (ssize_t)len;
}

int __wrap_close(int fd) {
    int i = fakeIndex(fd);
    if (i < 0) return __real_close(fd);
    pthread_mutex_lock(&gPipeLock);
    /* the pair is released when its read end is closed; the write end is closed alongside it */
    if (fakeIsRead(fd)) gPipes[i].used = 0;
    pthread_mutex_unlock(&gPipeLock);
    return 0;
}

#define POLL_SLICE_MS 10

int __wrap_poll(struct pollfd* fds, nfds_t nfds, int timeout) {
    int haveFake = 0;
    for (nfds_t k = 0; k < nfds; k++)
        if (fakeIndex(fds[k].fd) >= 0) haveFake = 1;
    if (!haveFake) return __real_poll(fds, nfds, timeout);

    /* libjuice polls the sockets of every peer connection from one thread: size the scratch arrays to fit. */
    struct pollfd realStack[32];
    int mapStack[32];
    struct pollfd* real = realStack;
    int* realMap = mapStack;
    if (nfds > 32) {
        real = (struct pollfd*)malloc(nfds * sizeof *real);
        realMap = (int*)malloc(nfds * sizeof *realMap);
        if (!real || !realMap) {
            free(real);
            free(realMap);
            errno = ENOMEM;
            return -1;
        }
    }
    nfds_t realCount = 0;
    for (nfds_t k = 0; k < nfds; k++) {
        fds[k].revents = 0;
        if (fakeIndex(fds[k].fd) < 0) {
            real[realCount] = fds[k];
            real[realCount].revents = 0;
            realMap[realCount++] = (int)k;
        }
    }

    int result = 0;
    unsigned long waited = 0;
    for (;;) {
        int ready = 0;
        pthread_mutex_lock(&gPipeLock);
        for (nfds_t k = 0; k < nfds; k++) {
            int i = fakeIndex(fds[k].fd);
            if (i < 0) continue;
            fds[k].revents = 0;
            if ((fds[k].events & POLLIN) && fakeIsRead(fds[k].fd) && gPipes[i].bytes > 0) fds[k].revents = POLLIN;
            if ((fds[k].events & POLLOUT) && !fakeIsRead(fds[k].fd)) fds[k].revents |= POLLOUT;
            if (fds[k].revents) ready++;
        }
        pthread_mutex_unlock(&gPipeLock);

        int slice = POLL_SLICE_MS;
        if (timeout >= 0 && (unsigned long)timeout - waited < (unsigned long)POLL_SLICE_MS)
            slice = (int)((unsigned long)timeout - waited);
        if (ready > 0) slice = 0;
        if (realCount > 0) {
            int rc = __real_poll(real, realCount, slice);
            if (rc < 0) {
                result = rc;
                break;
            }
            for (nfds_t r = 0; r < realCount; r++) {
                fds[realMap[r]].revents = real[r].revents;
                if (real[r].revents) ready++;
            }
        } else if (slice > 0) {
            usleep((useconds_t)slice * 1000);
        }
        if (ready > 0) {
            result = ready;
            break;
        }
        waited += (unsigned long)slice;
        if (timeout >= 0 && waited >= (unsigned long)timeout) break;
    }
    if (real != realStack) {
        free(real);
        free(realMap);
    }
    return result;
}
