// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "TlsNetworkError.h"

#include "TlsNetworkRuntime.h"

#include "../../Tls/Tls.h"

namespace SC
{
struct TlsNetworkConnection;
struct TlsNetworkListener;

/// memory-only server identity for the transport-owned Apple TLS provider.
struct SC_TLS_EXPORT TlsNetworkIdentity
{
    TlsNetworkIdentity();
    ~TlsNetworkIdentity();

    TlsNetworkIdentity(const TlsNetworkIdentity&)            = delete;
    TlsNetworkIdentity(TlsNetworkIdentity&&)                 = delete;
    TlsNetworkIdentity& operator=(const TlsNetworkIdentity&) = delete;
    TlsNetworkIdentity& operator=(TlsNetworkIdentity&&)      = delete;

    [[nodiscard]] Result init(TlsNetworkRuntime& runtime, const TlsPkcs12Identity& identity);
    [[nodiscard]] Result initPem(TlsNetworkRuntime& runtime, const TlsCertificateChain& identity);
    [[nodiscard]] Result close();

    [[nodiscard]] bool isInitialized() const { return networkIdentity != nullptr; }

  private:
    friend struct TlsNetworkConnection;
    friend struct TlsNetworkListener;

    TlsNetworkRuntime* ownerRuntime     = nullptr;
    void*              networkIdentity  = nullptr;
    const void*        certificateChain = nullptr;
};
} // namespace SC
