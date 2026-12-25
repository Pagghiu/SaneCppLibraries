// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "JsonReader.h"
#include "JsonInternal.h"

bool SC::JsonChildIterator::next(JsonToken& child)
{
    if (document == nullptr or remaining == 0)
        return false;
    if (nextIndex >= document->numTokens)
        return false;
    child = document->tokenStorage[nextIndex];
    nextIndex += child.subtreeSize;
    remaining -= 1;
    return true;
}

void SC::JsonParser::reset()
{
    tokenStorage       = {};
    stackStorage       = {};
    latestSource       = {};
    previousSourceSize = 0;
    parsePosition      = 0;
    tokensUsed         = 0;
    maxDepthUsed       = 0;
    stackDepth         = 0;
    sourceEncoding     = 0xff;
    initialized        = false;
    rootCompleted      = false;
    finished           = false;
    finalized          = false;
}

SC::ResultJson SC::JsonParser::init(Span<JsonToken> tokens, Span<JsonParserStack> stack)
{
    reset();
    if (tokens.empty() or stack.empty())
        return ResultJson(ResultJson::InvalidParserState);
    tokenStorage = tokens;
    stackStorage = stack;
    initialized  = true;
    return ResultJson(true);
}

SC::ResultJson SC::JsonParser::processInternal(StringSpan source, bool finalChunk)
{
    if (not initialized)
        return ResultJson(ResultJson::InvalidParserState);
    finalized = false;
    if (source.sizeInBytes() < previousSourceSize)
    {
        ResultJson error(ResultJson::SourceShrank, source.sizeInBytes(), tokensUsed, maxDepthUsed);
        reset();
        return error;
    }
    if (sourceEncoding == 0xff)
    {
        sourceEncoding = static_cast<uint8_t>(source.getEncoding());
    }
    else if (sourceEncoding != static_cast<uint8_t>(source.getEncoding()))
    {
        ResultJson error(ResultJson::EncodingChanged, source.sizeInBytes(), tokensUsed, maxDepthUsed);
        reset();
        return error;
    }
    latestSource       = source;
    previousSourceSize = source.sizeInBytes();

    IncrementalParser parser;
    parser.tokens        = tokenStorage;
    parser.stack         = stackStorage;
    parser.source        = source;
    parser.pos           = parsePosition;
    parser.tokensUsed    = tokensUsed;
    parser.maxDepth      = maxDepthUsed;
    parser.stackDepth    = stackDepth;
    parser.rootCompleted = rootCompleted;
    parser.finalChunk    = finalChunk;

    ResultJson result = parser.run();
    parsePosition     = parser.pos;
    tokensUsed        = parser.tokensUsed;
    maxDepthUsed      = parser.maxDepth;
    stackDepth        = parser.stackDepth;
    rootCompleted     = parser.rootCompleted;

    if (result.error == ResultJson::UnexpectedEnd)
    {
        finished = false;
        ResultJson success(true);
        success.tokensUsed   = tokensUsed;
        success.maxDepthUsed = maxDepthUsed;
        return success;
    }
    if (not result)
    {
        reset();
        return result;
    }
    finished = rootCompleted;
    ResultJson success(true);
    success.tokensUsed   = tokensUsed;
    success.maxDepthUsed = maxDepthUsed;
    return success;
}

SC::ResultJson SC::JsonParser::process(StringSpan source) { return processInternal(source, false); }

SC::ResultJson SC::JsonParser::finalize(StringSpan source)
{
    ResultJson result = processInternal(source, true);
    if (result.error != ResultJson::None)
        return result;
    if (not finished)
        return ResultJson(ResultJson::UnexpectedEnd, source.sizeInBytes(), tokensUsed, maxDepthUsed);
    finalized = true;
    return result;
}

SC::ResultJson SC::JsonParser::getDocument(JsonDocument& document) const
{
    if (not initialized or not finalized or not finished)
        return ResultJson(ResultJson::InvalidParserState);
    document.sourceText   = latestSource;
    document.tokenStorage = tokenStorage;
    document.numTokens    = tokensUsed;
    ResultJson success(true);
    success.tokensUsed   = tokensUsed;
    success.maxDepthUsed = maxDepthUsed;
    return success;
}

