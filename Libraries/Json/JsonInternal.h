// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "../Common/CompilerMinMax.h"
#include "../Common/PlatformMacrosInstructionSet.h"
#include "JsonReader.h"
#include "JsonWriter.h"

#if SC_PLATFORM_NETBSD && SC_PLATFORM_ARM64
#include <fenv.h>
#endif
#include <stdio.h>
#include <stdlib.h>

namespace SC
{
namespace
{

#if SC_PLATFORM_NETBSD && SC_PLATFORM_ARM64
// NetBSD/arm64 can start with flush-to-zero enabled. Both comparisons and libc
// conversions then lose subnormal values. Restore the caller's environment on every exit.
struct JsonDoubleEnvironment
{
    fenv_t saved;

    bool active = ::fegetenv(&saved) == 0 and ::fesetenv(FE_DFL_ENV) == 0;

    ~JsonDoubleEnvironment()
    {
        if (active)
            ::fesetenv(&saved);
    }
};
#endif

constexpr uint32_t MaxU32             = ~static_cast<uint32_t>(0);
constexpr uint64_t MaxU64             = ~static_cast<uint64_t>(0);
constexpr int64_t  MaxDecimalExponent = 10000000000ll;
constexpr double   MaxDouble          = 1.79769313486231570814527423731704357e308;

inline bool isWhitespace(char c) { return c == ' ' or c == '\t' or c == '\r' or c == '\n'; }
inline bool isDigit(char c) { return c >= '0' and c <= '9'; }
inline int  jsonHexValue(char c)
{
    if (c >= '0' and c <= '9')
        return c - '0';
    if (c >= 'a' and c <= 'f')
        return 10 + c - 'a';
    if (c >= 'A' and c <= 'F')
        return 10 + c - 'A';
    return -1;
}

struct ParserImpl
{
    Span<JsonToken>       tokens;
    Span<JsonParserStack> stack;
    StringSpan            source;
    const char*           bytes      = nullptr;
    size_t                size       = 0;
    size_t                pos        = 0;
    size_t                tokensUsed = 0;
    size_t                maxDepth   = 0;

    ResultJson parse(bool requireComplete)
    {
        if (source.getEncoding() != StringEncoding::Ascii and source.getEncoding() != StringEncoding::Utf8)
            return fail(ResultJson::UnsupportedEncoding, 0);
        bytes = source.bytesWithoutTerminator();
        size  = source.sizeInBytes();
        pos   = 0;
        if (bytes == nullptr and size != 0)
            return fail(ResultJson::UnexpectedEnd, 0);

        if (size >= 3 and static_cast<unsigned char>(bytes[0]) == 0xef and
            static_cast<unsigned char>(bytes[1]) == 0xbb and static_cast<unsigned char>(bytes[2]) == 0xbf)
        {
            pos = 3;
        }
        skipWhitespace();
        if (pos >= size)
            return fail(ResultJson::UnexpectedEnd, pos);
        uint32_t rootIndex = 0;
        SC_TRY(parseValue(0, rootIndex, false, 0, 0, false));
        skipWhitespace();
        if (pos < size)
            return fail(ResultJson::TrailingCharacters, pos);
        if (not requireComplete)
        {
            (void)rootIndex;
        }
        return ResultJson(true);
    }

    ResultJson fail(ResultJson::Error error, size_t offset) const
    {
        ResultJson result(error, offset, tokensUsed, maxDepth);
        if (error == ResultJson::OutOfTokenStorage)
            result.requiredTokens = tokensUsed + 1;
        if (error == ResultJson::OutOfNestingStorage)
            result.requiredDepth = maxDepth + 1;
        return result;
    }

    void skipWhitespace()
    {
        while (pos < size and isWhitespace(bytes[pos]))
            pos += 1;
    }

    ResultJson emitToken(JsonToken::Type type, size_t start, uint32_t& index)
    {
        if (tokensUsed >= tokens.sizeInElements())
            return fail(ResultJson::OutOfTokenStorage, start);
        if (start > MaxU32)
            return fail(ResultJson::DocumentTooLarge, start);
        index             = static_cast<uint32_t>(tokensUsed);
        JsonToken& token  = tokens[tokensUsed++];
        token             = {};
        token.type        = type;
        token.sourceStart = static_cast<uint32_t>(start);
        token.subtreeSize = 1;
        return ResultJson(true);
    }

    ResultJson finishToken(uint32_t index, size_t end)
    {
        if (end < tokens[index].sourceStart or end - tokens[index].sourceStart > MaxU32)
            return fail(ResultJson::DocumentTooLarge, end);
        tokens[index].sourceSize  = static_cast<uint32_t>(end - tokens[index].sourceStart);
        tokens[index].subtreeSize = static_cast<uint32_t>(tokensUsed - index);
        return ResultJson(true);
    }

    ResultJson parseValue(size_t depth, uint32_t& index, bool hasKey, uint32_t keyStart, uint32_t keySize,
                          bool keyHasEscapes)
    {
        if (depth + 1 > stack.sizeInElements())
            return fail(ResultJson::OutOfNestingStorage, pos);
        maxDepth = max(maxDepth, depth + 1);
        skipWhitespace();
        if (pos >= size)
            return fail(ResultJson::UnexpectedEnd, pos);
        const char c = bytes[pos];
        if (c == '{')
        {
            SC_TRY(parseObject(depth, index));
        }
        else if (c == '[')
        {
            SC_TRY(parseArray(depth, index));
        }
        else if (c == '"')
        {
            SC_TRY(parseStringToken(index));
        }
        else if (c == 't')
        {
            SC_TRY(parseLiteral("true", 4, JsonToken::True, index));
        }
        else if (c == 'f')
        {
            SC_TRY(parseLiteral("false", 5, JsonToken::False, index));
        }
        else if (c == 'n')
        {
            SC_TRY(parseLiteral("null", 4, JsonToken::Null, index));
        }
        else if (c == '-' or isDigit(c))
        {
            SC_TRY(parseNumber(index));
        }
        else
        {
            return fail(ResultJson::UnexpectedToken, pos);
        }

        if (hasKey)
        {
            tokens[index].flags |= JsonToken::Flag_HasKey;
            if (keyHasEscapes)
                tokens[index].flags |= JsonToken::Flag_KeyHasEscapes;
            tokens[index].keyStart = keyStart;
            tokens[index].keySize  = keySize;
        }
        return ResultJson(true);
    }

    ResultJson parseLiteral(const char* literal, size_t literalSize, JsonToken::Type type, uint32_t& index)
    {
        const size_t start = pos;
        for (size_t idx = 0; idx < literalSize; ++idx)
        {
            if (pos + idx >= size)
                return fail(ResultJson::UnexpectedEnd, pos + idx);
            if (bytes[pos + idx] != literal[idx])
                return fail(ResultJson::InvalidLiteral, pos + idx);
        }
        pos += literalSize;
        SC_TRY(emitToken(type, start, index));
        return finishToken(index, pos);
    }

    ResultJson parseObject(size_t depth, uint32_t& index)
    {
        const size_t start = pos;
        SC_TRY(emitToken(JsonToken::Object, start, index));
        pos += 1;
        skipWhitespace();
        uint32_t children = 0;
        if (pos < size and bytes[pos] == '}')
        {
            pos += 1;
            return finishContainer(index, start, children);
        }
        while (true)
        {
            skipWhitespace();
            uint32_t keyStart   = 0;
            uint32_t keySize    = 0;
            bool     keyEscapes = false;
            SC_TRY(parseStringSlice(keyStart, keySize, keyEscapes));
            skipWhitespace();
            if (pos >= size)
                return fail(ResultJson::UnexpectedEnd, pos);
            if (bytes[pos] != ':')
                return fail(ResultJson::UnexpectedToken, pos);
            pos += 1;

            uint32_t childIndex = 0;
            SC_TRY(parseValue(depth + 1, childIndex, true, keyStart, keySize, keyEscapes));
            children += 1;
            skipWhitespace();
            if (pos >= size)
                return fail(ResultJson::UnexpectedEnd, pos);
            if (bytes[pos] == '}')
            {
                pos += 1;
                return finishContainer(index, start, children);
            }
            if (bytes[pos] != ',')
                return fail(ResultJson::UnexpectedToken, pos);
            pos += 1;
            skipWhitespace();
            if (pos < size and bytes[pos] == '}')
                return fail(ResultJson::UnexpectedToken, pos);
        }
    }

