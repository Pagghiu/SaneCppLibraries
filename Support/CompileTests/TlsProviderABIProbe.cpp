// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

// This maintenance-only probe intentionally includes provider headers. Tls.cpp does not.

template <typename Left, typename Right>
struct TlsABISame
{
    static constexpr bool value = false;
};

template <typename Type>
struct TlsABISame<Type, Type>
{
    static constexpr bool value = true;
};

#define SC_TLS_ABI_EXPECT(Symbol, Signature)                                                                           \
    static_assert(TlsABISame<decltype(&Symbol), Signature>::value, #Symbol " ABI")

#if defined(__APPLE__)

#include <CoreFoundation/CFData.h>
#include <CoreFoundation/CFDate.h>
#include <CoreFoundation/CFError.h>
#include <CoreFoundation/CFNumber.h>
#include <CoreFoundation/CFString.h>
#include <Network/Network.h>
#include <Security/SecAccess.h>
#include <Security/SecImportExport.h>
#include <Security/SecKeychain.h>
#include <Security/SecProtocolMetadata.h>
#include <Security/SecProtocolOptions.h>
#include <Security/SecTrust.h>
#include <Security/SecureTransport.h>

SC_TLS_ABI_EXPECT(SSLCreateContext, SSLContextRef (*)(CFAllocatorRef, SSLProtocolSide, SSLConnectionType));
SC_TLS_ABI_EXPECT(SSLSetIOFuncs, OSStatus (*)(SSLContextRef, SSLReadFunc, SSLWriteFunc));
SC_TLS_ABI_EXPECT(SSLSetConnection, OSStatus (*)(SSLContextRef, SSLConnectionRef));
SC_TLS_ABI_EXPECT(SSLSetPeerDomainName, OSStatus (*)(SSLContextRef, const char*, size_t));
SC_TLS_ABI_EXPECT(SSLSetSessionOption, OSStatus (*)(SSLContextRef, SSLSessionOption, Boolean));
SC_TLS_ABI_EXPECT(SSLSetProtocolVersionMin, OSStatus (*)(SSLContextRef, SSLProtocol));
SC_TLS_ABI_EXPECT(SSLSetProtocolVersionMax, OSStatus (*)(SSLContextRef, SSLProtocol));
SC_TLS_ABI_EXPECT(SSLCopyPeerTrust, OSStatus (*)(SSLContextRef, SecTrustRef*));
SC_TLS_ABI_EXPECT(SecTrustSetAnchorCertificates, OSStatus (*)(SecTrustRef, CFArrayRef));
SC_TLS_ABI_EXPECT(SecTrustSetAnchorCertificatesOnly, OSStatus (*)(SecTrustRef, Boolean));
SC_TLS_ABI_EXPECT(SecTrustEvaluateWithError, bool (*)(SecTrustRef, CFErrorRef*));
SC_TLS_ABI_EXPECT(CFErrorGetCode, CFIndex (*)(CFErrorRef));
SC_TLS_ABI_EXPECT(SSLSetCertificate, OSStatus (*)(SSLContextRef, CFArrayRef));
SC_TLS_ABI_EXPECT(SSLHandshake, OSStatus (*)(SSLContextRef));
SC_TLS_ABI_EXPECT(SSLRead, OSStatus (*)(SSLContextRef, void*, size_t, size_t*));
SC_TLS_ABI_EXPECT(SSLWrite, OSStatus (*)(SSLContextRef, const void*, size_t, size_t*));
SC_TLS_ABI_EXPECT(SSLClose, OSStatus (*)(SSLContextRef));
SC_TLS_ABI_EXPECT(SSLGetNegotiatedProtocolVersion, OSStatus (*)(SSLContextRef, SSLProtocol*));
SC_TLS_ABI_EXPECT(CFDataCreate, CFDataRef (*)(CFAllocatorRef, const UInt8*, CFIndex));
SC_TLS_ABI_EXPECT(CFStringCreateWithBytes,
                  CFStringRef (*)(CFAllocatorRef, const UInt8*, CFIndex, CFStringEncoding, Boolean));
SC_TLS_ABI_EXPECT(CFDictionaryCreate,
                  CFDictionaryRef (*)(CFAllocatorRef, const void**, const void**, CFIndex,
                                      const CFDictionaryKeyCallBacks*, const CFDictionaryValueCallBacks*));
SC_TLS_ABI_EXPECT(CFArrayCreate, CFArrayRef (*)(CFAllocatorRef, const void**, CFIndex, const CFArrayCallBacks*));
SC_TLS_ABI_EXPECT(CFArrayCreateMutable, CFMutableArrayRef (*)(CFAllocatorRef, CFIndex, const CFArrayCallBacks*));
SC_TLS_ABI_EXPECT(CFArrayAppendValue, void (*)(CFMutableArrayRef, const void*));
SC_TLS_ABI_EXPECT(CFArrayGetCount, CFIndex (*)(CFArrayRef));
SC_TLS_ABI_EXPECT(CFArrayGetValueAtIndex, const void* (*)(CFArrayRef, CFIndex));
SC_TLS_ABI_EXPECT(CFDictionaryGetValue, const void* (*)(CFDictionaryRef, const void*));
SC_TLS_ABI_EXPECT(CFRelease, void (*)(CFTypeRef));
SC_TLS_ABI_EXPECT(SecItemImport, OSStatus (*)(CFDataRef, CFStringRef, SecExternalFormat*, SecExternalItemType*,
                                              SecItemImportExportFlags, const SecItemImportExportKeyParameters*,
                                              SecKeychainRef, CFArrayRef*));
SC_TLS_ABI_EXPECT(SecPKCS12Import, OSStatus (*)(CFDataRef, CFDictionaryRef, CFArrayRef*));
SC_TLS_ABI_EXPECT(SecCertificateCreateWithData, SecCertificateRef (*)(CFAllocatorRef, CFDataRef));
SC_TLS_ABI_EXPECT(SecAccessCreate, OSStatus (*)(CFStringRef, CFArrayRef, SecAccessRef*));
SC_TLS_ABI_EXPECT(SecKeychainCreate,
                  OSStatus (*)(const char*, UInt32, const void*, Boolean, SecAccessRef, SecKeychainRef*));
SC_TLS_ABI_EXPECT(SecKeychainDelete, OSStatus (*)(SecKeychainRef));

using SCTlsSecureTransportReadMirror  = int32_t (*)(const void*, void*, size_t*);
using SCTlsSecureTransportWriteMirror = int32_t (*)(const void*, const void*, size_t*);

static_assert(TlsABISame<SSLReadFunc, SCTlsSecureTransportReadMirror>::value, "SSLReadFunc ABI");
static_assert(TlsABISame<SSLWriteFunc, SCTlsSecureTransportWriteMirror>::value, "SSLWriteFunc ABI");
static_assert(sizeof(Boolean) == sizeof(unsigned char), "Boolean ABI");
static_assert(sizeof(CFIndex) == sizeof(long), "CFIndex ABI");
static_assert(noErr == 0, "noErr value");
static_assert(errSSLWouldBlock == -9803, "errSSLWouldBlock value");
static_assert(errSSLClosedGraceful == -9805, "errSSLClosedGraceful value");
static_assert(errSSLXCertChainInvalid == -9807, "errSSLXCertChainInvalid value");
static_assert(errSSLBadCert == -9808, "errSSLBadCert value");
static_assert(errSSLUnknownRootCert == -9812, "errSSLUnknownRootCert value");
static_assert(errSSLCertExpired == -9814, "errSSLCertExpired value");
static_assert(errSSLPeerHandshakeFail == -9824, "errSSLPeerHandshakeFail value");
static_assert(errSSLServerAuthCompleted == -9841, "errSSLServerAuthCompleted value");
static_assert(errSSLHostNameMismatch == -9843, "errSSLHostNameMismatch value");
static_assert(errSSLBadCertificateStatusResponse == -9862, "errSSLBadCertificateStatusResponse value");
static_assert(kSSLClientSide == 1, "kSSLClientSide value");
static_assert(kSSLServerSide == 0, "kSSLServerSide value");
static_assert(kSSLStreamType == 0, "kSSLStreamType value");
static_assert(kSSLProtocolUnknown == 0, "kSSLProtocolUnknown value");
static_assert(kTLSProtocol1 == 4, "kTLSProtocol1 value");
static_assert(kTLSProtocol11 == 7, "kTLSProtocol11 value");
static_assert(kTLSProtocol12 == 8, "kTLSProtocol12 value");
static_assert(kSSLSessionOptionBreakOnServerAuth == 0, "kSSLSessionOptionBreakOnServerAuth value");
static_assert(kSecFormatPEMSequence == 10, "kSecFormatPEMSequence value");
static_assert(kSecItemTypeAggregate == 5, "kSecItemTypeAggregate value");
static_assert(kCFStringEncodingUTF8 == 0x08000100, "kCFStringEncodingUTF8 value");
static_assert(TlsABISame<decltype(kCFBooleanTrue), const CFBooleanRef>::value, "kCFBooleanTrue ABI");
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 150000
static_assert(TlsABISame<decltype(kSecImportToMemoryOnly), const CFStringRef>::value, "kSecImportToMemoryOnly ABI");
#endif
static_assert(TlsABISame<decltype(kSecImportExportKeychain), const CFStringRef>::value, "kSecImportExportKeychain ABI");
static_assert(TlsABISame<decltype(kSecImportExportAccess), const CFStringRef>::value, "kSecImportExportAccess ABI");

SC_TLS_ABI_EXPECT(nw_parameters_create_secure_tcp, nw_parameters_t (*)(nw_parameters_configure_protocol_block_t,
                                                                       nw_parameters_configure_protocol_block_t));
SC_TLS_ABI_EXPECT(nw_tls_copy_sec_protocol_options, sec_protocol_options_t (*)(nw_protocol_options_t));
SC_TLS_ABI_EXPECT(sec_protocol_options_set_min_tls_protocol_version,
                  void (*)(sec_protocol_options_t, tls_protocol_version_t));
SC_TLS_ABI_EXPECT(sec_protocol_options_set_max_tls_protocol_version,
                  void (*)(sec_protocol_options_t, tls_protocol_version_t));
SC_TLS_ABI_EXPECT(sec_protocol_options_set_tls_server_name, void (*)(sec_protocol_options_t, const char*));
SC_TLS_ABI_EXPECT(sec_protocol_options_add_tls_application_protocol, void (*)(sec_protocol_options_t, const char*));
SC_TLS_ABI_EXPECT(sec_protocol_options_set_local_identity, void (*)(sec_protocol_options_t, sec_identity_t));
SC_TLS_ABI_EXPECT(sec_protocol_options_set_verify_block,
                  void (*)(sec_protocol_options_t, sec_protocol_verify_t, dispatch_queue_t));
SC_TLS_ABI_EXPECT(sec_identity_create_with_certificates, sec_identity_t (*)(SecIdentityRef, CFArrayRef));
SC_TLS_ABI_EXPECT(sec_trust_copy_ref, SecTrustRef (*)(sec_trust_t));

SC_TLS_ABI_EXPECT(nw_endpoint_create_host, nw_endpoint_t (*)(const char*, const char*));
SC_TLS_ABI_EXPECT(nw_connection_create, nw_connection_t (*)(nw_endpoint_t, nw_parameters_t));
SC_TLS_ABI_EXPECT(nw_connection_set_queue, void (*)(nw_connection_t, dispatch_queue_t));
SC_TLS_ABI_EXPECT(nw_connection_set_state_changed_handler,
                  void (*)(nw_connection_t, nw_connection_state_changed_handler_t));
SC_TLS_ABI_EXPECT(nw_connection_start, void (*)(nw_connection_t));
SC_TLS_ABI_EXPECT(nw_connection_cancel, void (*)(nw_connection_t));
SC_TLS_ABI_EXPECT(nw_connection_force_cancel, void (*)(nw_connection_t));
SC_TLS_ABI_EXPECT(nw_connection_receive,
                  void (*)(nw_connection_t, uint32_t, uint32_t, nw_connection_receive_completion_t));
SC_TLS_ABI_EXPECT(nw_connection_send, void (*)(nw_connection_t, dispatch_data_t, nw_content_context_t, bool,
                                               nw_connection_send_completion_t));
SC_TLS_ABI_EXPECT(nw_content_context_get_is_final, bool (*)(nw_content_context_t));

SC_TLS_ABI_EXPECT(nw_listener_create_with_port, nw_listener_t (*)(const char*, nw_parameters_t));
SC_TLS_ABI_EXPECT(nw_listener_set_queue, void (*)(nw_listener_t, dispatch_queue_t));
SC_TLS_ABI_EXPECT(nw_listener_set_state_changed_handler, void (*)(nw_listener_t, nw_listener_state_changed_handler_t));
SC_TLS_ABI_EXPECT(nw_listener_set_new_connection_handler,
                  void (*)(nw_listener_t, nw_listener_new_connection_handler_t));
SC_TLS_ABI_EXPECT(nw_listener_get_port, uint16_t (*)(nw_listener_t));
SC_TLS_ABI_EXPECT(nw_listener_start, void (*)(nw_listener_t));
SC_TLS_ABI_EXPECT(nw_listener_cancel, void (*)(nw_listener_t));

SC_TLS_ABI_EXPECT(nw_protocol_copy_tls_definition, nw_protocol_definition_t (*)());
SC_TLS_ABI_EXPECT(nw_connection_copy_protocol_metadata,
                  nw_protocol_metadata_t (*)(nw_connection_t, nw_protocol_definition_t));
SC_TLS_ABI_EXPECT(nw_tls_copy_sec_protocol_metadata, sec_protocol_metadata_t (*)(nw_protocol_metadata_t));
SC_TLS_ABI_EXPECT(sec_protocol_metadata_get_negotiated_tls_protocol_version,
                  tls_protocol_version_t (*)(sec_protocol_metadata_t));
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 150500
SC_TLS_ABI_EXPECT(sec_protocol_metadata_copy_negotiated_protocol, const char* (*)(sec_protocol_metadata_t));
#endif
SC_TLS_ABI_EXPECT(nw_error_get_error_code, int (*)(nw_error_t));
SC_TLS_ABI_EXPECT(nw_retain, void* (*)(void*));
SC_TLS_ABI_EXPECT(nw_release, void (*)(void*));
SC_TLS_ABI_EXPECT(sec_release, void (*)(void*));
SC_TLS_ABI_EXPECT(dispatch_retain, void (*)(dispatch_object_t));
SC_TLS_ABI_EXPECT(dispatch_release, void (*)(dispatch_object_t));
SC_TLS_ABI_EXPECT(SecTrustSetAnchorCertificates, OSStatus (*)(SecTrustRef, CFArrayRef));
SC_TLS_ABI_EXPECT(SecTrustSetAnchorCertificatesOnly, OSStatus (*)(SecTrustRef, Boolean));
SC_TLS_ABI_EXPECT(SecTrustEvaluateWithError, bool (*)(SecTrustRef, CFErrorRef*));
SC_TLS_ABI_EXPECT(SecTrustSetVerifyDate, OSStatus (*)(SecTrustRef, CFDateRef));
SC_TLS_ABI_EXPECT(CFErrorGetCode, CFIndex (*)(CFErrorRef));
SC_TLS_ABI_EXPECT(CFDateCreate, CFDateRef (*)(CFAllocatorRef, CFAbsoluteTime));

static_assert(nw_listener_state_ready == 2, "nw_listener_state_ready value");
static_assert(nw_listener_state_failed == 3, "nw_listener_state_failed value");
static_assert(nw_listener_state_cancelled == 4, "nw_listener_state_cancelled value");
static_assert(nw_connection_state_waiting == 1, "nw_connection_state_waiting value");
static_assert(nw_connection_state_ready == 3, "nw_connection_state_ready value");
static_assert(nw_connection_state_failed == 4, "nw_connection_state_failed value");
static_assert(nw_connection_state_cancelled == 5, "nw_connection_state_cancelled value");
static_assert(tls_protocol_version_TLSv12 == 0x0303, "TLS 1.2 wire version");
static_assert(tls_protocol_version_TLSv13 == 0x0304, "TLS 1.3 wire version");

#include "TlsOpenSSLABIProbe.inl"

#elif defined(_WIN32)

#define SECURITY_WIN32 1
#include <Windows.h>
#include <ncrypt.h>
#include <schannel.h>
#include <security.h>
#include <wincrypt.h>

static_assert(TlsABISame<decltype(&AcquireCredentialsHandleA), ACQUIRE_CREDENTIALS_HANDLE_FN_A>::value,
              "AcquireCredentialsHandleA ABI");
static_assert(TlsABISame<decltype(&FreeCredentialsHandle), FREE_CREDENTIALS_HANDLE_FN>::value,
              "FreeCredentialsHandle ABI");
static_assert(TlsABISame<decltype(&InitializeSecurityContextA), INITIALIZE_SECURITY_CONTEXT_FN_A>::value,
              "InitializeSecurityContextA ABI");
static_assert(TlsABISame<decltype(&AcceptSecurityContext), ACCEPT_SECURITY_CONTEXT_FN>::value,
              "AcceptSecurityContext ABI");
static_assert(TlsABISame<decltype(&DeleteSecurityContext), DELETE_SECURITY_CONTEXT_FN>::value,
              "DeleteSecurityContext ABI");
static_assert(TlsABISame<decltype(&QueryContextAttributesA), QUERY_CONTEXT_ATTRIBUTES_FN_A>::value,
              "QueryContextAttributesA ABI");
static_assert(TlsABISame<decltype(&EncryptMessage), ENCRYPT_MESSAGE_FN>::value, "EncryptMessage ABI");
static_assert(TlsABISame<decltype(&DecryptMessage), DECRYPT_MESSAGE_FN>::value, "DecryptMessage ABI");
static_assert(TlsABISame<decltype(&ApplyControlToken), APPLY_CONTROL_TOKEN_FN>::value, "ApplyControlToken ABI");
static_assert(TlsABISame<decltype(&CompleteAuthToken), COMPLETE_AUTH_TOKEN_FN>::value, "CompleteAuthToken ABI");
SC_TLS_ABI_EXPECT(PFXImportCertStore, HCERTSTORE(WINAPI*)(CRYPT_DATA_BLOB*, LPCWSTR, DWORD));
SC_TLS_ABI_EXPECT(PFXExportCertStoreEx, BOOL(WINAPI*)(HCERTSTORE, CRYPT_DATA_BLOB*, LPCWSTR, void*, DWORD));
SC_TLS_ABI_EXPECT(CertEnumCertificatesInStore, PCCERT_CONTEXT(WINAPI*)(HCERTSTORE, PCCERT_CONTEXT));
SC_TLS_ABI_EXPECT(CertDuplicateCertificateContext, PCCERT_CONTEXT(WINAPI*)(PCCERT_CONTEXT));
SC_TLS_ABI_EXPECT(CertSetCertificateContextProperty, BOOL(WINAPI*)(PCCERT_CONTEXT, DWORD, DWORD, const void*));
SC_TLS_ABI_EXPECT(CertOpenStore, HCERTSTORE(WINAPI*)(LPCSTR, DWORD, HCRYPTPROV_LEGACY, DWORD, const void*));
SC_TLS_ABI_EXPECT(CertAddEncodedCertificateToStore,
                  BOOL(WINAPI*)(HCERTSTORE, DWORD, const BYTE*, DWORD, DWORD, PCCERT_CONTEXT*));
SC_TLS_ABI_EXPECT(CertFindCertificateInStore,
                  PCCERT_CONTEXT(WINAPI*)(HCERTSTORE, DWORD, DWORD, DWORD, const void*, PCCERT_CONTEXT));
SC_TLS_ABI_EXPECT(CertFreeCertificateContext, BOOL(WINAPI*)(PCCERT_CONTEXT));
SC_TLS_ABI_EXPECT(CertCloseStore, BOOL(WINAPI*)(HCERTSTORE, DWORD));
SC_TLS_ABI_EXPECT(CertGetCertificateContextProperty, BOOL(WINAPI*)(PCCERT_CONTEXT, DWORD, void*, DWORD*));
SC_TLS_ABI_EXPECT(CryptAcquireContextW, BOOL(WINAPI*)(HCRYPTPROV*, LPCWSTR, LPCWSTR, DWORD, DWORD));
SC_TLS_ABI_EXPECT(NCryptOpenStorageProvider, SECURITY_STATUS(WINAPI*)(NCRYPT_PROV_HANDLE*, LPCWSTR, DWORD));
SC_TLS_ABI_EXPECT(NCryptOpenKey,
                  SECURITY_STATUS(WINAPI*)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE*, LPCWSTR, DWORD, DWORD));