SC::ResultJson SC::JsonDocument::parse(StringSpan source, Span<JsonToken> tokens, Span<JsonParserStack> stack,
                                       JsonDocument& document)
{
    JsonParser parser;
    SC_TRY(parser.init(tokens, stack));
    SC_TRY(parser.finalize(source));
    return parser.getDocument(document);
}

bool SC::JsonDocument::isValid() const { return not sourceText.isEmpty() and numTokens > 0; }

bool SC::JsonDocument::getRoot(JsonToken& token) const
{
    if (numTokens == 0)
        return false;
    token = tokenStorage[0];
    return token.type != JsonToken::Invalid;
}

SC::Span<const SC::JsonToken> SC::JsonDocument::tokens() const { return {tokenStorage.data(), numTokens}; }

SC::StringSpan SC::JsonDocument::source(JsonToken token) const
{
    return slice(sourceText, token.sourceStart, token.sourceSize);
}

SC::StringSpan SC::JsonDocument::rawString(JsonToken token) const
{
    if (token.type != JsonToken::String or token.sourceSize < 2)
        return {};
    return slice(sourceText, token.sourceStart + 1, token.sourceSize - 2);
}

SC::StringSpan SC::JsonDocument::rawNumber(JsonToken token) const
{
    if (token.type != JsonToken::Number)
        return {};
    return source(token);
}

SC::StringSpan SC::JsonDocument::rawKey(JsonToken token) const
{
    if (not token.hasKey())
        return {};
    return slice(sourceText, token.keyStart, token.keySize);
}

bool SC::JsonDocument::isNull(JsonToken token) const { return token.type == JsonToken::Null; }
bool SC::JsonDocument::isBool(JsonToken token) const { return token.isBool(); }

SC::ResultJson SC::JsonDocument::asBool(JsonToken token, bool& value) const
{
    if (token.type == JsonToken::True)
    {
        value = true;
        return ResultJson(true);
    }
    if (token.type == JsonToken::False)
    {
        value = false;
        return ResultJson(true);
    }
    return ResultJson(ResultJson::WrongTokenType, token.sourceStart);
}

SC::ResultJson SC::JsonDocument::asInt64(JsonToken token, int64_t& value) const
{
    if (token.type != JsonToken::Number)
        return ResultJson(ResultJson::WrongTokenType, token.sourceStart);
    const StringSpan text = rawNumber(token);
    if (not isIntegerLexeme(text))
        return ResultJson(ResultJson::WrongTokenType, token.sourceStart);
    bool   negative = false;
    size_t start    = 0;
    if (text.bytesWithoutTerminator()[0] == '-')
    {
        negative = true;
        start    = 1;
    }
    StringSpan digits({text.bytesWithoutTerminator() + start, text.sizeInBytes() - start}, false,
                      StringEncoding::Ascii);
    uint64_t   parsed = 0;
    if (not parseUnsigned(digits, parsed))
        return ResultJson(ResultJson::IntegerOverflow, token.sourceStart);
    constexpr uint64_t int64Max = static_cast<uint64_t>((~static_cast<uint64_t>(0)) >> 1);
    if (negative)
    {
        if (parsed > int64Max + 1)
            return ResultJson(ResultJson::IntegerOverflow, token.sourceStart);
        if (parsed == int64Max + 1)
            value = static_cast<int64_t>(static_cast<uint64_t>(1) << 63);
        else
            value = -static_cast<int64_t>(parsed);
    }
    else
    {
        if (parsed > int64Max)
            return ResultJson(ResultJson::IntegerOverflow, token.sourceStart);
        value = static_cast<int64_t>(parsed);
    }
    return ResultJson(true);
}