    ResultJson parseArray(size_t depth, uint32_t& index)
    {
        const size_t start = pos;
        SC_TRY(emitToken(JsonToken::Array, start, index));
        pos += 1;
        skipWhitespace();
        uint32_t children = 0;
        if (pos < size and bytes[pos] == ']')
        {
            pos += 1;
            return finishContainer(index, start, children);
        }
        while (true)
        {
            uint32_t childIndex = 0;
            SC_TRY(parseValue(depth + 1, childIndex, false, 0, 0, false));
            children += 1;
            skipWhitespace();
            if (pos >= size)
                return fail(ResultJson::UnexpectedEnd, pos);
            if (bytes[pos] == ']')
            {
                pos += 1;
                return finishContainer(index, start, children);
            }
            if (bytes[pos] != ',')
                return fail(ResultJson::UnexpectedToken, pos);
            pos += 1;
            skipWhitespace();
            if (pos < size and bytes[pos] == ']')
                return fail(ResultJson::UnexpectedToken, pos);
        }
    }

    ResultJson finishContainer(uint32_t index, size_t start, uint32_t children)
    {
        JsonToken& token  = tokens[index];
        token.numChildren = children;
        token.firstChild  = children == 0 ? 0 : index + 1;
        (void)start;
        return finishToken(index, pos);
    }

    ResultJson parseStringToken(uint32_t& index)
    {
        const size_t start        = pos;
        uint32_t     contentStart = 0;
        uint32_t     contentSize  = 0;
        bool         hasEscapes   = false;
        SC_TRY(parseStringSlice(contentStart, contentSize, hasEscapes));
        SC_TRY(emitToken(JsonToken::String, start, index));
        if (hasEscapes)
            tokens[index].flags |= JsonToken::Flag_StringHasEscapes;
        (void)contentStart;
        (void)contentSize;
        return finishToken(index, pos);
    }

    ResultJson parseStringSlice(uint32_t& contentStart, uint32_t& contentSize, bool& hasEscapes)
    {
        if (pos >= size)
            return fail(ResultJson::UnexpectedEnd, pos);
        if (bytes[pos] != '"')
            return fail(ResultJson::UnexpectedToken, pos);
        const size_t start = pos;
        pos += 1;
        const size_t content = pos;
        hasEscapes           = false;
        while (pos < size)
        {
            const unsigned char c = static_cast<unsigned char>(bytes[pos]);
            if (c == '"')
            {
                if (content > MaxU32 or pos - content > MaxU32)
                    return fail(ResultJson::DocumentTooLarge, pos);
                contentStart = static_cast<uint32_t>(content);
                contentSize  = static_cast<uint32_t>(pos - content);
                pos += 1;
                return ResultJson(true);
            }
            if (c == '\\')
            {
                hasEscapes = true;
                SC_TRY(validateEscape());
                continue;
            }
            if (c < 0x20)
                return fail(ResultJson::InvalidString, pos);
            if (source.getEncoding() == StringEncoding::Ascii)
            {
                if (c >= 0x80)
                    return fail(ResultJson::InvalidUtf8, pos);
                pos += 1;
            }
            else
            {
                SC_TRY(validateUtf8CodePoint());
            }
        }
        return fail(ResultJson::UnexpectedEnd, start);
    }

    ResultJson validateEscape()
    {
        const size_t escapeOffset = pos;
        pos += 1;
        if (pos >= size)
            return fail(ResultJson::UnexpectedEnd, pos);
        const char c = bytes[pos++];
        switch (c)
        {
        case '"':
        case '\\':
        case '/':
        case 'b':
        case 'f':
        case 'n':
        case 'r':
        case 't': return ResultJson(true);
        case 'u': {
            uint32_t codePoint = 0;
            SC_TRY(readHexCodePoint(codePoint));
            if (codePoint >= 0xd800 and codePoint <= 0xdbff)
            {
                if (pos + 2 > size)
                    return fail(ResultJson::UnexpectedEnd, pos);
                if (bytes[pos] != '\\' or bytes[pos + 1] != 'u')
                    return fail(ResultJson::InvalidStringEscape, escapeOffset);
                pos += 2;
                uint32_t low = 0;
                SC_TRY(readHexCodePoint(low));
                if (low < 0xdc00 or low > 0xdfff)
                    return fail(ResultJson::InvalidStringEscape, escapeOffset);
            }
            else if (codePoint >= 0xdc00 and codePoint <= 0xdfff)
            {
                return fail(ResultJson::InvalidStringEscape, escapeOffset);
            }
            return ResultJson(true);
        }
        default: return fail(ResultJson::InvalidStringEscape, escapeOffset);
        }
    }

    ResultJson readHexCodePoint(uint32_t& codePoint)
    {
        codePoint = 0;
        for (size_t idx = 0; idx < 4; ++idx)
        {
            if (pos >= size)
                return fail(ResultJson::UnexpectedEnd, pos);
            const int value = jsonHexValue(bytes[pos]);
            if (value < 0)
                return fail(ResultJson::InvalidStringEscape, pos);
            codePoint = (codePoint << 4) | static_cast<uint32_t>(value);
            pos += 1;
        }
        return ResultJson(true);
    }

    ResultJson validateUtf8CodePoint()
    {
        const size_t        start = pos;
        const unsigned char c0    = static_cast<unsigned char>(bytes[pos]);
        if (c0 < 0x80)
        {
            pos += 1;
            return ResultJson(true);
        }
        size_t   length    = 0;
        uint32_t codePoint = 0;
        if (c0 >= 0xc2 and c0 <= 0xdf)
        {
            length    = 2;
            codePoint = c0 & 0x1f;
        }
        else if (c0 >= 0xe0 and c0 <= 0xef)
        {
            length    = 3;
            codePoint = c0 & 0x0f;
        }
        else if (c0 >= 0xf0 and c0 <= 0xf4)
        {
            length    = 4;
            codePoint = c0 & 0x07;
        }
        else
        {
            return fail(ResultJson::InvalidUtf8, start);
        }
        if (pos + length > size)
            return fail(ResultJson::UnexpectedEnd, size);
        for (size_t idx = 1; idx < length; ++idx)
        {
            const unsigned char c = static_cast<unsigned char>(bytes[pos + idx]);
            if ((c & 0xc0) != 0x80)
                return fail(ResultJson::InvalidUtf8, pos + idx);
            codePoint = (codePoint << 6) | static_cast<uint32_t>(c & 0x3f);
        }
        if ((length == 3 and codePoint < 0x800) or (length == 4 and codePoint < 0x10000) or
            (codePoint >= 0xd800 and codePoint <= 0xdfff) or codePoint > 0x10ffff)
        {
            return fail(ResultJson::InvalidUtf8, start);
        }
        pos += length;
        return ResultJson(true);
    }

