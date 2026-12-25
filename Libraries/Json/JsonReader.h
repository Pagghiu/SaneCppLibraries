// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "JsonCommon.h"

namespace SC
{
struct SC_JSON_EXPORT JsonToken;
struct SC_JSON_EXPORT JsonParserStack;
struct SC_JSON_EXPORT JsonParser;
struct SC_JSON_EXPORT JsonDocument;
struct SC_JSON_EXPORT JsonChildIterator;
} // namespace SC

struct SC::JsonToken
{
    enum Type : uint8_t
    {
        Invalid = 0,
        Object,
        Array,
        String,
        Number,
        True,
        False,
        Null,
    };

    enum Flags : uint8_t
    {
        Flag_HasKey           = 1 << 0,
        Flag_KeyHasEscapes    = 1 << 1,
        Flag_StringHasEscapes = 1 << 2,
    };

    Type     type        = Invalid;
    uint8_t  flags       = 0;
    uint16_t reserved    = 0;
    uint32_t sourceStart = 0;
    uint32_t sourceSize  = 0;
    uint32_t keyStart    = 0;
    uint32_t keySize     = 0;
    uint32_t firstChild  = 0;
    uint32_t numChildren = 0;
    uint32_t subtreeSize = 0;

    [[nodiscard]] bool hasKey() const { return (flags & Flag_HasKey) != 0; }
    [[nodiscard]] bool keyHasEscapes() const { return (flags & Flag_KeyHasEscapes) != 0; }
    [[nodiscard]] bool stringHasEscapes() const { return (flags & Flag_StringHasEscapes) != 0; }
    [[nodiscard]] bool isBool() const { return type == True or type == False; }
};

struct SC::JsonParserStack
{
    uint32_t tokenIndex  = 0;
    uint32_t numChildren = 0;
    uint32_t keyStart    = 0;
    uint32_t keySize     = 0;
    uint8_t  state       = 0;
    uint8_t  flags       = 0;
};

/// @brief Cursor over the direct children of one object or array.
/// @details The originating JsonDocument, its source, and its token storage must remain valid while iterating.
struct SC::JsonChildIterator
{
    const JsonDocument* document  = nullptr;
    uint32_t            nextIndex = 0;
    uint32_t            remaining = 0;

    [[nodiscard]] bool next(JsonToken& child);
};

struct SC::JsonParser
{
    /// @brief Starts a parse using caller-owned token and nesting storage.
    /// @details Both spans must remain valid and unmodified until parsing ends or reset() is called.
    ResultJson init(Span<JsonToken> tokens, Span<JsonParserStack> stack);

    /// @brief Parses the newly available suffix of a cumulative contiguous source.
    /// @details Pass the entire prefix accumulated so far on every call. Its address may change, but its byte count
    /// must not shrink, its encoding must not change, and previously supplied bytes must retain their values. Success
    /// and failure results report the current tokensUsed and maxDepthUsed measurements.
    ResultJson process(StringSpan source);

    /// @brief Declares the cumulative source complete and validates that it contains exactly one JSON value.
    /// @details UnexpectedEnd is recoverable: append bytes to the same logical source and call finalize() again.
    /// Other errors require reset() and init() before retrying a different document.
    ResultJson finalize(StringSpan source);

    /// @brief Creates a borrowed document after finalize() succeeds.
    /// @details The document borrows the latest source and the token span passed to init(). Parser reset/reuse does not
    /// own or preserve either resource.
    ResultJson getDocument(JsonDocument& document) const;

    /// @brief Returns whether a complete root has been seen, which can happen before finalize() succeeds.
    [[nodiscard]] bool isFinished() const { return finished; }

    /// @brief Discards parser state without clearing caller-owned source, token, or stack bytes.
    void reset();

  private:
    friend struct JsonDocument;

