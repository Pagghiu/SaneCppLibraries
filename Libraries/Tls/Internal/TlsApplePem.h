// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "../Tls.h"

namespace SC
{
/// Both returned Security objects are retained. The chain includes the leaf.
Result importApplePem(void* security, void* foundation, const TlsCertificateChain& input, const void*& identity,
                      const void*& chain);
} // namespace SC
