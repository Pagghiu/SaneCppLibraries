// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

namespace SC
{
TlsNetworkRuntime::TlsNetworkRuntime() {}

TlsNetworkRuntime::~TlsNetworkRuntime()
{
    if (initialized)
    {
        (void)close();
    }
}

Result TlsNetworkRuntime::init()
{
    SC_TRY((not initialized) ? Result(true)
                             : Result::Error(TlsResultCategory, TlsNetworkError::NetworkRuntimeAlreadyInitialized));
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    networkLibrary  = ::dlopen("/System/Library/Frameworks/Network.framework/Network", RTLD_NOW | RTLD_LOCAL);
    securityLibrary = ::dlopen("/System/Library/Frameworks/Security.framework/Security", RTLD_NOW | RTLD_LOCAL);
    coreFoundationLibrary =
        ::dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", RTLD_NOW | RTLD_LOCAL);
    systemLibrary = ::dlopen("/usr/lib/libSystem.B.dylib", RTLD_NOW | RTLD_LOCAL);
    if (networkLibrary == nullptr or securityLibrary == nullptr or coreFoundationLibrary == nullptr or
        systemLibrary == nullptr)
    {
        (void)close();
        return Result::Error(TlsResultCategory, TlsNetworkError::NetworkRuntimeAppleFrameworksUnavailable);
    }

#define SC_TLS_NETWORK_LOAD(Member, Library, Symbol, Message)                                                          \
    Member = ::dlsym(Library, Symbol);                                                                                 \
    if (Member == nullptr)                                                                                             \
    {                                                                                                                  \
        (void)close();                                                                                                 \
        return Result::Error(TlsResultCategory, Message);                                                              \
    }

    SC_TLS_NETWORK_LOAD(parametersCreate, networkLibrary, "nw_parameters_create_secure_tcp",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkParameterSymbolsMissing);
    SC_TLS_NETWORK_LOAD(tlsCopyOptions, networkLibrary, "nw_tls_copy_sec_protocol_options",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkTLSSymbolsMissing);
    SC_TLS_NETWORK_LOAD(endpointCreate, networkLibrary, "nw_endpoint_create_host",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkEndpointSymbolsMissing);
    SC_TLS_NETWORK_LOAD(connectionCreate, networkLibrary, "nw_connection_create",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkConnectionSymbolsMissing);
    SC_TLS_NETWORK_LOAD(connectionSetQueue, networkLibrary, "nw_connection_set_queue",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkConnectionSymbolsMissing);
    SC_TLS_NETWORK_LOAD(connectionSetState, networkLibrary, "nw_connection_set_state_changed_handler",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkConnectionSymbolsMissing);
    SC_TLS_NETWORK_LOAD(connectionStart, networkLibrary, "nw_connection_start",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkConnectionSymbolsMissing);
    SC_TLS_NETWORK_LOAD(connectionCancel, networkLibrary, "nw_connection_cancel",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkCancellationSymbolsMissing);
    SC_TLS_NETWORK_LOAD(connectionForceCancel, networkLibrary, "nw_connection_force_cancel",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkCancellationSymbolsMissing);
    SC_TLS_NETWORK_LOAD(connectionReceive, networkLibrary, "nw_connection_receive",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkReceiveSymbolsMissing);
    SC_TLS_NETWORK_LOAD(connectionSend, networkLibrary, "nw_connection_send",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkSendSymbolsMissing);
    SC_TLS_NETWORK_LOAD(contentContextIsFinal, networkLibrary, "nw_content_context_get_is_final",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkContentContextSymbolsMissing);

    SC_TLS_NETWORK_LOAD(parametersSetLocalEndpoint, networkLibrary, "nw_parameters_set_local_endpoint",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkParameterSymbolsMissing);
    SC_TLS_NETWORK_LOAD(listenerCreate, networkLibrary, "nw_listener_create",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkListenerSymbolsMissing);
    SC_TLS_NETWORK_LOAD(listenerSetQueue, networkLibrary, "nw_listener_set_queue",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkListenerSymbolsMissing);
    SC_TLS_NETWORK_LOAD(listenerSetState, networkLibrary, "nw_listener_set_state_changed_handler",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkListenerSymbolsMissing);
    SC_TLS_NETWORK_LOAD(listenerSetAccept, networkLibrary, "nw_listener_set_new_connection_handler",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkListenerSymbolsMissing);
    SC_TLS_NETWORK_LOAD(listenerGetPort, networkLibrary, "nw_listener_get_port",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkListenerSymbolsMissing);
    SC_TLS_NETWORK_LOAD(listenerStart, networkLibrary, "nw_listener_start",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkListenerSymbolsMissing);
    SC_TLS_NETWORK_LOAD(listenerCancel, networkLibrary, "nw_listener_cancel",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkListenerSymbolsMissing);

    SC_TLS_NETWORK_LOAD(protocolDefinition, networkLibrary, "nw_protocol_copy_tls_definition",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkMetadataSymbolsMissing);
    SC_TLS_NETWORK_LOAD(copyMetadata, networkLibrary, "nw_connection_copy_protocol_metadata",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkMetadataSymbolsMissing);
    SC_TLS_NETWORK_LOAD(copySecurityMetadata, networkLibrary, "nw_tls_copy_sec_protocol_metadata",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkMetadataSymbolsMissing);
    SC_TLS_NETWORK_LOAD(errorCode, networkLibrary, "nw_error_get_error_code",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkErrorSymbolsMissing);
    SC_TLS_NETWORK_LOAD(errorDomain, networkLibrary, "nw_error_get_error_domain",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkErrorSymbolsMissing);
    SC_TLS_NETWORK_LOAD(networkRetain, networkLibrary, "nw_retain",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkOwnershipSymbolsMissing);
    SC_TLS_NETWORK_LOAD(networkRelease, networkLibrary, "nw_release",
                        TlsNetworkError::NetworkRuntimeNetworkFrameworkOwnershipSymbolsMissing);

    SC_TLS_NETWORK_LOAD(optionsSetMinimum, securityLibrary, "sec_protocol_options_set_min_tls_protocol_version",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkTLSOptionSymbolsMissing);
    SC_TLS_NETWORK_LOAD(optionsSetMaximum, securityLibrary, "sec_protocol_options_set_max_tls_protocol_version",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkTLSOptionSymbolsMissing);
    SC_TLS_NETWORK_LOAD(optionsSetName, securityLibrary, "sec_protocol_options_set_tls_server_name",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkTLSOptionSymbolsMissing);
    SC_TLS_NETWORK_LOAD(optionsAddProtocol, securityLibrary, "sec_protocol_options_add_tls_application_protocol",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkALPNSymbolsMissing);
    SC_TLS_NETWORK_LOAD(optionsSetIdentity, securityLibrary, "sec_protocol_options_set_local_identity",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkIdentitySymbolsMissing);
    SC_TLS_NETWORK_LOAD(optionsSetVerify, securityLibrary, "sec_protocol_options_set_verify_block",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkTrustSymbolsMissing);
    SC_TLS_NETWORK_LOAD(metadataVersion, securityLibrary, "sec_protocol_metadata_get_negotiated_tls_protocol_version",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkMetadataSymbolsMissing);
    SC_TLS_NETWORK_LOAD(copyMetadataProtocol, securityLibrary, "sec_protocol_metadata_copy_negotiated_protocol",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkMetadataSymbolsMissing);
    SC_TLS_NETWORK_LOAD(securityRelease, securityLibrary, "sec_release",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkOwnershipSymbolsMissing);
    SC_TLS_NETWORK_LOAD(pkcs12Import, securityLibrary, "SecPKCS12Import",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkPKCS12SymbolsMissing);
    SC_TLS_NETWORK_LOAD(identityCreate, securityLibrary, "sec_identity_create_with_certificates",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkIdentitySymbolsMissing);
    SC_TLS_NETWORK_LOAD(certificateCreate, securityLibrary, "SecCertificateCreateWithData",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkCertificateSymbolsMissing);
    SC_TLS_NETWORK_LOAD(trustCopy, securityLibrary, "sec_trust_copy_ref",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkTrustSymbolsMissing);
    SC_TLS_NETWORK_LOAD(trustSetAnchors, securityLibrary, "SecTrustSetAnchorCertificates",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkTrustSymbolsMissing);
    SC_TLS_NETWORK_LOAD(trustSetAnchorsOnly, securityLibrary, "SecTrustSetAnchorCertificatesOnly",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkTrustSymbolsMissing);
    SC_TLS_NETWORK_LOAD(trustSetVerifyDate, securityLibrary, "SecTrustSetVerifyDate",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkTrustSymbolsMissing);
    SC_TLS_NETWORK_LOAD(trustEvaluate, securityLibrary, "SecTrustEvaluateWithError",
                        TlsNetworkError::NetworkRuntimeSecurityFrameworkTrustSymbolsMissing);

    SC_TLS_NETWORK_LOAD(dispatchQueueCreate, systemLibrary, "dispatch_queue_create",
                        TlsNetworkError::NetworkRuntimeDispatchQueueSymbolsMissing);
    SC_TLS_NETWORK_LOAD(dispatchSync, systemLibrary, "dispatch_sync",
                        TlsNetworkError::NetworkRuntimeDispatchQueueSymbolsMissing);
    SC_TLS_NETWORK_LOAD(dispatchDataCreate, systemLibrary, "dispatch_data_create",
                        TlsNetworkError::NetworkRuntimeDispatchDataSymbolsMissing);
    SC_TLS_NETWORK_LOAD(dispatchDataApply, systemLibrary, "dispatch_data_apply",
                        TlsNetworkError::NetworkRuntimeDispatchDataSymbolsMissing);
    SC_TLS_NETWORK_LOAD(dispatchRetain, systemLibrary, "dispatch_retain",
                        TlsNetworkError::NetworkRuntimeDispatchOwnershipSymbolsMissing);
    SC_TLS_NETWORK_LOAD(dispatchRelease, systemLibrary, "dispatch_release",
                        TlsNetworkError::NetworkRuntimeDispatchOwnershipSymbolsMissing);

    SC_TLS_NETWORK_LOAD(cfDataCreate, coreFoundationLibrary, "CFDataCreate",
                        TlsNetworkError::NetworkRuntimeCoreFoundationDataSymbolsMissing);
    SC_TLS_NETWORK_LOAD(cfDateCreate, coreFoundationLibrary, "CFDateCreate",
                        TlsNetworkError::NetworkRuntimeCoreFoundationDateSymbolsMissing);
    SC_TLS_NETWORK_LOAD(cfStringCreate, coreFoundationLibrary, "CFStringCreateWithBytes",
                        TlsNetworkError::NetworkRuntimeCoreFoundationStringSymbolsMissing);
    SC_TLS_NETWORK_LOAD(cfDictionaryCreate, coreFoundationLibrary, "CFDictionaryCreate",
                        TlsNetworkError::NetworkRuntimeCoreFoundationDictionarySymbolsMissing);
    SC_TLS_NETWORK_LOAD(cfArrayCreate, coreFoundationLibrary, "CFArrayCreate",
                        TlsNetworkError::NetworkRuntimeCoreFoundationArraySymbolsMissing);
    SC_TLS_NETWORK_LOAD(cfArrayGetCount, coreFoundationLibrary, "CFArrayGetCount",
                        TlsNetworkError::NetworkRuntimeCoreFoundationArraySymbolsMissing);
    SC_TLS_NETWORK_LOAD(cfArrayGetValue, coreFoundationLibrary, "CFArrayGetValueAtIndex",
                        TlsNetworkError::NetworkRuntimeCoreFoundationArraySymbolsMissing);
    SC_TLS_NETWORK_LOAD(cfDictionaryGetValue, coreFoundationLibrary, "CFDictionaryGetValue",
                        TlsNetworkError::NetworkRuntimeCoreFoundationDictionarySymbolsMissing);
    SC_TLS_NETWORK_LOAD(cfRetain, coreFoundationLibrary, "CFRetain",
                        TlsNetworkError::NetworkRuntimeCoreFoundationOwnershipSymbolsMissing);
    SC_TLS_NETWORK_LOAD(cfRelease, coreFoundationLibrary, "CFRelease",
                        TlsNetworkError::NetworkRuntimeCoreFoundationOwnershipSymbolsMissing);
    SC_TLS_NETWORK_LOAD(cfErrorGetCode, coreFoundationLibrary, "CFErrorGetCode",
                        TlsNetworkError::NetworkRuntimeCoreFoundationErrorSymbolsMissing);

#undef SC_TLS_NETWORK_LOAD

    auto loadGlobal = [](void* library, const char* name) -> const void*
    {
        auto* address = static_cast<const void**>(::dlsym(library, name));
        return address == nullptr ? nullptr : *address;
    };
    defaultConfiguration       = loadGlobal(networkLibrary, "_nw_parameters_configure_protocol_default_configuration");
    defaultStreamContext       = loadGlobal(networkLibrary, "_nw_content_context_default_stream");
    cfDictionaryKeyCallbacks   = ::dlsym(coreFoundationLibrary, "kCFTypeDictionaryKeyCallBacks");
    cfDictionaryValueCallbacks = ::dlsym(coreFoundationLibrary, "kCFTypeDictionaryValueCallBacks");
    cfArrayCallbacks           = ::dlsym(coreFoundationLibrary, "kCFTypeArrayCallBacks");
    cfBooleanTrue              = loadGlobal(coreFoundationLibrary, "kCFBooleanTrue");
    importPassphraseKey        = loadGlobal(securityLibrary, "kSecImportExportPassphrase");
    importToMemoryOnlyKey      = loadGlobal(securityLibrary, "kSecImportToMemoryOnly");
    importIdentityKey          = loadGlobal(securityLibrary, "kSecImportItemIdentity");
    importCertificateChainKey  = loadGlobal(securityLibrary, "kSecImportItemCertChain");
    if (defaultConfiguration == nullptr or defaultStreamContext == nullptr or cfDictionaryKeyCallbacks == nullptr or
        cfDictionaryValueCallbacks == nullptr or cfArrayCallbacks == nullptr or cfBooleanTrue == nullptr or
        importPassphraseKey == nullptr or importIdentityKey == nullptr or importCertificateChainKey == nullptr)
    {
        (void)close();
        return Result::Error(TlsResultCategory, TlsNetworkError::NetworkRuntimeAppleFrameworkGlobalsMissing);
    }

    initialized = true;
    return Result(true);
#else
    return Result::Error(TlsResultCategory, TlsNetworkError::NetworkRuntimeNetworkFrameworkRequiresAppleClangBlocks);
#endif
}

Result TlsNetworkRuntime::close()
{
    SC_TRY((activeIdentities == 0)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkRuntimeIdentitiesAreStillActive));
    SC_TRY((activeConnections == 0)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkRuntimeConnectionsAreStillActive));
    SC_TRY((activeListeners == 0)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkRuntimeListenersAreStillActive));
#if SC_PLATFORM_APPLE
    if (systemLibrary != nullptr)
    {
        (void)::dlclose(systemLibrary);
        systemLibrary = nullptr;
    }
    if (coreFoundationLibrary != nullptr)
    {
        (void)::dlclose(coreFoundationLibrary);
        coreFoundationLibrary = nullptr;
    }
    if (securityLibrary != nullptr)
    {
        (void)::dlclose(securityLibrary);
        securityLibrary = nullptr;
    }
    if (networkLibrary != nullptr)
    {
        (void)::dlclose(networkLibrary);
        networkLibrary = nullptr;
    }
#endif
    importToMemoryOnlyKey = nullptr;
    cfBooleanTrue         = nullptr;
    initialized           = false;
    return Result(true);
}
} // namespace SC
