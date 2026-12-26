// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "../Tls.h"

namespace SC
{
// Select an SSPI record mode, not a cipher or a handshake transcript. Retain
// the original records for Schannel. The caller appends input without moving
// its prefix and provides the same scratch space until the decision is final.
struct TlsClientHello
{
    enum class Offer : uint8_t
    {
        Incomplete,
        Invalid,
        TLS12,
        TLS13
    };

    size_t offset;
    size_t assembled;

    static size_t read16(const unsigned char* data) { return size_t(data[0]) * 256 + data[1]; }

    // RFC 8446 sections 4.1.2 and 4.2.1. Unknown extensions and GREASE
    // versions are opaque. An explicit list overrides legacy_version.
    static Offer inspect(const unsigned char* data, size_t size)
    {
        if (size < 35 or read16(data) != 0x0303 or data[34] > 32)
            return Offer::Invalid;
        size_t pos = 35 + data[34];
        if (pos + 2 > size)
            return Offer::Invalid;
        const size_t suites = read16(data + pos);
        pos += 2;
        if (suites < 2 or suites % 2 or pos + suites >= size)
            return Offer::Invalid;
        pos += suites;
        const size_t compression = data[pos++];
        if (not compression or pos + compression > size)
            return Offer::Invalid;
        pos += compression;
        if (pos == size)
            return Offer::TLS12;
        if (pos + 2 > size or read16(data + pos) != size - pos - 2)
            return Offer::Invalid;
        pos += 2;
        Offer result = Offer::TLS12;
        bool  seen   = false;
        while (pos < size)
        {
            if (size - pos < 4)
                return Offer::Invalid;
            const size_t type   = read16(data + pos);
            const size_t length = read16(data + pos + 2);
            pos += 4;
            if (length > size - pos)
                return Offer::Invalid;
            if (type == 43)
            {
                if (seen or length < 3 or length % 2 == 0 or data[pos] != length - 1)
                    return Offer::Invalid;
                seen   = true;
                result = Offer::Invalid;
                for (size_t i = 1; i < length; i += 2)
                {
                    const size_t version = read16(data + pos + i);
                    if (version == 0x0304)
                        result = Offer::TLS13;
                    else if (version == 0x0303 and result != Offer::TLS13)
                        result = Offer::TLS12;
                }
            }
            pos += length;
        }
        return result;
    }

    Offer feed(Span<const char> input, Span<char> scratch)
    {
        const auto* hello = reinterpret_cast<const unsigned char*>(scratch.data());
        while (input.sizeInBytes() >= offset + 5)
        {
            const auto*  record = reinterpret_cast<const unsigned char*>(input.data() + offset);
            const size_t length = read16(record + 3);
            if (record[0] != 22 or record[1] != 3 or not length or length > 16384 or
                length > scratch.sizeInBytes() - assembled)
                return Offer::Invalid;
            if (input.sizeInBytes() - offset - 5 < length)
                break;
            for (size_t i = 0; i < length; ++i)
                scratch[assembled++] = input.data()[offset + 5 + i];
            offset += 5 + length;
            if (assembled < 4)
                continue;
            const size_t expected = 4 + size_t(hello[1]) * 65536 + read16(hello + 2);
            if (hello[0] != 1 or expected > scratch.sizeInBytes() or assembled > expected)
                return Offer::Invalid;
            if (assembled == expected)
                return inspect(hello + 4, assembled - 4);
        }
        return Offer::Incomplete;
    }
};
} // namespace SC
