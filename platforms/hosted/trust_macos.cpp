// Root certificates on macOS: the system's anchor certificates through the Security framework (what Safari and curl-less
// system tools trust), with /etc/ssl/cert.pem as the fallback.
#include "wiistero/spi/platform_cxx.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>

#include "pem.hpp"

namespace wiistero_spi {

std::string systemCaBundlePem() {
    std::string pem;
    CFArrayRef anchors = nullptr;
    if (SecTrustCopyAnchorCertificates(&anchors) == errSecSuccess && anchors) {
        CFIndex count = CFArrayGetCount(anchors);
        for (CFIndex i = 0; i < count; i++) {
            SecCertificateRef cert = static_cast<SecCertificateRef>(const_cast<void*>(CFArrayGetValueAtIndex(anchors, i)));
            CFDataRef der = SecCertificateCopyData(cert);
            if (!der) continue;
            appendPemCertificate(pem, CFDataGetBytePtr(der), static_cast<size_t>(CFDataGetLength(der)));
            CFRelease(der);
        }
        CFRelease(anchors);
    }
    if (pem.empty()) {
        static const char* const paths[] = {"/etc/ssl/cert.pem"};
        pem = readFirstFile(paths, 1);
    }
    return pem;
}

} // namespace wiistero_spi
