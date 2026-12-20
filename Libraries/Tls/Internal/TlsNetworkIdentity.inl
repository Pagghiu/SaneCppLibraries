// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

namespace SC
{
namespace
{
template <typename FunctionType>
static FunctionType tlsNetworkFunction(void* symbol)
{
    FunctionType function = nullptr;
    static_assert(sizeof(function) == sizeof(symbol), "Network.framework function pointer size");
    memcpy(&function, &symbol, sizeof(function));
    return function;
}
} // namespace

TlsNetworkIdentity::TlsNetworkIdentity() {}

TlsNetworkIdentity::~TlsNetworkIdentity()
{
    if (isInitialized())
    {
        (void)close();
    }
}

Result TlsNetworkIdentity::init(TlsNetworkRuntime& runtime, const TlsPkcs12Identity& identity)
{
    SC_TRY((not isInitialized())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityAlreadyInitialized));
    SC_TRY((runtime.isInitialized())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityRuntimeNotInitialized));
    SC_TRY((runtime.supportsServerIdentity())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityMemoryPKCS12ImportUnavailable));
    SC_TRY((not identity.data.empty())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityPKCS12IdentityEmpty));
    SC_TRY((identity.password.getEncoding() != StringEncoding::Utf16)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityPKCS12PasswordNotUTF16));
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    using DataCreateFunction       = void* (*)(void*, const unsigned char*, long);
    using StringCreateFunction     = void* (*)(void*, const unsigned char*, long, uint32_t, uint8_t);
    using DictionaryCreateFunction = void* (*)(void*, const void**, const void**, long, const void*, const void*);
    using ArrayCountFunction       = long (*)(const void*);
    using ArrayValueFunction       = const void* (*)(const void*, long);
    using DictionaryValueFunction  = const void* (*)(const void*, const void*);
    using RetainFunction           = const void* (*)(const void*);
    using ReleaseFunction          = void (*)(const void*);
    using Pkcs12ImportFunction     = int32_t (*)(const void*, const void*, const void**);
    using IdentityCreateFunction   = void* (*)(const void*, const void*);

    const long identityLength = static_cast<long>(identity.data.sizeInBytes());
    SC_TRY((static_cast<size_t>(identityLength) == identity.data.sizeInBytes())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityPKCS12IdentityTooLarge));
    const long passwordLength = static_cast<long>(identity.password.sizeInBytes());
    SC_TRY((static_cast<size_t>(passwordLength) == identity.password.sizeInBytes())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityPKCS12PasswordTooLarge));

    const auto dataCreate       = tlsNetworkFunction<DataCreateFunction>(runtime.cfDataCreate);
    const auto stringCreate     = tlsNetworkFunction<StringCreateFunction>(runtime.cfStringCreate);
    const auto dictionaryCreate = tlsNetworkFunction<DictionaryCreateFunction>(runtime.cfDictionaryCreate);
    const auto arrayCount       = tlsNetworkFunction<ArrayCountFunction>(runtime.cfArrayGetCount);
    const auto arrayValue       = tlsNetworkFunction<ArrayValueFunction>(runtime.cfArrayGetValue);
    const auto dictionaryValue  = tlsNetworkFunction<DictionaryValueFunction>(runtime.cfDictionaryGetValue);
    const auto retain           = tlsNetworkFunction<RetainFunction>(runtime.cfRetain);
    const auto release          = tlsNetworkFunction<ReleaseFunction>(runtime.cfRelease);
    const auto pkcs12Import     = tlsNetworkFunction<Pkcs12ImportFunction>(runtime.pkcs12Import);
    const auto identityCreate   = tlsNetworkFunction<IdentityCreateFunction>(runtime.identityCreate);

    const void* identityData =
        dataCreate(nullptr, reinterpret_cast<const unsigned char*>(identity.data.data()), identityLength);
    SC_TRY((identityData != nullptr)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityPKCS12DataCreationFailed));

    static constexpr unsigned char EmptyPassword[] = "";
    const unsigned char*           passwordBytes =
        identity.password.isEmpty()
                      ? EmptyPassword
                      : reinterpret_cast<const unsigned char*>(identity.password.bytesWithoutTerminator());
    const void* passwordString = stringCreate(nullptr, passwordBytes, passwordLength, 0x08000100, false);
    if (passwordString == nullptr)
    {
        release(identityData);
        return Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityPKCS12PasswordCreationFailed);
    }

    const void* keys[]   = {runtime.importPassphraseKey, runtime.importToMemoryOnlyKey};
    const void* values[] = {passwordString, runtime.cfBooleanTrue};
    const void* options  = dictionaryCreate(nullptr, keys, values, 2, runtime.cfDictionaryKeyCallbacks,
                                            runtime.cfDictionaryValueCallbacks);
    if (options == nullptr)
    {
        release(passwordString);
        release(identityData);
        return Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityPKCS12OptionsCreationFailed);
    }

    const void*   importedItems = nullptr;
    const int32_t importStatus  = pkcs12Import(identityData, options, &importedItems);
    release(options);
    release(passwordString);
    release(identityData);
    if (importStatus != 0 or importedItems == nullptr or arrayCount(importedItems) == 0)
    {
        if (importedItems != nullptr)
        {
            release(importedItems);
        }
        return Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityPKCS12ImportFailed);
    }

    const void* importedItem           = arrayValue(importedItems, 0);
    const void* nativeIdentity         = dictionaryValue(importedItem, runtime.importIdentityKey);
    const void* nativeCertificateChain = dictionaryValue(importedItem, runtime.importCertificateChainKey);
    if (nativeIdentity != nullptr and nativeCertificateChain != nullptr)
    {
        networkIdentity  = identityCreate(nativeIdentity, nativeCertificateChain);
        certificateChain = retain(nativeCertificateChain);
    }
    release(importedItems);
    if (networkIdentity == nullptr or certificateChain == nullptr)
    {
        if (networkIdentity != nullptr)
        {
            tlsNetworkFunction<ReleaseFunction>(runtime.securityRelease)(networkIdentity);
            networkIdentity = nullptr;
        }
        if (certificateChain != nullptr)
        {
            release(certificateChain);
            certificateChain = nullptr;
        }
        return Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityPKCS12IdentityHasNoPrivateKey);
    }
    ownerRuntime = &runtime;
    ownerRuntime->activeIdentities += 1;
    return Result(true);
