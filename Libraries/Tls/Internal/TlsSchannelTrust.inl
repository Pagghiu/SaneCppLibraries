// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

Result TlsConnectionPrivate::prepareSchannelRoots(const TlsClientOptions& options)
{
    const auto invalid     = TlsError::ConnectionSchannelInvalidRoots;
    const auto unavailable = TlsError::ConnectionSchannelTrustUnavailable;
    const auto name        = options.serverName;
    SC_TRY(checkTls(name.sizeInBytes() <= 253, TlsError::ConnectionSchannelPeerCertificateNameMismatch));
    for (size_t i = 0; i < name.sizeInBytes(); ++i)
    {
        const char c = name.bytesWithoutTerminator()[i];
        SC_TRY(checkTls((c >= 'A' and c <= 'Z') or (c >= 'a' and c <= 'z') or (c >= '0' and c <= '9') or c == '.' or
                            c == '-',
                        TlsError::ConnectionSchannelPeerCertificateNameMismatch));
    }
    Span<const char> bodies[16];
    const size_t     count =
        countTlsPemItems(options.caCertificates, "-----BEGIN CERTIFICATE-----", "-----END CERTIFICATE-----", bodies);
    SC_TRY(checkTls(count != 0, invalid));
    auto&      runtime = backend->internal.get();
    const auto openStore =
        tlsFunction<decltype(&::CertOpenStore)>(loadSymbol(runtime.secondaryLibrary, "CertOpenStore"));
    const auto add = tlsFunction<decltype(&::CertAddEncodedCertificateToStore)>(
        loadSymbol(runtime.secondaryLibrary, "CertAddEncodedCertificateToStore"));
    SC_TRY(checkTls(openStore and add, unavailable));
    HCERTSTORE store = openStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
    SC_TRY(checkTls(store != nullptr, unavailable));
    auto close = MakeDeferred(
        [&]
        {
            if (store)
                (void)tlsFunction<decltype(&::CertCloseStore)>(runtime.pSchannelCloseCertificateStore)(store, 0);
        });
    auto& native = internal.get().schannel();
    auto* der    = reinterpret_cast<unsigned char*>(native.plaintextStorage);
    for (size_t i = 0; i < count; ++i)
    {
        size_t size = 0;
        SC_TRY(checkTls(decodeTlsPemBody(bodies[i], {der, sizeof(native.plaintextStorage)}, size) and
                            add(store, X509_ASN_ENCODING, der, static_cast<DWORD>(size), CERT_STORE_ADD_NEW, nullptr),
                        invalid));
    }
    native.certificateStore = store;
    store                   = nullptr;
    return Result(true);
}

