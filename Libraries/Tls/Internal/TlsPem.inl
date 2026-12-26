// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

template <size_t Begin, size_t End>
static size_t countTlsPemItems(Span<const char>       certificates, const char (&begin)[Begin], const char (&end)[End],
                               Span<Span<const char>> bodies = {})
{

    size_t offset = 0;
    size_t count  = 0;

    auto skipWhitespace = [&]
    {
        while (offset < certificates.sizeInBytes())
        {
            const char value = certificates[offset];
            if (value != ' ' and value != '\t' and value != '\r' and value != '\n')
                break;
            ++offset;
        }
    };
    skipWhitespace();
    while (offset < certificates.sizeInBytes())
    {
        if (certificates.sizeInBytes() - offset < sizeof(begin) - 1 or
            memcmp(certificates.data() + offset, begin, sizeof(begin) - 1) != 0)
            return false;
        offset += sizeof(begin) - 1;
        const size_t start = offset;
        while (offset < certificates.sizeInBytes() and certificates[offset] != '-')
        {
            const char value = certificates[offset++];
            if (not((value >= 'A' and value <= 'Z') or (value >= 'a' and value <= 'z') or
                    (value >= '0' and value <= '9') or value == '+' or value == '/' or value == '=' or value == ' ' or
                    value == '\t' or value == '\r' or value == '\n'))
                return false;
        }
        if (certificates.sizeInBytes() - offset < sizeof(end) - 1 or
            memcmp(certificates.data() + offset, end, sizeof(end) - 1) != 0)
            return false;
        if (not bodies.empty())
        {
            if (count == bodies.sizeInElements())
                return 0;
            bodies[count] = {certificates.data() + start, offset - start};
        }
        offset += sizeof(end) - 1;
        ++count;
        skipWhitespace();
    }
    return count;
}

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
static bool decodeTlsPemBody(Span<const char> body, Span<unsigned char> storage, size_t& size)
{
    unsigned bits    = 0;
    unsigned pending = 0;
    unsigned padding = 0;
    size             = 0;
    for (char c : body)
    {
        if (c == ' ' or c == '\t' or c == '\n' or c == '\r')
            continue;
        if (c == '=')
        {
            if (++padding > 2)
                return false;
            continue;
        }
        if (padding)
            return false;
        const int value = c >= 'A' and c <= 'Z'   ? c - 'A'
                          : c >= 'a' and c <= 'z' ? c - 'a' + 26
                          : c >= '0' and c <= '9' ? c - '0' + 52
                          : c == '+'              ? 62
                          : c == '/'              ? 63
                                                  : -1;
        if (value < 0)
            return false;
        bits = (bits << 6) | static_cast<unsigned>(value);
        pending += 6;
        if (pending >= 8)
        {
            if (size == storage.sizeInBytes())
                return false;
            pending -= 8;
            storage[size++] = static_cast<unsigned char>(bits >> pending);
        }
    }
    if (pending != padding * 2 or (bits & ((1u << pending) - 1)) != 0)
        return false;

    return size != 0;
}

// Accept only the version-zero RSA PrivateKeyInfo wrapper without optional attributes.
// Security.framework needs the inner PKCS#1 payload; CNG needs the complete PKCS#8.
static bool decodeTlsRsaKey(Span<const char> body, Span<unsigned char> storage, size_t& size,
                            Span<const unsigned char>& payload)
{
    if (not decodeTlsPemBody(body, storage, size))
        return false;
    size_t     offset = 0;
    const auto unwrap = [&](unsigned char tag)
    {
        // RSA-2048 and larger keys use two length octets in both wrappers.
        if (size - offset < 4 or storage[offset] != tag or storage[offset + 1] != 0x82)
            return false;
        const size_t length = static_cast<size_t>(storage[offset + 2]) * 256 + storage[offset + 3];
        offset += 4;
        return length >= 256 and length == size - offset;
    };
    static constexpr unsigned char rsa[] = {2, 1, 0, 0x30, 13, 6, 9, 0x2a, 0x86, 0x48, 0x86, 0xf7, 13, 1, 1, 1, 5, 0};
    if (not unwrap(0x30) or size - offset < sizeof(rsa) or memcmp(storage.data() + offset, rsa, sizeof(rsa)) != 0)
        return false;
    offset += sizeof(rsa);
    if (not unwrap(4))
        return false;
    payload = {storage.data() + offset, size - offset};
    return unwrap(0x30);
}
#endif