    Span<JsonToken>       tokenStorage;
    Span<JsonParserStack> stackStorage;
    StringSpan            latestSource;
    size_t                previousSourceSize = 0;
    size_t                parsePosition      = 0;
    size_t                tokensUsed         = 0;
    size_t                maxDepthUsed       = 0;
    size_t                stackDepth         = 0;
    uint8_t               sourceEncoding     = 0xff;
    bool                  initialized        = false;
    bool                  rootCompleted      = false;
    bool                  finished           = false;
    bool                  finalized          = false;

    ResultJson processInternal(StringSpan source, bool finalChunk);
};

struct SC::JsonDocument
{
    /// @brief Validates one complete JSON value and creates a borrowed token document.
    /// @details On success, source and tokens must outlive the document and every returned span or iterator. The stack
    /// is scratch storage and may be released when this call returns. On failure, document is unchanged, while token
    /// and stack contents are unspecified.
    static ResultJson parse(StringSpan source, Span<JsonToken> tokens, Span<JsonParserStack> stack,
                            JsonDocument& document);

    [[nodiscard]] bool                  isValid() const;
    [[nodiscard]] bool                  getRoot(JsonToken& token) const;
    [[nodiscard]] Span<const JsonToken> tokens() const SC_LANGUAGE_LIFETIME_BOUND;
    [[nodiscard]] size_t                capacityTokens() const { return tokenStorage.sizeInElements(); }

    /// @details Token arguments must be copies obtained from this document. Returned spans borrow its source.
    [[nodiscard]] StringSpan source(JsonToken token) const SC_LANGUAGE_LIFETIME_BOUND;
    [[nodiscard]] StringSpan rawString(JsonToken token) const SC_LANGUAGE_LIFETIME_BOUND;
    [[nodiscard]] StringSpan rawNumber(JsonToken token) const SC_LANGUAGE_LIFETIME_BOUND;
    [[nodiscard]] StringSpan rawKey(JsonToken token) const SC_LANGUAGE_LIFETIME_BOUND;

    [[nodiscard]] bool isNull(JsonToken token) const;
    [[nodiscard]] bool isBool(JsonToken token) const;
    ResultJson         asBool(JsonToken token, bool& value) const;
    ResultJson         asInt64(JsonToken token, int64_t& value) const;
    ResultJson         asUInt64(JsonToken token, uint64_t& value) const;
    ResultJson         asDouble(JsonToken token, double& value) const;
    ResultJson         unescapeString(JsonToken token, Span<char> output, StringSpan& unescaped) const;

    [[nodiscard]] bool childAt(JsonToken arrayOrObject, size_t index, JsonToken& child) const;
    [[nodiscard]] bool find(JsonToken object, StringSpan key, JsonToken& value) const;
    ResultJson         iterate(JsonToken arrayOrObject, JsonChildIterator& iterator) const;

    ResultJson findPath(StringSpan path, JsonToken& value) const;
    ResultJson findPath(JsonToken from, StringSpan path, JsonToken& value) const;
    ResultJson findPath(StringSpan path, Span<const int64_t> indexes, JsonToken& value) const;
    ResultJson findPath(JsonToken from, StringSpan path, Span<const int64_t> indexes, JsonToken& value) const;

    ResultJson typeOf(StringSpan path, JsonToken::Type& type) const;
    ResultJson typeOf(JsonToken from, StringSpan path, JsonToken::Type& type) const;
    ResultJson typeOf(StringSpan path, Span<const int64_t> indexes, JsonToken::Type& type) const;
    ResultJson typeOf(JsonToken from, StringSpan path, Span<const int64_t> indexes, JsonToken::Type& type) const;

    ResultJson asBool(StringSpan path, bool& value) const;
    ResultJson asBool(JsonToken from, StringSpan path, bool& value) const;
    ResultJson asBool(StringSpan path, bool& value, Span<const int64_t> indexes) const;
    ResultJson asBool(JsonToken from, StringSpan path, bool& value, Span<const int64_t> indexes) const;

    ResultJson asInt64(StringSpan path, int64_t& value) const;
    ResultJson asInt64(JsonToken from, StringSpan path, int64_t& value) const;
    ResultJson asInt64(StringSpan path, int64_t& value, Span<const int64_t> indexes) const;
    ResultJson asInt64(JsonToken from, StringSpan path, int64_t& value, Span<const int64_t> indexes) const;