SC_TLS_ABI_EXPECT(NCryptDeleteKey, SECURITY_STATUS(WINAPI*)(NCRYPT_KEY_HANDLE, DWORD));
SC_TLS_ABI_EXPECT(NCryptFreeObject, SECURITY_STATUS(WINAPI*)(NCRYPT_HANDLE));

#elif defined(__linux__)

#include <gnutls/gnutls.h>

SC_TLS_ABI_EXPECT(gnutls_init, int (*)(gnutls_session_t*, unsigned int));
SC_TLS_ABI_EXPECT(gnutls_deinit, void (*)(gnutls_session_t));
SC_TLS_ABI_EXPECT(gnutls_handshake, int (*)(gnutls_session_t));
SC_TLS_ABI_EXPECT(gnutls_record_recv, ssize_t (*)(gnutls_session_t, void*, size_t));
SC_TLS_ABI_EXPECT(gnutls_record_send, ssize_t (*)(gnutls_session_t, const void*, size_t));
SC_TLS_ABI_EXPECT(gnutls_bye, int (*)(gnutls_session_t, gnutls_close_request_t));
SC_TLS_ABI_EXPECT(gnutls_set_default_priority, int (*)(gnutls_session_t));
SC_TLS_ABI_EXPECT(gnutls_priority_set_direct, int (*)(gnutls_session_t, const char*, const char**));
SC_TLS_ABI_EXPECT(gnutls_credentials_set, int (*)(gnutls_session_t, gnutls_credentials_type_t, void*));
SC_TLS_ABI_EXPECT(gnutls_server_name_set, int (*)(gnutls_session_t, gnutls_server_name_type_t, const void*, size_t));
SC_TLS_ABI_EXPECT(gnutls_certificate_allocate_credentials, int (*)(gnutls_certificate_credentials_t*));
SC_TLS_ABI_EXPECT(gnutls_certificate_free_credentials, void (*)(gnutls_certificate_credentials_t));
SC_TLS_ABI_EXPECT(gnutls_certificate_set_x509_trust_mem,
                  int (*)(gnutls_certificate_credentials_t, const gnutls_datum_t*, gnutls_x509_crt_fmt_t));
