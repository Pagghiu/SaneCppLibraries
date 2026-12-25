// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once

namespace SC
{
namespace
{
inline ResultJsonTree jsonStringStorageSize(StringSpan raw, bool hasEscapes, size_t& outputSize)
{
    if (hasEscapes)
        return unescapedJsonStringSize(raw, outputSize);
    outputSize = raw.sizeInBytes();
    return ResultJsonTree(true);
}

inline ResultJsonTree splitCreateLeafPath(StringSpan path, StringSpan& parentPath, StringSpan& leafKey,
                                          bool& leafKeyHasEscapes)
{
    if (path.isEmpty())
        return ResultJsonTree(ResultJson::InvalidPath);

    const char* bytes = path.bytesWithoutTerminator();
    size_t      pos   = 0;
    while (pos < path.sizeInBytes())
    {
        if (bytes[pos] == '.')
            return ResultJsonTree(ResultJson::InvalidPath, pos);
        if (isQuotedPathKey(path, pos))
        {
            const size_t keyStart = pos;
            SC_TRY(parseQuotedPathKey(path, pos, leafKey));
            if (pos == path.sizeInBytes())
            {
                size_t parentEnd = keyStart;
                if (parentEnd != 0 and bytes[parentEnd - 1] == '.')
                    parentEnd -= 1;
                parentPath        = StringSpan({bytes, parentEnd}, false, path.getEncoding());
                leafKeyHasEscapes = true;
                return ResultJsonTree(true);
            }
        }
        else if (bytes[pos] != '[')
        {
            const size_t keyStart = pos;
            while (pos < path.sizeInBytes() and bytes[pos] != '.' and bytes[pos] != '[')
            {
                if (bytes[pos] == '{' or bytes[pos] == '}')
                    return ResultJsonTree(ResultJson::InvalidPath, pos);
                pos += 1;
            }
            if (pos == keyStart)
                return ResultJsonTree(ResultJson::InvalidPath, pos);
            if (pos == path.sizeInBytes())
            {
                size_t parentEnd = keyStart;
                if (parentEnd != 0 and bytes[parentEnd - 1] == '.')
                    parentEnd -= 1;
                parentPath        = StringSpan({bytes, parentEnd}, false, path.getEncoding());
                leafKey           = StringSpan({bytes + keyStart, pos - keyStart}, false, path.getEncoding());
                leafKeyHasEscapes = false;
                return ResultJsonTree(true);
            }
        }
        while (pos < path.sizeInBytes() and bytes[pos] == '[' and not isQuotedPathKey(path, pos))
        {
            const size_t start = pos + 1;
            pos += 1;
            while (pos < path.sizeInBytes() and bytes[pos] != ']')
                pos += 1;
            if (pos >= path.sizeInBytes())
                return ResultJsonTree(ResultJson::InvalidPath, start);
            if (pos == start)
                return ResultJsonTree(ResultJson::InvalidPathIndex, start);
            pos += 1;
        }
        if (pos >= path.sizeInBytes())
            return ResultJsonTree(ResultJson::PathNotFound);
        if (isQuotedPathKey(path, pos))
            continue;
        if (bytes[pos] != '.')
            return ResultJsonTree(ResultJson::InvalidPath, pos);
        pos += 1;
        if (pos >= path.sizeInBytes())
            return ResultJsonTree(ResultJson::InvalidPath, pos);
    }
    return ResultJsonTree(ResultJson::InvalidPath);
}

inline bool stringEqualsView(StringSpan left, StringSpan right)
{
    if (left.sizeInBytes() != right.sizeInBytes())
        return false;
    const char* leftBytes  = left.bytesWithoutTerminator();
    const char* rightBytes = right.bytesWithoutTerminator();
    for (size_t idx = 0; idx < left.sizeInBytes(); ++idx)
    {
        if (leftBytes[idx] != rightBytes[idx])
            return false;
    }
    return true;
}

inline ResultJsonTree validateLogicalString(StringSpan value)
{
    if (value.getEncoding() != StringEncoding::Ascii and value.getEncoding() != StringEncoding::Utf8)
        return ResultJsonTree(ResultJson::UnsupportedEncoding);

    const char* bytes = value.bytesWithoutTerminator();
    if (bytes == nullptr and value.sizeInBytes() != 0)
        return ResultJsonTree(ResultJson::UnexpectedEnd);

    if (value.getEncoding() == StringEncoding::Ascii)
    {
        for (size_t idx = 0; idx < value.sizeInBytes(); ++idx)
        {
            if (static_cast<unsigned char>(bytes[idx]) >= 0x80)
                return ResultJsonTree(ResultJson::InvalidUtf8, idx);
        }
        return ResultJsonTree(true);
    }

    size_t pos = 0;
    while (pos < value.sizeInBytes())
    {
        const unsigned char current = static_cast<unsigned char>(bytes[pos]);
        size_t              length  = 0;
        uint32_t            codePoint;
        if (current < 0x80)
        {
            pos += 1;
            continue;
        }
        if (current >= 0xc2 and current <= 0xdf)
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
            return ResultJsonTree(ResultJson::InvalidUtf8, pos);
        }

        if (pos + length > value.sizeInBytes())
            return ResultJsonTree(ResultJson::UnexpectedEnd, pos);
        for (size_t idx = 1; idx < length; ++idx)
        {
            const unsigned char c = static_cast<unsigned char>(bytes[pos + idx]);
            if ((c & 0xc0) != 0x80)
                return ResultJsonTree(ResultJson::InvalidUtf8, pos + idx);
            codePoint = (codePoint << 6) | static_cast<uint32_t>(c & 0x3f);
        }
        if ((length == 3 and codePoint < 0x800) or (length == 4 and codePoint < 0x10000) or
            (codePoint >= 0xd800 and codePoint <= 0xdfff) or codePoint > 0x10ffff)
        {
            return ResultJsonTree(ResultJson::InvalidUtf8, pos);
        }
        pos += length;
    }
    return ResultJsonTree(true);
}

inline ResultJsonTree makeCapacityError(ResultJsonTree::TreeError error, size_t requiredNodes, size_t requiredBytes)
{
    ResultJsonTree result(error);
    result.requiredNodes = requiredNodes;
    result.requiredBytes = requiredBytes;
    return result;
}
} // namespace
} // namespace SC