    ResultJson parseNumber(uint32_t& index)
    {
        const size_t start = pos;
        if (bytes[pos] == '-')
        {
            pos += 1;
            if (pos >= size)
                return fail(ResultJson::UnexpectedEnd, pos);
        }
        if (pos >= size)
            return fail(ResultJson::UnexpectedEnd, pos);
        if (bytes[pos] == '0')
        {
            pos += 1;
            if (pos < size and isDigit(bytes[pos]))
                return fail(ResultJson::InvalidNumber, pos);
        }
        else if (bytes[pos] >= '1' and bytes[pos] <= '9')
        {
            while (pos < size and isDigit(bytes[pos]))
                pos += 1;
        }
        else
        {
            return fail(ResultJson::InvalidNumber, pos);
        }
        if (pos < size and bytes[pos] == '.')
        {
            pos += 1;
            if (pos >= size)
                return fail(ResultJson::UnexpectedEnd, pos);
            if (not isDigit(bytes[pos]))
                return fail(ResultJson::InvalidNumber, pos);
            while (pos < size and isDigit(bytes[pos]))
                pos += 1;
        }
        if (pos < size and (bytes[pos] == 'e' or bytes[pos] == 'E'))
        {
            pos += 1;
            if (pos < size and (bytes[pos] == '+' or bytes[pos] == '-'))
                pos += 1;
            if (pos >= size)
                return fail(ResultJson::UnexpectedEnd, pos);
            if (not isDigit(bytes[pos]))
                return fail(ResultJson::InvalidNumber, pos);
            while (pos < size and isDigit(bytes[pos]))
                pos += 1;
        }
        SC_TRY(emitToken(JsonToken::Number, start, index));
        return finishToken(index, pos);
    }
};

enum JsonScopeState : uint8_t
{
    JsonScope_ObjectNeedKeyOrEnd = 1,
    JsonScope_ObjectNeedKey,
    JsonScope_ObjectNeedColon,
    JsonScope_ObjectNeedValue,
    JsonScope_ObjectAfterValue,
    JsonScope_ArrayNeedValueOrEnd,
    JsonScope_ArrayNeedValue,
    JsonScope_ArrayAfterValue,
};

enum JsonParserStackFlags : uint8_t
{
    JsonParserStack_KeyHasEscapes = 1 << 0,
};

enum JsonWriterState : uint8_t
{
    JsonWriter_ObjectNeedKeyOrEnd = 32,
    JsonWriter_ObjectNeedValue,
    JsonWriter_ArrayNeedValueOrEnd,
};

struct IncrementalParser
{
    Span<JsonToken>       tokens;
    Span<JsonParserStack> stack;
    StringSpan            source;
    const char*           bytes         = nullptr;
    size_t                size          = 0;
    size_t                pos           = 0;
    size_t                tokensUsed    = 0;
    size_t                maxDepth      = 0;
    size_t                stackDepth    = 0;
    bool                  rootCompleted = false;
    bool                  finalChunk    = false;

    ResultJson run()
    {
        if (source.getEncoding() != StringEncoding::Ascii and source.getEncoding() != StringEncoding::Utf8)
            return fail(ResultJson::UnsupportedEncoding, 0);
        bytes = source.bytesWithoutTerminator();
        size  = source.sizeInBytes();
        if (bytes == nullptr and size != 0)
            return fail(ResultJson::UnexpectedEnd, 0);

        if (pos == 0 and not rootCompleted and stackDepth == 0)
        {
            if (size > 0 and static_cast<unsigned char>(bytes[0]) == 0xef)
            {
                if (source.getEncoding() != StringEncoding::Utf8)
                    return fail(ResultJson::UnexpectedToken, 0);
                if (size < 3)
                    return fail(ResultJson::UnexpectedEnd, size);
                if (static_cast<unsigned char>(bytes[1]) != 0xbb or static_cast<unsigned char>(bytes[2]) != 0xbf)
                    return fail(ResultJson::UnexpectedToken, 0);
                pos = 3;
            }
        }

        while (true)
        {
            if (stackDepth == 0)
            {
                if (rootCompleted)
                {
                    skipWhitespace();
                    if (pos < size)
                        return fail(ResultJson::TrailingCharacters, pos);
                    return ResultJson(true);
                }

                skipWhitespace();
                if (pos >= size)
                    return fail(ResultJson::UnexpectedEnd, pos);

                bool completed = false;
                SC_TRY(parseValue(false, 0, 0, false, completed));
                if (completed)
                    rootCompleted = true;
                continue;
            }

            JsonParserStack& scope = stack[stackDepth - 1];
            switch (scope.state)
            {
            case JsonScope_ObjectNeedKeyOrEnd: {
                skipWhitespace();
                if (pos >= size)
                    return fail(ResultJson::UnexpectedEnd, pos);
                if (bytes[pos] == '}')
                {
                    pos += 1;
                    SC_TRY(closeContainer());
                    continue;
                }
                SC_TRY(parseObjectKey(scope));
                scope.state = JsonScope_ObjectNeedColon;
            }
            break;
            case JsonScope_ObjectNeedKey: {
                skipWhitespace();
                if (pos >= size)
                    return fail(ResultJson::UnexpectedEnd, pos);
                SC_TRY(parseObjectKey(scope));
                scope.state = JsonScope_ObjectNeedColon;
            }
            break;
            case JsonScope_ObjectNeedColon:
                skipWhitespace();
                if (pos >= size)
                    return fail(ResultJson::UnexpectedEnd, pos);
                if (bytes[pos] != ':')
                    return fail(ResultJson::UnexpectedToken, pos);
                pos += 1;
                scope.state = JsonScope_ObjectNeedValue;
                break;
            case JsonScope_ObjectNeedValue: {
                bool completed = false;
                SC_TRY(parseValue(true, scope.keyStart, scope.keySize,
                                  (scope.flags & JsonParserStack_KeyHasEscapes) != 0, completed));
                if (completed)
                    completeValue();
            }
            break;
            case JsonScope_ObjectAfterValue:
                skipWhitespace();
                if (pos >= size)
                    return fail(ResultJson::UnexpectedEnd, pos);
                if (bytes[pos] == '}')
                {
                    pos += 1;
                    SC_TRY(closeContainer());
                    continue;
                }
                if (bytes[pos] != ',')
                    return fail(ResultJson::UnexpectedToken, pos);
                pos += 1;
                scope.state = JsonScope_ObjectNeedKey;
                break;
            case JsonScope_ArrayNeedValueOrEnd: {
                skipWhitespace();
                if (pos >= size)
                    return fail(ResultJson::UnexpectedEnd, pos);
                if (bytes[pos] == ']')
                {
                    pos += 1;
                    SC_TRY(closeContainer());
                    continue;
                }
                bool completed = false;
                SC_TRY(parseValue(false, 0, 0, false, completed));
                if (completed)
                    completeValue();
            }
            break;
            case JsonScope_ArrayNeedValue: {
                skipWhitespace();
                if (pos >= size)
                    return fail(ResultJson::UnexpectedEnd, pos);
                if (bytes[pos] == ']')
                    return fail(ResultJson::UnexpectedToken, pos);
                bool completed = false;
                SC_TRY(parseValue(false, 0, 0, false, completed));
                if (completed)
                    completeValue();
            }
            break;
            case JsonScope_ArrayAfterValue:
                skipWhitespace();
                if (pos >= size)
                    return fail(ResultJson::UnexpectedEnd, pos);
                if (bytes[pos] == ']')
                {
                    pos += 1;
                    SC_TRY(closeContainer());
                    continue;
                }
                if (bytes[pos] != ',')
                    return fail(ResultJson::UnexpectedToken, pos);
                pos += 1;
                scope.state = JsonScope_ArrayNeedValue;
                break;
            default: return fail(ResultJson::InvalidParserState, pos);
            }
        }
    }