#else
    (void)runtime;
    (void)identity;
    return Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityNetworkFrameworkRequiresAppleClangBlocks);
#endif
}

Result TlsNetworkIdentity::initPem(TlsNetworkRuntime& runtime, const TlsCertificateChain& input)
{
    if (isInitialized())
        return Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityAlreadyInitialized);
    if (not runtime.isInitialized())
        return Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityRuntimeNotInitialized);

    const void* identity = nullptr;
    SC_TRY(importApplePem(runtime.securityLibrary, runtime.coreFoundationLibrary, input, identity, certificateChain));
    const auto release = tlsNetworkFunction<void (*)(const void*)>(runtime.cfRelease);
    const auto create  = tlsNetworkFunction<void* (*)(const void*, const void*)>(runtime.identityCreate);
    networkIdentity    = create(identity, certificateChain);
    release(identity);
    if (not networkIdentity)
    {
        release(certificateChain);
        certificateChain = nullptr;
        return Result::Error(TlsResultCategory, TlsError::ApplePemIdentityInvalid);
    }
    ownerRuntime = &runtime;
    ++runtime.activeIdentities;
    return Result(true);
}

Result TlsNetworkIdentity::close()
{
    SC_TRY((ownerRuntime != nullptr and ownerRuntime->isInitialized())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkIdentityRuntimeOutliveIdentity));
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    using ReleaseFunction = void (*)(const void*);
    if (networkIdentity != nullptr)
    {
        tlsNetworkFunction<ReleaseFunction>(ownerRuntime->securityRelease)(networkIdentity);
    }
    if (certificateChain != nullptr)
    {
        tlsNetworkFunction<ReleaseFunction>(ownerRuntime->cfRelease)(certificateChain);
    }
#endif
    ownerRuntime->activeIdentities -= 1;
    networkIdentity  = nullptr;
    certificateChain = nullptr;
    ownerRuntime     = nullptr;
    return Result(true);
}
} // namespace SC
