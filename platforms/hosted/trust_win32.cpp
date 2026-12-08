// Root certificates on desktop Windows: the current user's ROOT store (which includes the machine's roots) through CryptoAPI.
#include "wiistero/spi/platform_cxx.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>

#include "pem.hpp"

namespace wiistero_spi {

std::string systemCaBundlePem() {
    std::string pem;
    HCERTSTORE store = CertOpenSystemStoreA(0, "ROOT");
    if (!store) return pem;
    PCCERT_CONTEXT ctx = nullptr;
    while ((ctx = CertEnumCertificatesInStore(store, ctx)) != nullptr)
        appendPemCertificate(pem, ctx->pbCertEncoded, ctx->cbCertEncoded);
    CertCloseStore(store, 0);
    return pem;
}

} // namespace wiistero_spi
