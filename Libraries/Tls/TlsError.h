// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once

#include "../Common/Result.h"

namespace SC
{
/// @brief Stable Tls-owned failures. Values are append-only; foreign errors retain their identity.
enum class TlsError : uint32_t
{
#define SC_TLS_ERROR(value, name, message) name = value,
#include "Internal/TlsErrors.def.inl"
#undef SC_TLS_ERROR
};

static constexpr ResultCategory TlsResultCategory = ResultCategory(24);
} // namespace SC