SC_TLS_ABI_EXPECT(gnutls_certificate_set_x509_trust_file,
                  int (*)(gnutls_certificate_credentials_t, const char*, gnutls_x509_crt_fmt_t));
SC_TLS_ABI_EXPECT(gnutls_certificate_set_x509_key_mem, int (*)(gnutls_certificate_credentials_t, const gnutls_datum_t*,
                                                               const gnutls_datum_t*, gnutls_x509_crt_fmt_t));
SC_TLS_ABI_EXPECT(gnutls_certificate_set_x509_system_trust, int (*)(gnutls_certificate_credentials_t));
SC_TLS_ABI_EXPECT(gnutls_session_set_verify_cert, void (*)(gnutls_session_t, const char*, unsigned int));
SC_TLS_ABI_EXPECT(gnutls_transport_set_ptr, void (*)(gnutls_session_t, gnutls_transport_ptr_t));
SC_TLS_ABI_EXPECT(gnutls_transport_set_pull_function, void (*)(gnutls_session_t, gnutls_pull_func));
SC_TLS_ABI_EXPECT(gnutls_transport_set_push_function, void (*)(gnutls_session_t, gnutls_push_func));
SC_TLS_ABI_EXPECT(gnutls_strerror, const char* (*)(int));
SC_TLS_ABI_EXPECT(gnutls_protocol_get_version, gnutls_protocol_t (*)(gnutls_session_t));
SC_TLS_ABI_EXPECT(gnutls_protocol_get_name, const char* (*)(gnutls_protocol_t));
SC_TLS_ABI_EXPECT(gnutls_ciphersuite_get, const char* (*)(gnutls_session_t));
SC_TLS_ABI_EXPECT(gnutls_alpn_set_protocols,
                  int (*)(gnutls_session_t, const gnutls_datum_t*, unsigned int, unsigned int));
