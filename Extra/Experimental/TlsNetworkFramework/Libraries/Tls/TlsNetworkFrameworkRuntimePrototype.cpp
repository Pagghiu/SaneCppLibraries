// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
// Optional runtime implementation adapter for the Network.framework experiment.
#include "Internal/TlsNetworkEventRing.h"
#include "Internal/TlsNetworkIdentity.h"
#include "Internal/TlsNetworkRuntime.h"

#include <dlfcn.h>
#include <string.h>

#include "Internal/TlsNetworkEventRing.inl"
#include "Internal/TlsNetworkIdentity.inl"
#include "Internal/TlsNetworkRuntime.inl"