    ResultJson fail(ResultJson::Error error, size_t offset) const
    {
        ResultJson result(error, offset, tokensUsed, maxDepth);
        if (error == ResultJson::OutOfTokenStorage)
            result.requiredTokens = tokensUsed + 1;
        if (error == ResultJson::OutOfNestingStorage)
            result.requiredDepth = maxDepth + 1;
        return result;
    }

    void skipWhitespace()
    {
        while (pos < size and isWhitespace(bytes[pos]))
            pos += 1;
    }

    ResultJson emitToken(JsonToken::Type type, size_t start, uint32_t& index)
    {
        if (tokensUsed >= tokens.sizeInElements())
            return fail(ResultJson::OutOfTokenStorage, start);
        if (start > MaxU32)
            return fail(ResultJson::DocumentTooLarge, start);
        index             = static_cast<uint32_t>(tokensUsed);
        JsonToken& token  = tokens[tokensUsed++];
        token             = {};
        token.type        = type;
        token.sourceStart = static_cast<uint32_t>(start);
        token.subtreeSize = 1;
        return ResultJson(true);
    }

    ResultJson finishToken(uint32_t index, size_t end)
    {
        if (end < tokens[index].sourceStart or end - tokens[index].sourceStart > MaxU32)
            return fail(ResultJson::DocumentTooLarge, end);
        tokens[index].sourceSize  = static_cast<uint32_t>(end - tokens[index].sourceStart);
        tokens[index].subtreeSize = static_cast<uint32_t>(tokensUsed - index);
        return ResultJson(true);
    }

    ResultJson parseObjectKey(JsonParserStack& scope)
    {
        uint32_t keyStart   = 0;
        uint32_t keySize    = 0;
        bool     keyEscapes = false;

        ParserImpl parser;
        parser.tokens     = tokens;
        parser.stack      = stack;
        parser.source     = source;
        parser.bytes      = bytes;
        parser.size       = size;
        parser.pos        = pos;
        parser.tokensUsed = tokensUsed;
        parser.maxDepth   = maxDepth;
        SC_TRY(parser.parseStringSlice(keyStart, keySize, keyEscapes));

        pos            = parser.pos;
        maxDepth       = parser.maxDepth;
        scope.keyStart = keyStart;
        scope.keySize  = keySize;
        scope.flags    = keyEscapes ? JsonParserStack_KeyHasEscapes : 0;
        return ResultJson(true);
    }

    ResultJson parseValue(bool hasKey, uint32_t keyStart, uint32_t keySize, bool keyHasEscapes, bool& completed)
    {
        completed          = false;
        const size_t depth = stackDepth + 1;
        if (depth > stack.sizeInElements())
            return fail(ResultJson::OutOfNestingStorage, pos);
        maxDepth = max(maxDepth, depth);

        skipWhitespace();
        if (pos >= size)
            return fail(ResultJson::UnexpectedEnd, pos);

        const char c = bytes[pos];
        if (c == '{' or c == '[')
        {
            SC_TRY(startContainer(c == '{' ? JsonToken::Object : JsonToken::Array, hasKey, keyStart, keySize,
                                  keyHasEscapes));
            return ResultJson(true);
        }

        ResultJson result = parseScalar(hasKey, keyStart, keySize, keyHasEscapes);
        if (result.error == ResultJson::UnexpectedEnd)
            return result;
        SC_TRY(result);
        completed = true;
        return ResultJson(true);
    }

    ResultJson startContainer(JsonToken::Type type, bool hasKey, uint32_t keyStart, uint32_t keySize,
                              bool keyHasEscapes)
    {
        const size_t start = pos;
        uint32_t     index = 0;
        SC_TRY(emitToken(type, start, index));
        JsonToken& token = tokens[index];
        if (hasKey)
        {
            token.flags |= JsonToken::Flag_HasKey;
            if (keyHasEscapes)
                token.flags |= JsonToken::Flag_KeyHasEscapes;
            token.keyStart = keyStart;
            token.keySize  = keySize;
        }

        pos += 1;
        JsonParserStack& scope = stack[stackDepth++];
        scope                  = {};
        scope.tokenIndex       = index;
        scope.state = type == JsonToken::Object ? JsonScope_ObjectNeedKeyOrEnd : JsonScope_ArrayNeedValueOrEnd;
        return ResultJson(true);
    }

    ResultJson parseScalar(bool hasKey, uint32_t keyStart, uint32_t keySize, bool keyHasEscapes)
    {
        const size_t originalPos        = pos;
        const size_t originalTokensUsed = tokensUsed;
        const char   c                  = bytes[pos];

        ParserImpl parser;
        parser.tokens     = tokens;
        parser.stack      = stack;
        parser.source     = source;
        parser.bytes      = bytes;
        parser.size       = size;
        parser.pos        = pos;
        parser.tokensUsed = tokensUsed;
        parser.maxDepth   = maxDepth;

        uint32_t index = 0;
        if (c == '"')
        {
            SC_TRY(parser.parseStringToken(index));
        }
        else if (c == 't')
        {
            SC_TRY(parser.parseLiteral("true", 4, JsonToken::True, index));
        }
        else if (c == 'f')
        {
            SC_TRY(parser.parseLiteral("false", 5, JsonToken::False, index));
        }
        else if (c == 'n')
        {
            SC_TRY(parser.parseLiteral("null", 4, JsonToken::Null, index));
        }
        else if (c == '-' or isDigit(c))
        {
            SC_TRY(parser.parseNumber(index));
            if ((not finalChunk or stackDepth > 0) and parser.pos == size)
            {
                tokensUsed = originalTokensUsed;
                pos        = originalPos;
                return fail(ResultJson::UnexpectedEnd, size);
            }
        }
        else
        {
            return fail(ResultJson::UnexpectedToken, pos);
        }

        pos        = parser.pos;
        tokensUsed = parser.tokensUsed;
        maxDepth   = parser.maxDepth;

        if (hasKey)
        {
            tokens[index].flags |= JsonToken::Flag_HasKey;
            if (keyHasEscapes)
                tokens[index].flags |= JsonToken::Flag_KeyHasEscapes;
            tokens[index].keyStart = keyStart;
            tokens[index].keySize  = keySize;
        }
        return ResultJson(true);
    }

    void completeValue()
    {
        if (stackDepth == 0)
        {
            rootCompleted = true;
            return;
        }

        JsonParserStack& scope = stack[stackDepth - 1];
        scope.numChildren += 1;
        if (scope.state == JsonScope_ObjectNeedValue)
        {
            scope.state = JsonScope_ObjectAfterValue;
        }
        else if (scope.state == JsonScope_ArrayNeedValue or scope.state == JsonScope_ArrayNeedValueOrEnd)
        {
            scope.state = JsonScope_ArrayAfterValue;
        }
    }

