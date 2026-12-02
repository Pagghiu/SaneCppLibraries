// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once

#include "../Common/ResultErrorFormatter.h"
#include "TlsError.h"

namespace SC
{
/// @brief Format a Tls-owned error into caller-provided UTF-8 storage.
inline ResultErrorFormat formatTlsError(TlsError error, Span<char> output)
{
    switch (error)
    {
#define SC_TLS_ERROR(value, name, message)                                                                             \
    case TlsError::name: return ResultErrorFormatter::formatMessage(message, output);
#include "Internal/TlsErrors.def.inl"
#undef SC_TLS_ERROR
    default: return ResultErrorFormatter::failure(ResultErrorFormatStatus::UnknownError, output);
    }
}

inline ResultErrorFormat formatTlsError(Result result, Span<char> output)
{
    if (result)
        return ResultErrorFormatter::failure(ResultErrorFormatStatus::NotAnError, output);
    if (result.category() != TlsResultCategory)
        return ResultErrorFormatter::failure(ResultErrorFormatStatus::ForeignCategory, output);
    return formatTlsError(static_cast<TlsError>(result.errorValue()), output);
}
} // namespace SC
