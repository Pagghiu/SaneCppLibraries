// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once

#include "../Common/ResultErrorFormatter.h"
#include "HttpsError.h"

namespace SC
{
/// @brief Format a Https-owned error into caller-provided UTF-8 storage.
inline ResultErrorFormat formatHttpsError(HttpsError error, Span<char> output)
{
    switch (error)
    {
#define SC_HTTPS_ERROR(value, name, message)                                                                           \
    case HttpsError::name: return ResultErrorFormatter::formatMessage(message, output);
#include "Internal/HttpsErrors.def.inl"
#undef SC_HTTPS_ERROR
    default: return ResultErrorFormatter::failure(ResultErrorFormatStatus::UnknownError, output);
    }
}

inline ResultErrorFormat formatHttpsError(Result result, Span<char> output)
{
    if (result)
        return ResultErrorFormatter::failure(ResultErrorFormatStatus::NotAnError, output);
    if (result.category() != HttpsResultCategory)
        return ResultErrorFormatter::failure(ResultErrorFormatStatus::ForeignCategory, output);
    return formatHttpsError(static_cast<HttpsError>(result.errorValue()), output);
}
} // namespace SC