    ResultJson closeContainer()
    {
        JsonParserStack& scope = stack[stackDepth - 1];
        JsonToken&       token = tokens[scope.tokenIndex];
        token.numChildren      = scope.numChildren;
        token.firstChild       = scope.numChildren == 0 ? 0 : scope.tokenIndex + 1;
        SC_TRY(finishToken(scope.tokenIndex, pos));

        stackDepth -= 1;
        completeValue();
        return ResultJson(true);
    }
};

inline StringSpan slice(StringSpan source, uint32_t start, uint32_t size)
{
    if (source.bytesWithoutTerminator() == nullptr or start > source.sizeInBytes() or
        static_cast<size_t>(start) + size > source.sizeInBytes())
    {
        return {};
    }
    return StringSpan({source.bytesWithoutTerminator() + start, size}, false, source.getEncoding());
}

inline ResultJson appendUtf8(Span<char> output, size_t& written, uint32_t codePoint)
{
    char   local[4];
    size_t length = 0;
    if (codePoint <= 0x7f)
    {
        local[length++] = static_cast<char>(codePoint);
    }
    else if (codePoint <= 0x7ff)
    {
        local[length++] = static_cast<char>(0xc0 | (codePoint >> 6));
        local[length++] = static_cast<char>(0x80 | (codePoint & 0x3f));
    }
    else if (codePoint <= 0xffff)
    {
        local[length++] = static_cast<char>(0xe0 | (codePoint >> 12));
        local[length++] = static_cast<char>(0x80 | ((codePoint >> 6) & 0x3f));
        local[length++] = static_cast<char>(0x80 | (codePoint & 0x3f));
    }
    else
    {
        local[length++] = static_cast<char>(0xf0 | (codePoint >> 18));
        local[length++] = static_cast<char>(0x80 | ((codePoint >> 12) & 0x3f));
        local[length++] = static_cast<char>(0x80 | ((codePoint >> 6) & 0x3f));
        local[length++] = static_cast<char>(0x80 | (codePoint & 0x3f));
    }
    if (written + length > output.sizeInElements())
        return ResultJson(ResultJson::OutOfOutputStorage);
    for (size_t idx = 0; idx < length; ++idx)
        output[written++] = local[idx];
    return ResultJson(true);
}

size_t utf8Size(uint32_t codePoint)
{
    if (codePoint <= 0x7f)
        return 1;
    if (codePoint <= 0x7ff)
        return 2;
    if (codePoint <= 0xffff)
        return 3;
    return 4;
}

inline ResultJson unescapedJsonStringSize(StringSpan escaped, size_t& outputSize)
{
    const char* bytes = escaped.bytesWithoutTerminator();
    outputSize        = 0;
    for (size_t idx = 0; idx < escaped.sizeInBytes(); ++idx)
    {
        char c = bytes[idx];
        if (c != '\\')
        {
            outputSize += 1;
            continue;
        }
        idx += 1;
        if (idx >= escaped.sizeInBytes())
            return ResultJson(ResultJson::UnexpectedEnd, idx);
        c = bytes[idx];
        switch (c)
        {
        case '"':
        case '\\':
        case '/':
        case 'b':
        case 'f':
        case 'n':
        case 'r':
        case 't': outputSize += 1; break;
        case 'u': {
            if (idx + 4 >= escaped.sizeInBytes())
                return ResultJson(ResultJson::UnexpectedEnd, idx);
            uint32_t codePoint = 0;
            for (size_t hex = 0; hex < 4; ++hex)
            {
                const int value = jsonHexValue(bytes[idx + 1 + hex]);
                if (value < 0)
                    return ResultJson(ResultJson::InvalidStringEscape, idx + 1 + hex);
                codePoint = (codePoint << 4) | static_cast<uint32_t>(value);
            }
            idx += 4;
            if (codePoint >= 0xd800 and codePoint <= 0xdbff)
            {
                if (idx + 6 >= escaped.sizeInBytes() or bytes[idx + 1] != '\\' or bytes[idx + 2] != 'u')
                    return ResultJson(ResultJson::InvalidStringEscape, idx);
                idx += 2;
                uint32_t low = 0;
                for (size_t hex = 0; hex < 4; ++hex)
                {
                    const int value = jsonHexValue(bytes[idx + 1 + hex]);
                    if (value < 0)
                        return ResultJson(ResultJson::InvalidStringEscape, idx + 1 + hex);
                    low = (low << 4) | static_cast<uint32_t>(value);
                }
                idx += 4;
                if (low < 0xdc00 or low > 0xdfff)
                    return ResultJson(ResultJson::InvalidStringEscape, idx);
                codePoint = 0x10000 + (((codePoint - 0xd800) << 10) | (low - 0xdc00));
            }
            outputSize += utf8Size(codePoint);
            break;
        }
        default: return ResultJson(ResultJson::InvalidStringEscape, idx);
        }
    }
    return ResultJson(true);
}

inline ResultJson unescapeSpan(StringSpan escaped, Span<char> output, StringSpan& unescaped)
{
    const char* bytes   = escaped.bytesWithoutTerminator();
    size_t      written = 0;
    for (size_t idx = 0; idx < escaped.sizeInBytes(); ++idx)
    {
        char c = bytes[idx];
        if (c != '\\')
        {
            if (written >= output.sizeInElements())
                return ResultJson(ResultJson::OutOfOutputStorage, idx);
            output[written++] = c;
            continue;
        }
        idx += 1;
        if (idx >= escaped.sizeInBytes())
            return ResultJson(ResultJson::UnexpectedEnd, idx);
        c = bytes[idx];
        switch (c)
        {
        case '"': c = '"'; break;
        case '\\': c = '\\'; break;
        case '/': c = '/'; break;
        case 'b': c = '\b'; break;
        case 'f': c = '\f'; break;
        case 'n': c = '\n'; break;
        case 'r': c = '\r'; break;
        case 't': c = '\t'; break;
        case 'u': {
            if (idx + 4 >= escaped.sizeInBytes())
                return ResultJson(ResultJson::UnexpectedEnd, idx);
            uint32_t codePoint = 0;
            for (size_t hex = 0; hex < 4; ++hex)
            {
                const int value = jsonHexValue(bytes[idx + 1 + hex]);
                if (value < 0)
                    return ResultJson(ResultJson::InvalidStringEscape, idx + 1 + hex);
                codePoint = (codePoint << 4) | static_cast<uint32_t>(value);
            }
            idx += 4;
            if (codePoint >= 0xd800 and codePoint <= 0xdbff)
            {
                if (idx + 6 >= escaped.sizeInBytes() or bytes[idx + 1] != '\\' or bytes[idx + 2] != 'u')
                    return ResultJson(ResultJson::InvalidStringEscape, idx);
                idx += 2;
                uint32_t low = 0;
                for (size_t hex = 0; hex < 4; ++hex)
                {
                    const int value = jsonHexValue(bytes[idx + 1 + hex]);
                    if (value < 0)
                        return ResultJson(ResultJson::InvalidStringEscape, idx + 1 + hex);
                    low = (low << 4) | static_cast<uint32_t>(value);
                }
                idx += 4;
                if (low < 0xdc00 or low > 0xdfff)
                    return ResultJson(ResultJson::InvalidStringEscape, idx);
                codePoint = 0x10000 + (((codePoint - 0xd800) << 10) | (low - 0xdc00));
            }
            SC_TRY(appendUtf8(output, written, codePoint));
            continue;
        }
        default: return ResultJson(ResultJson::InvalidStringEscape, idx);
        }
        if (written >= output.sizeInElements())
            return ResultJson(ResultJson::OutOfOutputStorage, idx);
        output[written++] = c;
    }
    unescaped = StringSpan({output.data(), written}, false, StringEncoding::Utf8);
    return ResultJson(true);
}

inline bool stringEqualsRaw(StringSpan a, StringSpan b)
{
    if (a.sizeInBytes() != b.sizeInBytes())
        return false;
    const char* ab = a.bytesWithoutTerminator();
    const char* bb = b.bytesWithoutTerminator();
    for (size_t idx = 0; idx < a.sizeInBytes(); ++idx)
    {
        if (ab[idx] != bb[idx])
            return false;
    }
    return true;
}

struct JsonEscapedStringCursor
{
    StringSpan text;
    size_t     index        = 0;
    uint8_t    pendingIndex = 0;
    uint8_t    pendingSize  = 0;
    char       pending[4]   = {};

