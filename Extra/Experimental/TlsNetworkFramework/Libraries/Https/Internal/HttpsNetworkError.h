// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once

#include "Libraries/Common/Result.h"

namespace SC
{
// Reserved values in the Https result category, used only by this experiment.
enum class HttpsNetworkError : uint32_t
{
    NetworkClientTransportHTTPClientStillActive = 27,
    NetworkClientTransportNetworkConnectionHasNotClosed,
    NetworkClientTransportNetworkConnectionMissing,
    NetworkClientTransportTLSHandshakeTimedOut,
    NetworkClientTransportTLSServerNameConflictsWithURLAuthority,
    NetworkClientTransportAlreadyInitialized,
    NetworkClientTransportConnectionNotIdle,
    NetworkClientTransportInvalidHTTPConnectionRequest,
    NetworkClientTransportNoPendingConnection,
    NetworkClientTransportHttp11ALPNSupported,
    NetworkClientTransportHttpsURLsAreSupported,
    NetworkClientTransportOptionsChangedWhileTLSConnectionActive,
    NetworkClientTransportServerNameTooLong,
    NetworkServerTransportHTTPConnectionStorageMismatch,
    NetworkServerTransportHTTPConnectionStorageMissing,
    NetworkServerTransportTLSCancellationBarrierIncomplete,
    NetworkServerTransportTLSConnectionNotIdle,
    NetworkServerTransportTLSHandshakeTimedOut,
    NetworkServerTransportAcceptedTLSConnectionStorageMissing,
    NetworkServerTransportAlreadyInitialized,
    NetworkServerTransportAlreadyStarted,
    NetworkServerTransportCloseTLSListenerFirst,
    NetworkServerTransportConnectionStorageEmpty,
    NetworkServerTransportConnectionStorageMissing,
    NetworkServerTransportDuplicateConnectionStorage,
    NetworkServerTransportListenerNotIdle,
    NetworkServerTransportNotInitialized,
    NetworkServerTransportHttp11ALPNSupported,
    NetworkServerTransportServerNotStarted,
    NetworkServerTransportStopBeforeClose,
};
} // namespace SC
