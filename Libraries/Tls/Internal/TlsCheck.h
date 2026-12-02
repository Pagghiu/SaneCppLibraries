// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "../TlsError.h"

namespace SC
{
static constexpr Result checkTls(bool condition, TlsError failure)
{
    return condition ? Result(true) : Result::Error(TlsResultCategory, failure);
}
} // namespace SC
