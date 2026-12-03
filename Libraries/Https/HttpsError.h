// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once

#include "../Common/Result.h"

namespace SC
{
/// @brief Stable Https-owned failures. Values are append-only; foreign errors retain their identity.
enum class HttpsError : uint32_t
{
#define SC_HTTPS_ERROR(value, name, message) name = value,
#include "Internal/HttpsErrors.def.inl"
#undef SC_HTTPS_ERROR
};

static constexpr ResultCategory HttpsResultCategory = ResultCategory(25);
} // namespace SC