    ResultJson asUInt64(StringSpan path, uint64_t& value) const;
    ResultJson asUInt64(JsonToken from, StringSpan path, uint64_t& value) const;
    ResultJson asUInt64(StringSpan path, uint64_t& value, Span<const int64_t> indexes) const;
    ResultJson asUInt64(JsonToken from, StringSpan path, uint64_t& value, Span<const int64_t> indexes) const;

    ResultJson asDouble(StringSpan path, double& value) const;
    ResultJson asDouble(JsonToken from, StringSpan path, double& value) const;
    ResultJson asDouble(StringSpan path, double& value, Span<const int64_t> indexes) const;
    ResultJson asDouble(JsonToken from, StringSpan path, double& value, Span<const int64_t> indexes) const;

    ResultJson rawString(StringSpan path, StringSpan& value) const;
    ResultJson rawString(JsonToken from, StringSpan path, StringSpan& value) const;
    ResultJson rawString(StringSpan path, StringSpan& value, Span<const int64_t> indexes) const;
    ResultJson rawString(JsonToken from, StringSpan path, StringSpan& value, Span<const int64_t> indexes) const;

    template <typename First, typename... Rest>
    ResultJson findPath(StringSpan path, JsonToken& value, First first, Rest... rest) const
    {
        const int64_t values[] = {static_cast<int64_t>(first), static_cast<int64_t>(rest)...};
        return findPath(path, Span<const int64_t>(values), value);
    }

    template <typename First, typename... Rest>
    ResultJson findPath(JsonToken from, StringSpan path, JsonToken& value, First first, Rest... rest) const
    {
        const int64_t values[] = {static_cast<int64_t>(first), static_cast<int64_t>(rest)...};
        return findPath(from, path, Span<const int64_t>(values), value);
    }

    template <typename First, typename... Rest>
    ResultJson asInt64(StringSpan path, int64_t& value, First first, Rest... rest) const
    {
        const int64_t values[] = {static_cast<int64_t>(first), static_cast<int64_t>(rest)...};
        return asInt64(path, value, Span<const int64_t>(values));
    }

    template <typename First, typename... Rest>
    ResultJson asInt64(JsonToken from, StringSpan path, int64_t& value, First first, Rest... rest) const
    {
        const int64_t values[] = {static_cast<int64_t>(first), static_cast<int64_t>(rest)...};
        return asInt64(from, path, value, Span<const int64_t>(values));
    }

    template <typename First, typename... Rest>
    ResultJson asDouble(StringSpan path, double& value, First first, Rest... rest) const
    {
        const int64_t values[] = {static_cast<int64_t>(first), static_cast<int64_t>(rest)...};
        return asDouble(path, value, Span<const int64_t>(values));
    }

    template <typename First, typename... Rest>
    ResultJson asDouble(JsonToken from, StringSpan path, double& value, First first, Rest... rest) const
    {
        const int64_t values[] = {static_cast<int64_t>(first), static_cast<int64_t>(rest)...};
        return asDouble(from, path, value, Span<const int64_t>(values));
    }

    template <typename First, typename... Rest>
    ResultJson rawString(StringSpan path, StringSpan& value, First first, Rest... rest) const
    {
        const int64_t values[] = {static_cast<int64_t>(first), static_cast<int64_t>(rest)...};
        return rawString(path, value, Span<const int64_t>(values));
    }

    template <typename First, typename... Rest>
    ResultJson rawString(JsonToken from, StringSpan path, StringSpan& value, First first, Rest... rest) const
    {
        const int64_t values[] = {static_cast<int64_t>(first), static_cast<int64_t>(rest)...};
        return rawString(from, path, value, Span<const int64_t>(values));
    }

  private:
    friend struct JsonParser;
    friend struct JsonChildIterator;

    StringSpan      sourceText;
    Span<JsonToken> tokenStorage;
    size_t          numTokens = 0;
};
