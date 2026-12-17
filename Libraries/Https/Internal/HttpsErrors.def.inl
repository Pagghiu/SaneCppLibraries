// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

// Included by the enum and optional formatter. Append new codes and never reuse gaps.
// clang-format off
SC_HTTPS_ERROR(1, TransportNegotiatedUnsupportedApplicationProtocol,
    "Transport negotiated an unsupported application protocol")
SC_HTTPS_ERROR(2, ClientTransportHTTPConnectionMissing, "HTTP connection missing")
SC_HTTPS_ERROR(3, ClientTransportIPv6LiteralsAreNotSupported, "IPv6 literals are not supported")
SC_HTTPS_ERROR(4, ClientTransportTLSHandshakeTimedOut, "TLS handshake timed out")
SC_HTTPS_ERROR(5, ClientTransportTLSServerNameConflictsWithURLAuthority, "TLS server name conflicts with URL authority")
SC_HTTPS_ERROR(6, ClientTransportURLHostnameMissing, "URL hostname missing")
SC_HTTPS_ERROR(7, ClientTransportURLHostnameNotUTF16, "URL hostname must not be UTF16")
SC_HTTPS_ERROR(8, ClientTransportURLHostnameTooLong, "URL hostname too long")
SC_HTTPS_ERROR(9, ClientTransportURLMissing, "URL missing")
SC_HTTPS_ERROR(10, ClientTransportUnicodeIDNAHostnamesAreNotSupported, "Unicode IDNA hostnames are not supported")
SC_HTTPS_ERROR(11, ClientTransportAlreadyAttachedToAnotherClient, "Already attached to another client")
SC_HTTPS_ERROR(12, ClientTransportCompletionMissing, "Completion missing")
SC_HTTPS_ERROR(13, ClientTransportEventLoopMissing, "Event loop missing")
SC_HTTPS_ERROR(14, ClientTransportFailureCallbackMissing, "Failure callback missing")
SC_HTTPS_ERROR(15, ClientTransportInvalidDNSHostname, "Invalid DNS hostname")
SC_HTTPS_ERROR(16, ClientTransportSupportsHttp11ALPN, "Only supports http/1.1 ALPN")
SC_HTTPS_ERROR(17, ClientTransportOptionsChangedWhileTLSConnectionActive,
    "Options changed while a TLS connection is active")
SC_HTTPS_ERROR(18, ClientTransportServerNameMissing, "Server name missing")
SC_HTTPS_ERROR(19, ClientTransportServerNameNotUTF16, "Server name must not be UTF16")
SC_HTTPS_ERROR(20, ClientTransportServerNameTooLong, "Server name too long")
SC_HTTPS_ERROR(21, ClientTransportShutdownCompletionMissing, "Shutdown completion missing")
SC_HTTPS_ERROR(22, ClientTransportTrailingDotHostnamesAreNotSupported, "Trailing-dot hostnames are not supported")
SC_HTTPS_ERROR(23, ClientTransportUnsupportedURLScheme, "Unsupported URL scheme")
SC_HTTPS_ERROR(24, ClientTransportVerifiedIPv4LiteralsAreNotSupported, "Verified IPv4 literals are not supported")
SC_HTTPS_ERROR(25, ClientTransportWildcardHostnamesAreNotSupported, "Wildcard hostnames are not supported")
SC_HTTPS_ERROR(26, ClientTransportCloseRequiresHttpAsyncClientClose, "Requires HttpAsyncClient::close")
SC_HTTPS_ERROR(57, ServerTransportHTTPConnectionMissing, "HTTP connection missing")
SC_HTTPS_ERROR(58, ServerTransportTLSConnectionStorageAlreadyActive, "TLS connection storage is already active")
SC_HTTPS_ERROR(59, ServerTransportTLSHandshakeTimedOut, "TLS handshake timed out")
SC_HTTPS_ERROR(60, ServerTransportCompletionMissing, "Completion missing")
SC_HTTPS_ERROR(61, ServerTransportConnectionNotActive, "Connection is not active")
SC_HTTPS_ERROR(62, ServerTransportConnectionStorageDoesNotMatchHTTPServerStorage,
    "Connection storage does not match HTTP server storage")
SC_HTTPS_ERROR(63, ServerTransportConnectionStorageMissing, "Connection storage missing")
SC_HTTPS_ERROR(64, ServerTransportEventLoopMissing, "Event loop missing")
SC_HTTPS_ERROR(66, ServerTransportAlreadyAttached, "Is already attached")
SC_HTTPS_ERROR(67, ServerTransportSupportsHttp11ALPN, "Only supports http/1.1 ALPN")
SC_HTTPS_ERROR(68, ServerTransportRequiresConnectionStorage, "Requires connection storage")
SC_HTTPS_ERROR(69, ServerTransportCloseRequiresStoppedHTTPServer, "Requires stopped HTTP server")
SC_HTTPS_ERROR(70, ServerTransportInitRequiresStoppedHTTPServer, "Requires stopped HTTP server")
SC_HTTPS_ERROR(71, ServerInvalidConfiguration, "Expected a nonzero port, request and error handlers, and consistent TLS settings")
// clang-format on