SC::ResultJson SC::JsonDocument::asUInt64(JsonToken token, uint64_t& value) const
{
    if (token.type != JsonToken::Number)
        return ResultJson(ResultJson::WrongTokenType, token.sourceStart);
    const StringSpan text = rawNumber(token);
    if (not isIntegerLexeme(text) or (text.sizeInBytes() > 0 and text.bytesWithoutTerminator()[0] == '-'))
        return ResultJson(ResultJson::WrongTokenType, token.sourceStart);
    if (not parseUnsigned(text, value))
        return ResultJson(ResultJson::IntegerOverflow, token.sourceStart);
    return ResultJson(true);
}

SC::ResultJson SC::JsonDocument::asDouble(JsonToken token, double& value) const
{
    if (token.type != JsonToken::Number)
        return ResultJson(ResultJson::WrongTokenType, token.sourceStart);
    ResultJson result = parseDoubleLexeme(rawNumber(token), value);
    if (not result)
        result.offset = token.sourceStart + result.offset;
    return result;
}

SC::ResultJson SC::JsonDocument::unescapeString(JsonToken token, Span<char> output, StringSpan& unescaped) const
{
    if (token.type != JsonToken::String)
        return ResultJson(ResultJson::WrongTokenType, token.sourceStart);
    return unescapeSpan(rawString(token), output, unescaped);
}

bool SC::JsonDocument::childAt(JsonToken arrayOrObject, size_t index, JsonToken& child) const
{
    if (arrayOrObject.type != JsonToken::Array and arrayOrObject.type != JsonToken::Object)
        return false;
    if (index >= arrayOrObject.numChildren)
        return false;
    uint32_t tokenIndex = arrayOrObject.firstChild;
    for (size_t idx = 0; idx < index; ++idx)
    {
        if (tokenIndex >= numTokens)
            return false;
        tokenIndex += tokenStorage[tokenIndex].subtreeSize;
    }
    if (tokenIndex >= numTokens)
        return false;
    child = tokenStorage[tokenIndex];
    return true;
}

bool SC::JsonDocument::find(JsonToken object, StringSpan key, JsonToken& value) const
{
    if (object.type != JsonToken::Object)
        return false;
    JsonChildIterator children;
    if (not iterate(object, children))
        return false;
    JsonToken child;
    while (children.next(child))
    {
        StringSpan raw     = rawKey(child);
        const bool matches = child.keyHasEscapes() ? stringEqualsEscaped(raw, key) : stringEqualsRaw(raw, key);
        if (matches)
        {
            value = child;
            return true;
        }
    }
    return false;
}

SC::ResultJson SC::JsonDocument::iterate(JsonToken arrayOrObject, JsonChildIterator& iterator) const
{
    if (arrayOrObject.type != JsonToken::Array and arrayOrObject.type != JsonToken::Object)
        return ResultJson(ResultJson::WrongTokenType, arrayOrObject.sourceStart);
    iterator.document  = this;
    iterator.nextIndex = arrayOrObject.firstChild;
    iterator.remaining = arrayOrObject.numChildren;
    return ResultJson(true);
}

SC::ResultJson SC::JsonDocument::findPath(StringSpan path, JsonToken& value) const { return findPath(path, {}, value); }

SC::ResultJson SC::JsonDocument::findPath(JsonToken from, StringSpan path, JsonToken& value) const
{
    return findPath(from, path, {}, value);
}

SC::ResultJson SC::JsonDocument::findPath(StringSpan path, Span<const int64_t> indexes, JsonToken& value) const
{
    JsonToken root;
    if (not getRoot(root))
        return ResultJson(ResultJson::InvalidToken);
    return findPath(root, path, indexes, value);
}

