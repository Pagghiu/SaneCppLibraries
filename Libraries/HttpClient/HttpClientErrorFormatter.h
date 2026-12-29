// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once

#include "../Common/ResultErrorFormatter.h"
#include "HttpClientError.h"

namespace SC
{
/// @brief Format an HttpClient-owned error into caller-provided UTF-8 storage.
/// @details Include this optional header only where canonical English text is needed.
inline ResultErrorFormat formatHttpClientError(HttpClientError error, Span<char> output)
{
    ResultErrorFormatter formatter(output);
    switch (error)
    {
    case HttpClientError::RequestHeaderNameEmpty: formatter.append("HTTP client request header name is empty"); break;
    case HttpClientError::RequestHeaderNameInvalid:
        formatter.append("HTTP client request header name is invalid");
        break;
    case HttpClientError::RequestHeaderValueInvalid:
        formatter.append("HTTP client request header value is invalid");
        break;
    case HttpClientError::RequestTransferEncodingForbidden:
        formatter.append("HTTP client request Transfer-Encoding is controlled by body framing");
        break;
    case HttpClientError::RequestChunkedContentLengthConflict:
        formatter.append("HTTP client chunked request body cannot use Content-Length");
        break;
    case HttpClientError::RequestFixedBodyProviderUnexpected:
        formatter.append("HTTP client fixed request body cannot use a provider");
        break;
    case HttpClientError::RequestFixedBodySizeMismatch:
        formatter.append("HTTP client fixed request body size does not match its bytes");
        break;
    case HttpClientError::RequestStreamInlineBytesUnexpected:
        formatter.append("HTTP client streamed request body cannot use inline bytes");
        break;
    case HttpClientError::RequestStreamProviderMissing:
        formatter.append("HTTP client streamed request body requires a provider");
        break;
    case HttpClientError::RequestChunkedDeclaredSizeInvalid:
        formatter.append("HTTP client chunked request body cannot declare a fixed size");
        break;
    case HttpClientError::RequestBodyFramingInvalid:
        formatter.append("HTTP client request body framing is invalid");
        break;
    case HttpClientError::RequestUrlEmpty: formatter.append("HTTP client request URL is empty"); break;
    case HttpClientError::RequestUrlUnsafe:
        formatter.append("HTTP client request URL contains whitespace or control bytes");
        break;
    case HttpClientError::RequestUrlSchemeUnsupported:
        formatter.append("HTTP client request URL must use HTTP or HTTPS");
        break;
    case HttpClientError::RequestUrlHostEmpty: formatter.append("HTTP client request URL host is empty"); break;
    case HttpClientError::RequestMethodInvalid: formatter.append("HTTP client request method is invalid"); break;
    case HttpClientError::RequestRedirectModeInvalid: formatter.append("HTTP client redirect mode is invalid"); break;
    case HttpClientError::RequestProtocolPreferenceInvalid:
        formatter.append("HTTP client protocol preference is invalid");
        break;
    case HttpClientError::RequestTlsCaPathInvalid:
        formatter.append("HTTP client TLS CA path contains control bytes");
        break;
    case HttpClientError::RequestRedirectMethodInvalid:
        formatter.append("HTTP client redirect policy requires GET or HEAD");
        break;
    case HttpClientError::RequestRedirectBodyNotReplayable:
        formatter.append("HTTP client automatic redirects cannot rewind streamed request bodies");
        break;
    case HttpClientError::ProxyModeInvalid: formatter.append("HTTP client proxy mode is invalid"); break;
    case HttpClientError::ProxyUrlEmpty: formatter.append("HTTP client proxy URL is empty"); break;
    case HttpClientError::ProxyUrlSchemeUnsupported: formatter.append("HTTP client proxy URL must use HTTP"); break;
    case HttpClientError::ProxyUrlUnsafe:
        formatter.append("HTTP client proxy URL contains whitespace or control bytes");
        break;
    case HttpClientError::ProxyUrlHostEmpty: formatter.append("HTTP client proxy URL host is empty"); break;
    case HttpClientError::ProxyUrlPathUnsupported:
        formatter.append("HTTP client proxy URL must not include a path, query, or fragment");
        break;
    case HttpClientError::ProxyAuthorizationInvalid:
        formatter.append("HTTP client requires valid proxy authorization through proxy options");
        break;
    case HttpClientError::ProxyBypassListInvalid:
        formatter.append("HTTP client proxy bypass list contains invalid bytes");
        break;
    case HttpClientError::ProxyUrlWithoutHttpMode:
        formatter.append("HTTP client proxy URL requires HTTP proxy mode");
        break;
    case HttpClientError::ProxyAuthorizationWithoutHttpMode:
        formatter.append("HTTP client proxy authorization requires HTTP proxy mode");
        break;
    case HttpClientError::ProxyBypassListWithoutHttpMode:
        formatter.append("HTTP client proxy bypass list requires HTTP proxy mode");
        break;
    case HttpClientError::RedirectPolicyUnsupported:
        formatter.append("HTTP client redirect policy is unsupported");
        break;
    case HttpClientError::Http11OnlyUnsupported:
        formatter.append("HTTP client HTTP/1.1-only policy is unsupported");
        break;
    case HttpClientError::Http2PreferredUnsupported:
        formatter.append("HTTP client HTTP/2 preference is unsupported");
        break;
    case HttpClientError::Http2RequiredUnsupported:
        formatter.append("HTTP client required HTTP/2 policy is unsupported");
        break;
    case HttpClientError::TlsDisablePeerVerificationUnsupported:
        formatter.append("HTTP client disabling TLS peer verification is unsupported");
        break;
    case HttpClientError::TlsCustomCaPathUnsupported:
        formatter.append("HTTP client custom TLS CA path is unsupported");
        break;
    case HttpClientError::NoProxyPolicyUnsupported:
        formatter.append("HTTP client no-proxy policy is unsupported");
        break;
    case HttpClientError::HttpProxyPolicyUnsupported:
        formatter.append("HTTP client HTTP proxy policy is unsupported");
        break;
    case HttpClientError::ProxyAuthorizationUnsupported:
        formatter.append("HTTP client proxy authorization is unsupported");
        break;
    case HttpClientError::ProxyBypassListUnsupported:
        formatter.append("HTTP client proxy bypass list is unsupported");
        break;
    case HttpClientError::RequiredBackendUnavailable:
        formatter.append("HTTP client required backend is unavailable");
        break;
    case HttpClientError::RequiredFeatureUnsupported:
        formatter.append("HTTP client required feature is unsupported");
        break;
    case HttpClientError::ClientAlreadyInitialized: formatter.append("HTTP client is already initialized"); break;
    case HttpClientError::OperationClientNotInitialized:
        formatter.append("HTTP client operation requires an initialized client");
        break;
    case HttpClientError::OperationAlreadyInitialized:
        formatter.append("HTTP client operation is already initialized");
        break;
    case HttpClientError::ResponseBuffersMissing: formatter.append("HTTP client response buffers are missing"); break;
    case HttpClientError::ResponseBufferMemoryTooSmall:
        formatter.append("HTTP client response buffer memory is too small");
        break;
    case HttpClientError::ResponseBufferEmpty: formatter.append("HTTP client response buffer is empty"); break;
    case HttpClientError::OperationEventQueueMissing:
        formatter.append("HTTP client operation event queue is missing");
        break;
    case HttpClientError::OperationResponseHeadersMissing:
        formatter.append("HTTP client operation response header storage is missing");
        break;
    case HttpClientError::OperationResponseMetadataMissing:
        formatter.append("HTTP client operation response metadata storage is missing");
        break;
    case HttpClientError::OperationNotInitialized: formatter.append("HTTP client operation is not initialized"); break;
    case HttpClientError::OperationRequestInFlight:
        formatter.append("HTTP client operation already has a request in flight");
        break;
    case HttpClientError::RequestBodyDestinationEmpty:
        formatter.append("HTTP client request body destination is empty");
        break;
    case HttpClientError::RequestBodyProviderOverflow:
        formatter.append("HTTP client request body provider exceeded its destination");
        break;
    case HttpClientError::RequestBodyProviderStalled:
        formatter.append("HTTP client request body provider made no progress");
        break;
    case HttpClientError::RequestBodyDeclaredSizeExceeded:
        formatter.append("HTTP client request body exceeded its declared size");
        break;
    case HttpClientError::RequestBodyDeclaredSizeIncomplete:
        formatter.append("HTTP client request body ended before its declared size");
        break;
    case HttpClientError::ResponseBufferCapacityInsufficient:
        formatter.append("HTTP client response buffer cannot hold the requested data");
        break;
    case HttpClientError::RequestCancelled: formatter.append("HTTP client request was cancelled"); break;
    case HttpClientError::ResponseBufferIndexInvalid:
        formatter.append("HTTP client response buffer index is invalid");
        break;
    case HttpClientError::OperationResponseMissing:
        formatter.append("HTTP client operation response is missing");
        break;
    case HttpClientError::ResponseMetadataTooSmall:
        formatter.append("HTTP client response metadata buffer is too small");
        break;
    case HttpClientError::BlockingResponseBodyBufferTooSmall:
        formatter.append("HTTP client blocking response body buffer is too small");
        break;
    case HttpClientError::PlatformUnsupported: formatter.append("HTTP client platform is unsupported"); break;
    case HttpClientError::ContentCodingListEmpty: formatter.append("HTTP client content coding list is empty"); break;
    case HttpClientError::ContentCodingUnknown: formatter.append("HTTP client content coding is unknown"); break;
    case HttpClientError::AcceptEncodingOutputTooSmall:
        formatter.append("HTTP client Accept-Encoding output buffer is too small");
        break;
    case HttpClientError::SchedulerAlreadyInitialized:
        formatter.append("HTTP client scheduler is already initialized");
        break;
    case HttpClientError::SchedulerOperationsMissing:
        formatter.append("HTTP client scheduler operations are missing");
        break;
    case HttpClientError::SchedulerReadyStorageTooSmall:
        formatter.append("HTTP client scheduler ready storage is too small");
        break;
    case HttpClientError::SchedulerOperationNull: formatter.append("HTTP client scheduler operation is null"); break;
    case HttpClientError::SchedulerOperationNotInitialized:
        formatter.append("HTTP client scheduler operation is not initialized");
        break;
    case HttpClientError::SchedulerNotInitialized: formatter.append("HTTP client scheduler is not initialized"); break;
    case HttpClientError::SchedulerOperationNotRegistered:
        formatter.append("HTTP client scheduler operation is not registered");
        break;
    case HttpClientError::AsyncAlreadyInitialized:
        formatter.append("HTTP client async adapter is already initialized");
        break;
    case HttpClientError::AsyncResponseBuffersMissing:
        formatter.append("HTTP client async response buffers are missing");
        break;
    case HttpClientError::AsyncResponseReadQueueMissing:
        formatter.append("HTTP client async response read queue is missing");
        break;
    case HttpClientError::AsyncRequestWriteQueueMissing:
        formatter.append("HTTP client async request write queue is missing");
        break;
    case HttpClientError::AsyncNotInitialized: formatter.append("HTTP client async adapter is not initialized"); break;
    case HttpClientError::AsyncRequestBodyPoolMissing:
        formatter.append("HTTP client async streamed request body buffer pool is missing");
        break;
    case HttpClientError::AsyncRequestBodySinkOwnerMissing:
        formatter.append("HTTP client async request body sink owner is missing");
        break;
    case HttpClientError::AsyncRequestBodySinkDestroyed:
        formatter.append("HTTP client async request body sink was destroyed");
        break;
    case HttpClientError::SessionAlreadyInitialized:
        formatter.append("HTTP client session is already initialized");
        break;
    case HttpClientError::SessionRequestHeadersMissing:
        formatter.append("HTTP client session request header storage is missing");
        break;
    case HttpClientError::SessionNotInitialized: formatter.append("HTTP client session is not initialized"); break;
    case HttpClientError::SessionStateInvalid: formatter.append("HTTP client session state is invalid"); break;
    case HttpClientError::SessionCopySpanMismatch:
        formatter.append("HTTP client session state source and destination counts differ");
        break;
    case HttpClientError::SessionStateStorageTooSmall:
        formatter.append("HTTP client session state storage is too small");
        break;
    case HttpClientError::SessionRequestHeaderStorageTooSmall:
        formatter.append("HTTP client session request header storage is too small");
        break;
    case HttpClientError::SessionHeaderScratchTooSmall:
        formatter.append("HTTP client session header scratch storage is too small");
        break;
    case HttpClientError::SessionAuthOriginMissing:
        formatter.append("HTTP client session authorization origin is missing");
        break;
    case HttpClientError::SessionAuthorizationMissing:
        formatter.append("HTTP client session authorization header is missing");
        break;
    case HttpClientError::SessionAuthorizationInvalid:
        formatter.append("HTTP client session authorization header contains invalid bytes");
        break;
    case HttpClientError::SessionAuthOriginInvalid:
        formatter.append("HTTP client session authorization origin is invalid");
        break;
    case HttpClientError::SessionAuthOriginPathUnsupported:
        formatter.append("HTTP client session authorization origin must not include a path, query, or fragment");
        break;
    case HttpClientError::SessionAuthCacheFull:
        formatter.append("HTTP client session authorization cache is full");
        break;
    case HttpClientError::SessionBasicUsernameMissing:
        formatter.append("HTTP client session Basic authorization username is missing");
        break;
    case HttpClientError::SessionBasicUsernameColonInvalid:
        formatter.append("HTTP client session Basic authorization username contains a colon");
        break;
    case HttpClientError::SessionBasicOutputTooSmall:
        formatter.append("HTTP client session Basic authorization output is too small");
        break;
    case HttpClientError::SessionAuthChallengeTargetInvalid:
        formatter.append("HTTP client session authorization challenge target is invalid");
        break;
    case HttpClientError::SessionAuthResponseStatusInvalid:
        formatter.append("HTTP client session response status is not an authorization challenge");
        break;
    case HttpClientError::SessionBasicChallengeMissing:
        formatter.append("HTTP client session Basic authorization challenge is missing");
        break;
    case HttpClientError::SessionRequestUrlInvalid:
        formatter.append("HTTP client session request URL is invalid");
        break;
    case HttpClientError::SessionCookieCacheFull: formatter.append("HTTP client session cookie cache is full"); break;
    case HttpClientError::SessionRetryAttemptsInvalid:
        formatter.append("HTTP client session retry policy must allow at least one attempt");
        break;
    case HttpClientError::ResponseHeadersTooSmall:
        formatter.append("HTTP client response header storage is too small");
        break;
    case HttpClientError::TransportFailed: formatter.append("HTTP client transport failed"); break;
    case HttpClientError::RequestUrlConversionFailed:
        formatter.append("HTTP client request URL could not be converted for the transport");
        break;
    case HttpClientError::RequestUrlInvalid:
        formatter.append("HTTP client request URL is invalid for the transport");
        break;
    case HttpClientError::BackendScratchTooSmall:
        formatter.append("HTTP client backend scratch storage is too small");
        break;
    case HttpClientError::RequestBodyStreamUnavailable:
        formatter.append("HTTP client request body stream could not be created");
        break;
    case HttpClientError::RequestTaskUnavailable:
        formatter.append("HTTP client request task could not be created");
        break;
    case HttpClientError::RequestHeaderPreparationFailed:
        formatter.append("HTTP client request headers could not be prepared for the transport");
        break;
    case HttpClientError::TransportConfigurationFailed:
        formatter.append("HTTP client transport configuration failed");
        break;
    case HttpClientError::Http2RequiredNotNegotiated:
        formatter.append("HTTP client required HTTP/2 but the connection negotiated another protocol");
        break;
    case HttpClientError::RequestBodySizeUnsupported:
        formatter.append("HTTP client request body size exceeds the transport limit");
        break;
    case HttpClientError::ConnectionFailed: formatter.append("HTTP client connection failed"); break;
    case HttpClientError::ProxyUrlConversionFailed:
        formatter.append("HTTP client proxy URL could not be converted for the transport");
        break;
    case HttpClientError::ProxyBypassConversionFailed:
        formatter.append("HTTP client proxy bypass list could not be converted for the transport");
        break;
    case HttpClientError::ProxyAuthorizationConversionFailed:
        formatter.append("HTTP client proxy authorization could not be converted for the transport");
        break;
    case HttpClientError::RequestHeaderNameConversionFailed:
        formatter.append("HTTP client request header name could not be converted for the transport");
        break;
    case HttpClientError::RequestHeaderValueConversionFailed:
        formatter.append("HTTP client request header value could not be converted for the transport");
        break;
    case HttpClientError::RequestSendFailed: formatter.append("HTTP client request could not be sent"); break;
    case HttpClientError::RequestBodyWriteFailed:
        formatter.append("HTTP client request body could not be written");
        break;
    case HttpClientError::ResponseReceiveFailed: formatter.append("HTTP client response could not be received"); break;
    case HttpClientError::RequestContentLengthInvalid:
        formatter.append("HTTP client requires one matching Content-Length when supplied");
        break;
    case HttpClientError::ResponseBodyReadFailed:
        formatter.append("HTTP client response body could not be read");
        break;
    default: return ResultErrorFormatter::failure(ResultErrorFormatStatus::UnknownError, output);
    }
    return formatter.finish();
}

inline ResultErrorFormat formatHttpClientError(Result result, Span<char> output)
{
    if (result)
        return ResultErrorFormatter::failure(ResultErrorFormatStatus::NotAnError, output);
    if (result.category() != HttpClientResultCategory)
        return ResultErrorFormatter::failure(ResultErrorFormatStatus::ForeignCategory, output);
    return formatHttpClientError(static_cast<HttpClientError>(result.errorValue()), output);
}
} // namespace SC
