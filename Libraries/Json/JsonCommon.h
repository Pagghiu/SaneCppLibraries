// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "../Common/CompilerMacrosExport.h"
#ifndef SC_EXPORT_LIBRARY_JSON
#define SC_EXPORT_LIBRARY_JSON 0
#endif
#define SC_JSON_EXPORT SC_COMPILER_LIBRARY_EXPORT(SC_EXPORT_LIBRARY_JSON)

#include "../Common/CompilerMacrosLifetimeBound.h"
#include "../Common/Result.h"
#include "../Common/Span.h"
#include "../Common/StringSpan.h"

namespace SC
{
struct SC_JSON_EXPORT           ResultJson;
static constexpr ResultCategory JsonResultCategory = ResultCategory(26);
} // namespace SC

struct SC::ResultJson : public Result
{
    enum Error : uint8_t
    {
        None = 0,
        UnsupportedEncoding,
        UnexpectedEnd,
        UnexpectedToken,
        InvalidLiteral,
        InvalidNumber,
        InvalidString,
        InvalidStringEscape,
        InvalidUtf8,
        TrailingCharacters,
        OutOfTokenStorage,
        OutOfNestingStorage,
        SourceShrank,
        EncodingChanged,
        DocumentTooLarge,
        InvalidParserState,
        InvalidToken,
        WrongTokenType,
        PathNotFound,
        InvalidPath,
        InvalidPathIndex,
        IntegerOverflow,
        NumberOverflow,
        OutOfOutputStorage,
        InvalidWriterState,
        InvalidValue = 27,
    };

    Error  error        = None;
    size_t offset       = 0;
    size_t tokensUsed   = 0;
    size_t maxDepthUsed = 0;

    /// @brief Capacity hints for retrying storage failures.
    /// @details A non-zero required value is sufficient to pass the operation's current failure point.
    /// Parser and writer hints may increase on a later retry.
    size_t requiredTokens = 0;
    size_t requiredDepth  = 0;
    size_t requiredBytes  = 0;

    constexpr ResultJson(bool valid = true) : Result(valid) {}
    constexpr ResultJson(Error error, size_t offset = 0, size_t tokensUsed = 0, size_t maxDepthUsed = 0)
        : Result(error == None ? Result(true) : Result::Error(JsonResultCategory, error)), error(error), offset(offset),
          tokensUsed(tokensUsed), maxDepthUsed(maxDepthUsed)
    {}

    /// @brief Converts the byte offset into a one-based line and Unicode-code-point column.
    /// @return false when source is not ASCII/UTF-8 or offset lies beyond source.
    [[nodiscard]] bool sourceLocation(StringSpan source, size_t& line, size_t& column) const
    {
        line   = 0;
        column = 0;
        if ((source.getEncoding() != StringEncoding::Ascii and source.getEncoding() != StringEncoding::Utf8) or
            offset > source.sizeInBytes())
            return false;
        const char* bytes = source.bytesWithoutTerminator();
        if (bytes == nullptr and source.sizeInBytes() != 0)
            return false;

        line   = 1;
        column = 1;
        for (size_t index = 0; index < offset; ++index)
        {
            const uint8_t byte = static_cast<uint8_t>(bytes[index]);
            if (byte == '\r')
            {
                line += 1;
                column = 1;
                if (index + 1 < offset and bytes[index + 1] == '\n')
                    index += 1;
            }
            else if (byte == '\n')
            {
                line += 1;
                column = 1;
            }
            else if ((byte & 0xc0) != 0x80)
            {
                column += 1;
            }
        }
        return true;
    }

    static constexpr const char* getMessage(Error error)
    {
        switch (error)
        {
        case None: return nullptr;
        case UnsupportedEncoding: return "Json: Unsupported encoding";
        case UnexpectedEnd: return "Json: Unexpected end";
        case UnexpectedToken: return "Json: Unexpected token";
        case InvalidLiteral: return "Json: Invalid literal";
        case InvalidNumber: return "Json: Invalid number";
        case InvalidString: return "Json: Invalid string";
        case InvalidStringEscape: return "Json: Invalid string escape";
        case InvalidUtf8: return "Json: Invalid UTF-8";
        case TrailingCharacters: return "Json: Trailing characters";
        case OutOfTokenStorage: return "Json: Out of token storage";
        case OutOfNestingStorage: return "Json: Out of nesting storage";
        case SourceShrank: return "Json: Source shrank";
        case EncodingChanged: return "Json: Encoding changed";
        case DocumentTooLarge: return "Json: Document too large";
        case InvalidParserState: return "Json: Invalid parser state";
        case InvalidToken: return "Json: Invalid token";
        case WrongTokenType: return "Json: Wrong token type";
        case PathNotFound: return "Json: Path not found";
        case InvalidPath: return "Json: Invalid path";
        case InvalidPathIndex: return "Json: Invalid path index";
        case IntegerOverflow: return "Json: Integer overflow";
        case NumberOverflow: return "Json: Number overflow";
        case OutOfOutputStorage: return "Json: Out of output storage";
        case InvalidWriterState: return "Json: Invalid writer state";
        case InvalidValue: return "Json: Invalid value";
        }
        return "Json: Unknown error";
    }
};