Result TlsConnectionPrivate::verifySchannelPeer()
{
    auto& native = internal.get().schannel();
    if (native.server or not native.certificateStore)
        return Result(true);

    // Fail closed until both chain construction and SSL server policy succeed.
    // SSPI may already have queued Finished. A failed manual check must
    // not expose that ordinary flight to a caller draining a fatal alert.
    auto reject = MakeDeferred(
        [&]
        {
            state = TlsConnectionState::Error;
#if defined(SC_TLS_SCHANNEL_MESSAGES)
            if (native.messages)
            {
                native.clearMessages();
                return;
            }
#endif
            native.outputOffset = native.outputSize = 0;
            native.plaintextOffset = native.plaintextSize = 0;
        });

    auto&      runtime     = backend->internal.get();
    const auto unavailable = TlsError::ConnectionSchannelTrustUnavailable;
    const auto untrusted   = TlsError::ConnectionSchannelPeerCertificateNotTrusted;
    const auto create      = tlsFunction<decltype(&::CertCreateCertificateChainEngine)>(
        loadSymbol(runtime.secondaryLibrary, "CertCreateCertificateChainEngine"));
    const auto release = tlsFunction<decltype(&::CertFreeCertificateChainEngine)>(
        loadSymbol(runtime.secondaryLibrary, "CertFreeCertificateChainEngine"));
    const auto getChain = tlsFunction<decltype(&::CertGetCertificateChain)>(
        loadSymbol(runtime.secondaryLibrary, "CertGetCertificateChain"));
    const auto freeChain = tlsFunction<decltype(&::CertFreeCertificateChain)>(
        loadSymbol(runtime.secondaryLibrary, "CertFreeCertificateChain"));
    const auto verify = tlsFunction<decltype(&::CertVerifyCertificateChainPolicy)>(
        loadSymbol(runtime.secondaryLibrary, "CertVerifyCertificateChainPolicy"));
    SC_TRY(checkTls(create and release and getChain and freeChain and verify, unavailable));

    PCCERT_CONTEXT leaf    = nullptr;
    auto*          context = reinterpret_cast<CtxtHandle*>(native.contextStorage);
    SC_TRY(checkTls(tlsFunction<decltype(&::QueryContextAttributesA)>(runtime.pSchannelQueryContext)(
                        context, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &leaf) == SEC_E_OK and
                        leaf,
                    untrusted));
    auto closeLeaf = MakeDeferred(
        [&] { (void)tlsFunction<decltype(&::CertFreeCertificateContext)>(runtime.pSchannelFreeCertificate)(leaf); });
    CERT_CHAIN_ENGINE_CONFIG config = {};
    config.cbSize                   = sizeof(config);
    config.hExclusiveRoot           = native.certificateStore;
    HCERTCHAINENGINE engine         = nullptr;
    SC_TRY(checkTls(create(&config, &engine), TlsError::ConnectionSchannelChainEngine));
    auto closeEngine = MakeDeferred([&] { release(engine); });

    char            usage[]          = szOID_PKIX_KP_SERVER_AUTH;
    char*           usages[]         = {usage};
    CERT_CHAIN_PARA parameters       = {};
    parameters.cbSize                = sizeof(parameters);
    parameters.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
    parameters.RequestedUsage.Usage  = {1, usages};
    PCCERT_CHAIN_CONTEXT chain       = nullptr;
    const DWORD          flags =
        CERT_CHAIN_DISABLE_AIA | CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE | CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL;
    SC_TRY(checkTls(getChain(engine, leaf, nullptr, leaf->hCertStore, &parameters, flags, nullptr, &chain), untrusted));
    auto closeChain = MakeDeferred([&] { freeChain(chain); });

    wchar_t host[254] = {};
    for (size_t i = 0; i < native.clientTarget.sizeInBytes(); ++i)
        host[i] = static_cast<wchar_t>(native.clientTarget.bytesWithoutTerminator()[i]);
    SSL_EXTRA_CERT_CHAIN_POLICY_PARA ssl = {};
    ssl.cbSize                           = sizeof(ssl);
    ssl.dwAuthType                       = AUTHTYPE_SERVER;
    ssl.pwszServerName                   = host;
    CERT_CHAIN_POLICY_PARA policy        = {};
    policy.cbSize                        = sizeof(policy);
    policy.pvExtraPolicyPara             = &ssl;
    CERT_CHAIN_POLICY_STATUS status      = {};
    status.cbSize                        = sizeof(status);
    SC_TRY(checkTls(verify(CERT_CHAIN_POLICY_SSL, chain, &policy, &status), TlsError::ConnectionSchannelChainPolicy));
    if (status.dwError == static_cast<DWORD>(CERT_E_CN_NO_MATCH))
        return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelPeerCertificateNameMismatch);
    if (status.dwError == static_cast<DWORD>(CERT_E_EXPIRED))
        return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelPeerCertificateExpired);
    SC_TRY(checkTls(status.dwError == 0 and chain->TrustStatus.dwErrorStatus == CERT_TRUST_NO_ERROR, untrusted));
    reject.disarm();
    return Result(true);
}
