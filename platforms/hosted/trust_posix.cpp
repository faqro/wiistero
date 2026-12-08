// Root certificates on Linux and other POSIX hosts: the first distribution bundle that exists.
#include "wiistero/spi/platform_cxx.hpp"

#include "pem.hpp"

namespace wiistero_spi {

std::string systemCaBundlePem() {
    static const char* const paths[] = {
        "/etc/ssl/certs/ca-certificates.crt",        // Debian, Ubuntu, Alpine, Arch
        "/etc/pki/tls/certs/ca-bundle.crt",          // Fedora, RHEL, CentOS
        "/etc/ssl/cert.pem",                         // macOS, OpenBSD, Alpine
        "/etc/ssl/ca-bundle.pem",                    // openSUSE
        "/usr/local/share/certs/ca-root-nss.crt",    // FreeBSD
    };
    return readFirstFile(paths, sizeof paths / sizeof paths[0]);
}

} // namespace wiistero_spi