SC_TLS_ABI_EXPECT(gnutls_alpn_get_selected_protocol, int (*)(gnutls_session_t, gnutls_datum_t*));
SC_TLS_ABI_EXPECT(gnutls_certificate_server_set_request, void (*)(gnutls_session_t, gnutls_certificate_request_t));

struct SCGnuTLSDatumMirror
{
    unsigned char* data;
    unsigned int   size;
};

static_assert(sizeof(gnutls_datum_t) == sizeof(SCGnuTLSDatumMirror), "gnutls_datum_t size");
static_assert(__builtin_offsetof(gnutls_datum_t, data) == __builtin_offsetof(SCGnuTLSDatumMirror, data),
              "gnutls_datum_t data offset");
static_assert(__builtin_offsetof(gnutls_datum_t, size) == __builtin_offsetof(SCGnuTLSDatumMirror, size),
              "gnutls_datum_t size offset");
static_assert(sizeof(ssize_t) == sizeof(void*), "GnuTLS ssize_t ABI");
static_assert(GNUTLS_SERVER == 1, "GNUTLS_SERVER value");
static_assert(GNUTLS_CLIENT == (1 << 1), "GNUTLS_CLIENT value");
static_assert(GNUTLS_NONBLOCK == (1 << 3), "GNUTLS_NONBLOCK value");
static_assert(GNUTLS_NO_SIGNAL == (1 << 6), "GNUTLS_NO_SIGNAL value");
static_assert(GNUTLS_NAME_DNS == 1, "GNUTLS_NAME_DNS value");
static_assert(GNUTLS_CRD_CERTIFICATE == 1, "GNUTLS_CRD_CERTIFICATE value");
static_assert(GNUTLS_X509_FMT_PEM == 1, "GNUTLS_X509_FMT_PEM value");
static_assert(GNUTLS_CERT_REQUIRE == 2, "GNUTLS_CERT_REQUIRE value");
static_assert(GNUTLS_ALPN_SERVER_PRECEDENCE == (1 << 1), "GNUTLS_ALPN_SERVER_PRECEDENCE value");
static_assert(GNUTLS_SHUT_WR == 1, "GNUTLS_SHUT_WR value");
static_assert(GNUTLS_E_AGAIN == -28, "GNUTLS_E_AGAIN value");
static_assert(GNUTLS_E_INTERRUPTED == -52, "GNUTLS_E_INTERRUPTED value");
static_assert(GNUTLS_TLS1_2 == 4, "GNUTLS_TLS1_2 value");
static_assert(GNUTLS_TLS1_3 == 5, "GNUTLS_TLS1_3 value");

#include "TlsOpenSSLABIProbe.inl"

#else
#error Tls provider ABI probe is supported only on Windows, Apple platforms, and Linux
#endif

int main() { return 0; }