    bool next(char& value)
    {
        if (pendingIndex < pendingSize)
        {
            value = pending[pendingIndex++];
            return true;
        }
        if (index >= text.sizeInBytes())
            return false;

        const char* bytes = text.bytesWithoutTerminator();
        char        c     = bytes[index++];
        if (c != '\\')
        {
            value = c;
            return true;
        }
        if (index >= text.sizeInBytes())
            return false;

        c                  = bytes[index++];
        uint32_t codePoint = 0;
        switch (c)
        {
        case '"': codePoint = '"'; break;
        case '\\': codePoint = '\\'; break;
        case '/': codePoint = '/'; break;
        case 'b': codePoint = '\b'; break;
        case 'f': codePoint = '\f'; break;
        case 'n': codePoint = '\n'; break;
        case 'r': codePoint = '\r'; break;
        case 't': codePoint = '\t'; break;
        case 'u': {
            if (index + 4 > text.sizeInBytes())
                return false;
            for (size_t hex = 0; hex < 4; ++hex)
            {
                const int digit = jsonHexValue(bytes[index++]);
                if (digit < 0)
                    return false;
                codePoint = (codePoint << 4) | static_cast<uint32_t>(digit);
            }
            if (codePoint >= 0xd800 and codePoint <= 0xdbff)
            {
                if (index + 6 > text.sizeInBytes() or bytes[index] != '\\' or bytes[index + 1] != 'u')
                    return false;
                index += 2;
                uint32_t low = 0;
                for (size_t hex = 0; hex < 4; ++hex)
                {
                    const int digit = jsonHexValue(bytes[index++]);
                    if (digit < 0)
                        return false;
                    low = (low << 4) | static_cast<uint32_t>(digit);
                }
                if (low < 0xdc00 or low > 0xdfff)
                    return false;
                codePoint = 0x10000 + (((codePoint - 0xd800) << 10) | (low - 0xdc00));
            }
            else if (codePoint >= 0xdc00 and codePoint <= 0xdfff)
            {
                return false;
            }
            break;
        }
        default: return false;
        }

        Span<char> output(pending);
        size_t     written = 0;
        if (not appendUtf8(output, written, codePoint))
            return false;
        pendingIndex = 1;
        pendingSize  = static_cast<uint8_t>(written);
        value        = pending[0];
        return true;
    }

