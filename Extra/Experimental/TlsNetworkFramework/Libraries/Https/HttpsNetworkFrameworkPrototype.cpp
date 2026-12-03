// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
// Optional HTTPS adapter implementation for the Network.framework experiment.
#include "Internal/HttpsNetworkClient.h"
#include "Internal/HttpsNetworkServer.h"

// Reuse the HTTPS transport policy and cleanup helpers in this translation unit.
#include "Libraries/Https/Https.cpp"

#include "Internal/HttpsNetworkClient.inl"
#include "Internal/HttpsNetworkServer.inl"