SC::ResultJson SC::JsonDocument::findPath(JsonToken from, StringSpan path, Span<const int64_t> indexes,
                                          JsonToken& value) const
{
    if (path.isEmpty())
        return ResultJson(ResultJson::InvalidPath);
    JsonToken   current = from;
    const char* bytes   = path.bytesWithoutTerminator();
    size_t      pos     = 0;
    while (pos < path.sizeInBytes())
    {
        if (bytes[pos] == '.')
            return ResultJson(ResultJson::InvalidPath, pos);
        if (isQuotedPathKey(path, pos))
        {
            const size_t start = pos;
            StringSpan   escapedKey;
            SC_TRY(parseQuotedPathKey(path, pos, escapedKey));
            if (current.type != JsonToken::Object)
                return ResultJson(ResultJson::PathNotFound, start);

            JsonChildIterator children;
            SC_TRY(iterate(current, children));
            JsonToken child;
            bool      found = false;
            while (children.next(child))
            {
                if (stringEqualsEscaped(escapedKey, rawKey(child), child.keyHasEscapes()))
                {
                    current = child;
                    found   = true;
                    break;
                }
            }
            if (not found and children.remaining != 0)
                return ResultJson(ResultJson::InvalidToken, start);
            if (not found)
                return ResultJson(ResultJson::PathNotFound, start);
        }
        else if (bytes[pos] != '[')
        {
            const size_t start = pos;
            while (pos < path.sizeInBytes() and bytes[pos] != '.' and bytes[pos] != '[')
            {
                if (bytes[pos] == '{' or bytes[pos] == '}')
                    return ResultJson(ResultJson::InvalidPath, pos);
                pos += 1;
            }
            if (pos == start)
                return ResultJson(ResultJson::InvalidPath, pos);
            StringSpan key({bytes + start, pos - start}, false, path.getEncoding());
            JsonToken  next;
            if (not find(current, key, next))
                return ResultJson(ResultJson::PathNotFound, start);
            current = next;
        }
        while (pos < path.sizeInBytes() and bytes[pos] == '[' and not isQuotedPathKey(path, pos))
        {
            const size_t start = pos + 1;
            pos += 1;
            while (pos < path.sizeInBytes() and bytes[pos] != ']')
                pos += 1;
            if (pos >= path.sizeInBytes())
                return ResultJson(ResultJson::InvalidPath, start);
            StringSpan indexText({bytes + start, pos - start}, false, StringEncoding::Ascii);
            size_t     childIndex = 0;
            SC_TRY(parsePathIndex(indexText, indexes, childIndex));
            JsonToken next;
            if (not childAt(current, childIndex, next))
                return ResultJson(ResultJson::PathNotFound, start);
            current = next;
            pos += 1;
        }
        if (pos < path.sizeInBytes())
        {
            if (isQuotedPathKey(path, pos))
                continue;
            if (bytes[pos] != '.')
                return ResultJson(ResultJson::InvalidPath, pos);
            pos += 1;
            if (pos >= path.sizeInBytes())
                return ResultJson(ResultJson::InvalidPath, pos);
        }
    }
    value = current;
    return ResultJson(true);
}

SC::ResultJson SC::JsonDocument::typeOf(StringSpan path, JsonToken::Type& type) const { return typeOf(path, {}, type); }

SC::ResultJson SC::JsonDocument::typeOf(JsonToken from, StringSpan path, JsonToken::Type& type) const
{
    return typeOf(from, path, {}, type);
}

SC::ResultJson SC::JsonDocument::typeOf(StringSpan path, Span<const int64_t> indexes, JsonToken::Type& type) const
{
    JsonToken token;
    SC_TRY(findPath(path, indexes, token));
    type = token.type;
    return ResultJson(true);
}

SC::ResultJson SC::JsonDocument::typeOf(JsonToken from, StringSpan path, Span<const int64_t> indexes,
                                        JsonToken::Type& type) const
{
    JsonToken token;
    SC_TRY(findPath(from, path, indexes, token));
    type = token.type;
    return ResultJson(true);
}