    [[nodiscard]] bool atEnd() const { return index == text.sizeInBytes() and pendingIndex == pendingSize; }
};

inline bool stringEqualsEscaped(StringSpan escaped, StringSpan expected)
{
    JsonEscapedStringCursor cursor = {escaped};
    const char*             bytes  = expected.bytesWithoutTerminator();
    for (size_t index = 0; index < expected.sizeInBytes(); ++index)
    {
        char value = 0;
        if (not cursor.next(value) or value != bytes[index])
            return false;
    }
    return cursor.atEnd();
}

inline bool stringEqualsEscaped(StringSpan left, StringSpan right, bool rightHasEscapes)
{
    if (not rightHasEscapes)
        return stringEqualsEscaped(left, right);

    JsonEscapedStringCursor leftCursor  = {left};
    JsonEscapedStringCursor rightCursor = {right};
    while (true)
    {
        char       leftValue  = 0;
        char       rightValue = 0;
        const bool hasLeft    = leftCursor.next(leftValue);
        const bool hasRight   = rightCursor.next(rightValue);
        if (hasLeft != hasRight)
            return false;
        if (not hasLeft)
            return leftCursor.atEnd() and rightCursor.atEnd();
        if (leftValue != rightValue)
            return false;
    }
}

inline bool parseUnsigned(StringSpan text, uint64_t& value)
{
    if (text.isEmpty())
        return false;
    uint64_t parsed = 0;
    for (size_t idx = 0; idx < text.sizeInBytes(); ++idx)
    {
        const char c = text.bytesWithoutTerminator()[idx];
        if (not isDigit(c))
            return false;
        const uint64_t digit = static_cast<uint64_t>(c - '0');
        if (parsed > ((~static_cast<uint64_t>(0)) - digit) / 10)
            return false;
        parsed = parsed * 10 + digit;
    }
    value = parsed;
    return true;
}

inline bool isIntegerLexeme(StringSpan text)
{
    if (text.isEmpty())
        return false;
    size_t index = 0;
    if (text.bytesWithoutTerminator()[index] == '-')
        index += 1;
    if (index >= text.sizeInBytes())
        return false;
    for (; index < text.sizeInBytes(); ++index)
    {
        if (not isDigit(text.bytesWithoutTerminator()[index]))
            return false;
    }
    return true;
}

inline ResultJson validateJsonNumberLexeme(StringSpan text)
{
    if (text.getEncoding() != StringEncoding::Ascii and text.getEncoding() != StringEncoding::Utf8)
        return ResultJson(ResultJson::UnsupportedEncoding);
    if (text.isEmpty() or text.bytesWithoutTerminator() == nullptr)
        return ResultJson(ResultJson::InvalidNumber);
    const char* bytes = text.bytesWithoutTerminator();
    size_t      pos   = 0;
    if (bytes[pos] == '-')
    {
        pos += 1;
        if (pos >= text.sizeInBytes())
            return ResultJson(ResultJson::UnexpectedEnd, pos);
    }
    if (bytes[pos] == '0')
    {
        pos += 1;
        if (pos < text.sizeInBytes() and isDigit(bytes[pos]))
            return ResultJson(ResultJson::InvalidNumber, pos);
    }
    else if (isDigit(bytes[pos]))
    {
        while (pos < text.sizeInBytes() and isDigit(bytes[pos]))
            pos += 1;
    }
    else
    {
        return ResultJson(ResultJson::InvalidNumber, pos);
    }
    if (pos < text.sizeInBytes() and bytes[pos] == '.')
    {
        pos += 1;
        if (pos >= text.sizeInBytes())
            return ResultJson(ResultJson::UnexpectedEnd, pos);
        if (not isDigit(bytes[pos]))
            return ResultJson(ResultJson::InvalidNumber, pos);
        while (pos < text.sizeInBytes() and isDigit(bytes[pos]))
            pos += 1;
    }
    if (pos < text.sizeInBytes() and (bytes[pos] == 'e' or bytes[pos] == 'E'))
    {
        pos += 1;
        if (pos < text.sizeInBytes() and (bytes[pos] == '-' or bytes[pos] == '+'))
            pos += 1;
        if (pos >= text.sizeInBytes())
            return ResultJson(ResultJson::UnexpectedEnd, pos);
        if (not isDigit(bytes[pos]))
            return ResultJson(ResultJson::InvalidNumber, pos);
        while (pos < text.sizeInBytes() and isDigit(bytes[pos]))
            pos += 1;
    }
    if (pos != text.sizeInBytes())
        return ResultJson(ResultJson::InvalidNumber, pos);
    return ResultJson(true);
}

inline bool doubleMagnitudeExceedsMaximum(StringSpan text, int64_t scientificExponent)
{
    if (scientificExponent != 308)
        return scientificExponent > 308;

    static constexpr char maximumDigits[] = "179769313486231570814527423731704357";
    const char*           bytes           = text.bytesWithoutTerminator();
    size_t                digitIndex      = 0;
    bool                  seenNonZero     = false;
    for (size_t index = 0; index < text.sizeInBytes(); ++index)
    {
        const char character = bytes[index];
        if (character == 'e' or character == 'E')
            break;
        if (not isDigit(character))
            continue;
        if (not seenNonZero and character == '0')
            continue;
        seenNonZero         = true;
        const char expected = digitIndex < sizeof(maximumDigits) - 1 ? maximumDigits[digitIndex] : '0';
        if (character != expected)
        {
            return character > expected;
        }
        digitIndex += 1;
    }
    return false;
}

inline size_t appendUnsignedDecimal(char* output, uint64_t value)
{
    char   reversed[20];
    size_t count = 0;
    do
    {
        reversed[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value != 0);
    for (size_t index = 0; index < count; ++index)
        output[index] = reversed[count - index - 1];
    return count;
}

inline ResultJson parseDoubleLexeme(StringSpan text, double& value)
{
    if (text.isEmpty())
        return ResultJson(ResultJson::InvalidNumber);

    const char* bytes    = text.bytesWithoutTerminator();
    size_t      pos      = 0;
    bool        negative = false;
    if (bytes[pos] == '-')
    {
        negative = true;
        pos += 1;
    }

    // Every binary64 rounding midpoint has at most 768 significant decimal digits.
    // Beyond that, a single nonzero digit distinguishes a tie from a value above it.
    constexpr size_t maxDigits = 768;
    char             converted[maxDigits + 32];
    size_t           convertedSize    = 0;
    int64_t          decimalExponent  = 0;
    bool             fractional       = false;
    bool             discardedNonZero = false;
    while (pos < text.sizeInBytes())
    {
        const char digit = bytes[pos];
        if (digit == '.')
            fractional = true;
        else if (not isDigit(digit))
            break;
        else
        {
            if (fractional)
                --decimalExponent;
            if (convertedSize != 0 or digit != '0')
            {
                if (convertedSize < maxDigits)
                    converted[convertedSize++] = digit;
                else
                {
                    ++decimalExponent;
                    discardedNonZero |= digit != '0';
                }
            }
        }
        ++pos;
    }
    // Keep the tail marker well beyond double precision, but avoid padding it with
    // hundreds of zeros that can put the marker beyond the runtime's conversion limit.
    while (convertedSize > 64 and converted[convertedSize - 1] == '0')
    {
        --convertedSize;
        ++decimalExponent;
    }
    if (discardedNonZero)
    {
        converted[convertedSize++] = '1';
        --decimalExponent;
    }

    if (pos < text.sizeInBytes() and (bytes[pos] == 'e' or bytes[pos] == 'E'))
    {
        ++pos;
        bool exponentNegative = false;
        if (pos < text.sizeInBytes() and (bytes[pos] == '-' or bytes[pos] == '+'))
        {
            exponentNegative = bytes[pos] == '-';
            ++pos;
        }
        int64_t parsedExponent = 0;
        while (pos < text.sizeInBytes() and isDigit(bytes[pos]))
        {
            if (parsedExponent < MaxDecimalExponent)
                parsedExponent = parsedExponent * 10 + static_cast<int64_t>(bytes[pos] - '0');
            ++pos;
        }
        decimalExponent += exponentNegative ? -parsedExponent : parsedExponent;
    }

    if (pos != text.sizeInBytes())
        return ResultJson(ResultJson::InvalidNumber);

    if (convertedSize == 0)
    {
        value = negative ? -0.0 : 0.0;
        return ResultJson(true);
    }

    const int64_t scientificExponent = decimalExponent + static_cast<int64_t>(convertedSize) - 1;
    if (doubleMagnitudeExceedsMaximum(text, scientificExponent))
        return ResultJson(ResultJson::NumberOverflow);

    converted[convertedSize++] = 'e';
    if (decimalExponent < 0)
    {
        converted[convertedSize++] = '-';
        decimalExponent            = -decimalExponent;
    }
    convertedSize += appendUnsignedDecimal(converted + convertedSize, static_cast<uint64_t>(decimalExponent));
    converted[convertedSize] = '\0';
#if SC_PLATFORM_NETBSD && SC_PLATFORM_ARM64
    JsonDoubleEnvironment environment;
    if (not environment.active)
        return ResultJson(ResultJson::InvalidNumber);
#endif
    value = ::strtod(converted, nullptr);
    if (negative)
        value = -value;
    return ResultJson(true);
}

inline ResultJson parsePathIndex(StringSpan text, Span<const int64_t> indexes, size_t& value)
{
    if (text.isEmpty())
        return ResultJson(ResultJson::InvalidPathIndex);
    const char* bytes  = text.bytesWithoutTerminator();
    uint64_t    parsed = 0;
    if (bytes[0] == '{')
    {
        if (text.sizeInBytes() < 3 or bytes[text.sizeInBytes() - 1] != '}')
            return ResultJson(ResultJson::InvalidPathIndex);
        StringSpan inside({bytes + 1, text.sizeInBytes() - 2}, false, StringEncoding::Ascii);
        uint64_t   placeholder = 0;
        if (not parseUnsigned(inside, placeholder) or placeholder >= indexes.sizeInElements())
            return ResultJson(ResultJson::InvalidPathIndex);
        if (indexes[static_cast<size_t>(placeholder)] < 0)
            return ResultJson(ResultJson::InvalidPathIndex);
        parsed = static_cast<uint64_t>(indexes[static_cast<size_t>(placeholder)]);
    }
    else
    {
        if (not parseUnsigned(text, parsed))
            return ResultJson(ResultJson::InvalidPathIndex);
    }
    if (parsed > static_cast<uint64_t>(~static_cast<size_t>(0)))
        return ResultJson(ResultJson::InvalidPathIndex);
    value = static_cast<size_t>(parsed);
    return ResultJson(true);
}

inline bool isQuotedPathKey(StringSpan path, size_t position)
{
    return position + 1 < path.sizeInBytes() and path.bytesWithoutTerminator()[position] == '[' and
           path.bytesWithoutTerminator()[position + 1] == '"';
}

inline ResultJson parseQuotedPathKey(StringSpan path, size_t& position, StringSpan& escapedKey)
{
    const char*  bytes = path.bytesWithoutTerminator();
    const size_t open  = position;
    if (not isQuotedPathKey(path, position))
        return ResultJson(ResultJson::InvalidPath, position);

    position += 2;
    const size_t start = position;
    while (position < path.sizeInBytes())
    {
        const char value = bytes[position];
        if (value == '"')
            break;
        if (static_cast<uint8_t>(value) < 0x20)
            return ResultJson(ResultJson::InvalidPath, position);
        if (value == '\\')
        {
            position += 1;
            if (position >= path.sizeInBytes())
                return ResultJson(ResultJson::InvalidPath, position);
        }
        position += 1;
    }
    if (position >= path.sizeInBytes() or position + 1 >= path.sizeInBytes() or bytes[position + 1] != ']')
        return ResultJson(ResultJson::InvalidPath, open);

    escapedKey           = StringSpan({bytes + start, position - start}, false, path.getEncoding());
    size_t unescapedSize = 0;
    if (not unescapedJsonStringSize(escapedKey, unescapedSize))
        return ResultJson(ResultJson::InvalidPath, start);
    position += 2;
    return ResultJson(true);
}

inline ResultJson writerAppendBytes(Span<char> output, size_t& used, const char* bytes, size_t size)
{
    if (used > output.sizeInElements() or size > output.sizeInElements() - used)
    {
        ResultJson result(ResultJson::OutOfOutputStorage, used);
        result.requiredBytes = used + size;
        return result;
    }
    for (size_t idx = 0; idx < size; ++idx)
        output[used++] = bytes[idx];
    return ResultJson(true);
}

inline ResultJson writerAppendByte(Span<char> output, size_t& used, char value)
{
    return writerAppendBytes(output, used, &value, 1);
}

inline ResultJson writerAppendView(Span<char> output, size_t& used, StringSpan value)
{
    return writerAppendBytes(output, used, value.bytesWithoutTerminator(), value.sizeInBytes());
}

inline ResultJson validateWriterWhitespace(StringSpan indentation, StringSpan newline)
{
    const char* indentBytes = indentation.bytesWithoutTerminator();
    for (size_t idx = 0; idx < indentation.sizeInBytes(); ++idx)
    {
        if (indentBytes[idx] != ' ' and indentBytes[idx] != '\t')
            return ResultJson(ResultJson::InvalidValue);
    }

    if (newline.sizeInBytes() == 0)
        return ResultJson(ResultJson::InvalidValue);
    const char* newlineBytes = newline.bytesWithoutTerminator();
    for (size_t idx = 0; idx < newline.sizeInBytes(); ++idx)
    {
        if (newlineBytes[idx] != '\n' and newlineBytes[idx] != '\r')
            return ResultJson(ResultJson::InvalidValue);
    }
    return ResultJson(true);
}

inline ResultJson writerAppendUInt64(Span<char> output, size_t& used, uint64_t value)
{
    char   digits[20];
    size_t count = 0;
    do
    {
        digits[count++] = static_cast<char>('0' + (value % 10));
        value /= 10;
    } while (value != 0);

    for (size_t idx = 0; idx < count; ++idx)
        SC_TRY(writerAppendByte(output, used, digits[count - 1 - idx]));
    return ResultJson(true);
}

inline ResultJson writerAppendExponent(Span<char> output, size_t& used, int64_t exponent)
{
    SC_TRY(writerAppendByte(output, used, 'e'));
    if (exponent < 0)
    {
        SC_TRY(writerAppendByte(output, used, '-'));
        const uint64_t magnitude = (~static_cast<uint64_t>(exponent)) + 1;
        SC_TRY(writerAppendUInt64(output, used, magnitude));
    }
    else
    {
        SC_TRY(writerAppendUInt64(output, used, static_cast<uint64_t>(exponent)));
    }
    return ResultJson(true);
}

inline ResultJson writerAppendDouble(Span<char> output, size_t& used, double value)
{
#if SC_PLATFORM_NETBSD && SC_PLATFORM_ARM64
    JsonDoubleEnvironment environment;
    if (not environment.active)
        return ResultJson(ResultJson::InvalidNumber, used);
#endif
    if (value != value or value > MaxDouble or value < -MaxDouble)
        return ResultJson(ResultJson::InvalidNumber, used);

    if (value < 0)
    {
        SC_TRY(writerAppendByte(output, used, '-'));
        value = -value;
    }
    if (value == 0.0)
        return writerAppendBytes(output, used, "0.0", 3);

    char      formatted[64];
    const int length = ::snprintf(formatted, sizeof(formatted), "%.16e", value);
    if (length <= 0 or static_cast<size_t>(length) >= sizeof(formatted))
        return ResultJson(ResultJson::InvalidNumber, used);

    char   digits[17];
    size_t numDigits = 0;
    size_t position  = 0;
    while (position < static_cast<size_t>(length) and formatted[position] != 'e' and formatted[position] != 'E')
    {
        const char character = formatted[position++];
        if (character >= '0' and character <= '9')
        {
            if (numDigits >= sizeof(digits))
                return ResultJson(ResultJson::InvalidNumber, used);
            digits[numDigits++] = character;
        }
    }
    if (numDigits != sizeof(digits) or position >= static_cast<size_t>(length))
        return ResultJson(ResultJson::InvalidNumber, used);

    position += 1;
    bool exponentNegative = false;
    if (position < static_cast<size_t>(length) and (formatted[position] == '+' or formatted[position] == '-'))
    {
        exponentNegative = formatted[position] == '-';
        position += 1;
    }
    uint64_t exponentMagnitude = 0;
    if (position >= static_cast<size_t>(length))
        return ResultJson(ResultJson::InvalidNumber, used);
    while (position < static_cast<size_t>(length))
    {
        const char character = formatted[position++];
        if (character < '0' or character > '9')
            return ResultJson(ResultJson::InvalidNumber, used);
        exponentMagnitude = exponentMagnitude * 10 + static_cast<uint64_t>(character - '0');
    }
    const int64_t exponent =
        exponentNegative ? -static_cast<int64_t>(exponentMagnitude) : static_cast<int64_t>(exponentMagnitude);

    size_t last = sizeof(digits) - 1;
    while (last > 0 and digits[last] == '0')
        last -= 1;

    SC_TRY(writerAppendByte(output, used, digits[0]));
    SC_TRY(writerAppendByte(output, used, '.'));
    if (last == 0)
    {
        SC_TRY(writerAppendByte(output, used, '0'));
    }
    else
    {
        for (size_t index = 1; index <= last; ++index)
            SC_TRY(writerAppendByte(output, used, digits[index]));
    }
    return writerAppendExponent(output, used, exponent);
}

inline ResultJson writerAppendEscapedString(Span<char> output, size_t& used, StringSpan value)
{
    if (value.getEncoding() != StringEncoding::Ascii and value.getEncoding() != StringEncoding::Utf8)
        return ResultJson(ResultJson::UnsupportedEncoding, used);

    static constexpr char hex[] = "0123456789abcdef";
    SC_TRY(writerAppendByte(output, used, '"'));

    const char* bytes = value.bytesWithoutTerminator();
    size_t      pos   = 0;
    while (pos < value.sizeInBytes())
    {
        const unsigned char current = static_cast<unsigned char>(bytes[pos]);
        switch (current)
        {
        case '"':
            SC_TRY(writerAppendBytes(output, used, "\\\"", 2));
            pos += 1;
            continue;
        case '\\':
            SC_TRY(writerAppendBytes(output, used, "\\\\", 2));
            pos += 1;
            continue;
        case '\b':
            SC_TRY(writerAppendBytes(output, used, "\\b", 2));
            pos += 1;
            continue;
        case '\f':
            SC_TRY(writerAppendBytes(output, used, "\\f", 2));
            pos += 1;
            continue;
        case '\n':
            SC_TRY(writerAppendBytes(output, used, "\\n", 2));
            pos += 1;
            continue;
        case '\r':
            SC_TRY(writerAppendBytes(output, used, "\\r", 2));
            pos += 1;
            continue;
        case '\t':
            SC_TRY(writerAppendBytes(output, used, "\\t", 2));
            pos += 1;
            continue;
        default: break;
        }

        if (current < 0x20)
        {
            const char escape[] = {'\\', 'u', '0', '0', hex[current >> 4], hex[current & 0x0f]};
            SC_TRY(writerAppendBytes(output, used, escape, sizeof(escape)));
            pos += 1;
            continue;
        }

        if (value.getEncoding() == StringEncoding::Ascii)
        {
            if (current >= 0x80)
                return ResultJson(ResultJson::InvalidUtf8, pos);
            SC_TRY(writerAppendByte(output, used, bytes[pos]));
            pos += 1;
            continue;
        }

        size_t   length    = 0;
        uint32_t codePoint = 0;
        if (current < 0x80)
        {
            length = 1;
        }
        else if (current >= 0xc2 and current <= 0xdf)
        {
            length    = 2;
            codePoint = current & 0x1f;
        }
        else if (current >= 0xe0 and current <= 0xef)
        {
            length    = 3;
            codePoint = current & 0x0f;
        }
        else if (current >= 0xf0 and current <= 0xf4)
        {
            length    = 4;
            codePoint = current & 0x07;
        }
        else
        {
            return ResultJson(ResultJson::InvalidUtf8, pos);
        }

        if (pos + length > value.sizeInBytes())
            return ResultJson(ResultJson::UnexpectedEnd, pos);
        for (size_t idx = 1; idx < length; ++idx)
        {
            const unsigned char c = static_cast<unsigned char>(bytes[pos + idx]);
            if ((c & 0xc0) != 0x80)
                return ResultJson(ResultJson::InvalidUtf8, pos + idx);
            codePoint = (codePoint << 6) | static_cast<uint32_t>(c & 0x3f);
        }
        if ((length == 3 and codePoint < 0x800) or (length == 4 and codePoint < 0x10000) or
            (codePoint >= 0xd800 and codePoint <= 0xdfff) or codePoint > 0x10ffff)
        {
            return ResultJson(ResultJson::InvalidUtf8, pos);
        }
        SC_TRY(writerAppendBytes(output, used, bytes + pos, length));
        pos += length;
    }

    return writerAppendByte(output, used, '"');
}

} // namespace
} // namespace SC
