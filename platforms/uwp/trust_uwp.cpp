// Root certificates in a UWP app.
//
// An AppContainer process cannot use CertOpenSystemStore, so the module asks the ROOT store through CertOpenStore, which the
// UWP API surface allows. If the store cannot be read or is empty, the module falls back to a CA bundle embedded at build
// time (platform.cmake: WIISTERO_UWP_CA_BUNDLE). A game can always bypass both with WiisteroConfig::tls.caBundlePem.
#include "wiistero/spi/platform_cxx.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>

#include "../hosted/pem.hpp"

#ifdef WIISTERO_UWP_HAVE_CA_BUNDLE
extern const unsigned char kWiisteroUwpCaBundle[];
extern const unsigned long kWiisteroUwpCaBundleSize;
#endif

namespace wiistero_spi {

namespace {
std::string readRootStore() {
    std::string pem;
    HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                                     CERT_SYSTEM_STORE_CURRENT_USER | CERT_STORE_READONLY_FLAG | CERT_STORE_OPEN_EXISTING_FLAG,
                                     L"ROOT");
    if (!store) return pem;
    PCCERT_CONTEXT ctx = nullptr;
    while ((ctx = CertEnumCertificatesInStore(store, ctx)) != nullptr)
        appendPemCertificate(pem, ctx->pbCertEncoded, ctx->cbCertEncoded);
    CertCloseStore(store, 0);
    return pem;
}
} // namespace

std::string systemCaBundlePem() {
    std::string pem = readRootStore();
#ifdef WIISTERO_UWP_HAVE_CA_BUNDLE
    if (pem.empty()) pem.assign(reinterpret_cast<const char*>(kWiisteroUwpCaBundle), kWiisteroUwpCaBundleSize);
#endif
    return pem;
}

} // namespace wiistero_spi