SC::ResultJson SC::JsonDocument::asBool(StringSpan path, bool& value) const { return asBool(path, value, {}); }
SC::ResultJson SC::JsonDocument::asBool(JsonToken from, StringSpan path, bool& value) const
{
    return asBool(from, path, value, {});
}
SC::ResultJson SC::JsonDocument::asBool(StringSpan path, bool& value, Span<const int64_t> indexes) const
{
    JsonToken token;
    SC_TRY(findPath(path, indexes, token));
    return asBool(token, value);
}
SC::ResultJson SC::JsonDocument::asBool(JsonToken from, StringSpan path, bool& value, Span<const int64_t> indexes) const
{
    JsonToken token;
    SC_TRY(findPath(from, path, indexes, token));
    return asBool(token, value);
}

SC::ResultJson SC::JsonDocument::asInt64(StringSpan path, int64_t& value) const { return asInt64(path, value, {}); }
SC::ResultJson SC::JsonDocument::asInt64(JsonToken from, StringSpan path, int64_t& value) const
{
    return asInt64(from, path, value, {});
}
SC::ResultJson SC::JsonDocument::asInt64(StringSpan path, int64_t& value, Span<const int64_t> indexes) const
{
    JsonToken token;
    SC_TRY(findPath(path, indexes, token));
    return asInt64(token, value);
}
SC::ResultJson SC::JsonDocument::asInt64(JsonToken from, StringSpan path, int64_t& value,
                                         Span<const int64_t> indexes) const
{
    JsonToken token;
    SC_TRY(findPath(from, path, indexes, token));
    return asInt64(token, value);
}

SC::ResultJson SC::JsonDocument::asUInt64(StringSpan path, uint64_t& value) const { return asUInt64(path, value, {}); }
SC::ResultJson SC::JsonDocument::asUInt64(JsonToken from, StringSpan path, uint64_t& value) const
{
    return asUInt64(from, path, value, {});
}
SC::ResultJson SC::JsonDocument::asUInt64(StringSpan path, uint64_t& value, Span<const int64_t> indexes) const
{
    JsonToken token;
    SC_TRY(findPath(path, indexes, token));
    return asUInt64(token, value);
}
SC::ResultJson SC::JsonDocument::asUInt64(JsonToken from, StringSpan path, uint64_t& value,
                                          Span<const int64_t> indexes) const
{
    JsonToken token;
    SC_TRY(findPath(from, path, indexes, token));
    return asUInt64(token, value);
}

SC::ResultJson SC::JsonDocument::asDouble(StringSpan path, double& value) const { return asDouble(path, value, {}); }
SC::ResultJson SC::JsonDocument::asDouble(JsonToken from, StringSpan path, double& value) const
{
    return asDouble(from, path, value, {});
}
SC::ResultJson SC::JsonDocument::asDouble(StringSpan path, double& value, Span<const int64_t> indexes) const
{
    JsonToken token;
    SC_TRY(findPath(path, indexes, token));
    return asDouble(token, value);
}
SC::ResultJson SC::JsonDocument::asDouble(JsonToken from, StringSpan path, double& value,
                                          Span<const int64_t> indexes) const
{
    JsonToken token;
    SC_TRY(findPath(from, path, indexes, token));
    return asDouble(token, value);
}

SC::ResultJson SC::JsonDocument::rawString(StringSpan path, StringSpan& value) const
{
    return rawString(path, value, {});
}
SC::ResultJson SC::JsonDocument::rawString(JsonToken from, StringSpan path, StringSpan& value) const
{
    return rawString(from, path, value, {});
}
SC::ResultJson SC::JsonDocument::rawString(StringSpan path, StringSpan& value, Span<const int64_t> indexes) const
{
    JsonToken token;
    SC_TRY(findPath(path, indexes, token));
    if (token.type != JsonToken::String)
        return ResultJson(ResultJson::WrongTokenType, token.sourceStart);
    value = rawString(token);
    return ResultJson(true);
}
SC::ResultJson SC::JsonDocument::rawString(JsonToken from, StringSpan path, StringSpan& value,
                                           Span<const int64_t> indexes) const
{
    JsonToken token;
    SC_TRY(findPath(from, path, indexes, token));
    if (token.type != JsonToken::String)
        return ResultJson(ResultJson::WrongTokenType, token.sourceStart);
    value = rawString(token);
    return ResultJson(true);
}
