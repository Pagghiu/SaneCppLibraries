// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

#include "../../Strings/StringView.h"

#include <errno.h>  // errno
#include <stdint.h> // INT32_MIN/MAX
#include <stdlib.h> // atoi
#include <string.h> // strlen

bool SC::StringView::parseInt32(int32_t& value) const
{
    if (text == nullptr)
        return false;
    char buffer[12]; // 10 digits + sign + nullTerm
    switch (getEncoding())
    {
    case StringEncoding::Utf16: {
        StringIteratorUTF16 it(getIterator<StringIteratorUTF16>());
        StringCodePoint     codePoint;
        if (not it.advanceRead(codePoint))
            return false;

        if ((codePoint < '0' or codePoint > '9') and (codePoint != '-' and codePoint != '+'))
            return false;
        size_t index    = 0;
        buffer[index++] = static_cast<char>(codePoint);

        while (it.advanceRead(codePoint))
        {
            if (index >= sizeof(buffer) - 1 or codePoint < '0' or codePoint > '9')
                return false;
            buffer[index++] = static_cast<char>(codePoint);
        }
        buffer[index] = 0;

        return StringView({buffer, sizeof(buffer) - 1}, true, StringEncoding::Ascii).parseInt32(value);
    }
    break;

    default: {
        const auto* parseText = text;
        if (!hasNullTerm)
        {
            if (textSizeInBytes >= sizeof(buffer))
                return false;
            memcpy(buffer, text, textSizeInBytes);
            buffer[textSizeInBytes] = 0;
            parseText               = buffer;
        }
        errno = 0;
        char* endText;
        auto  parsed = ::strtol(parseText, &endText, 10);
        if (errno == 0 && parseText < endText)
        {
            if (parsed >= INT32_MIN and parsed <= INT32_MAX)
            {
                value = static_cast<int32_t>(parsed);
                return true;
            }
        }
    }
    break;
    }

    return false;
}

bool SC::StringView::parseUInt64(uint64_t& value) const
{
    if (isEmpty())
        return false;
    return withIterator(
        [&](auto it)
        {
            uint64_t        parsed = 0;
            StringCodePoint character;
            while (it.advanceRead(character))
            {
                if (character < '0' or character > '9')
                    return false;
                const uint64_t digit = character - '0';
                if (parsed > (UINT64_MAX - digit) / 10)
                    return false;
                parsed = parsed * 10 + digit;
            }
            value = parsed;
            return true;
        });
}

bool SC::StringView::parseFloat(float& value) const
{
    double dValue;
    if (parseDouble(dValue))
    {
        value = static_cast<float>(dValue);
        return true;
    }
    return false;
}

bool SC::StringView::parseDouble(double& value) const
{
    if (isEmpty() or (getEncoding() == StringEncoding::Utf16 and textSizeInBytes % 2 != 0))
        return false;

    return withIterator(
        [&](auto it)
        {
            StringCodePoint c;
            bool            exhausted = false;
            auto            next      = [&]()
            {
                exhausted = not it.advanceRead(c);
                if (exhausted)
                    c = 0;
            };
            next();
            const bool negative = c == '-';
            if (negative or c == '+')
                next();

            // As in JSON, retain enough digits to distinguish every binary64 rounding midpoint.
            // Pass only digits and an exponent to strtod, never a locale-dependent radix character.
            constexpr size_t maxDigits = 768;
            char             converted[maxDigits + 32];
            size_t           count      = 0;
            int64_t          exponent   = 0;
            bool             fractional = false;
            bool             sawDigit   = false;
            bool             sticky     = false;
            while (true)
            {
                if (c == '.' and not fractional)
                    fractional = true;
                else if (c >= '0' and c <= '9')
                {
                    sawDigit = true;
                    if (fractional)
                        --exponent;
                    if (count != 0 or c != '0')
                    {
                        if (count < maxDigits)
                            converted[count++] = static_cast<char>(c);
                        else
                        {
                            ++exponent;
                            sticky |= c != '0';
                        }
                    }
                }
                else
                    break;
                next();
            }
            if (not sawDigit)
                return false;
            if (c == 'e' or c == 'E')
            {
                next();
                const bool negativeExponent = c == '-';
                if (negativeExponent or c == '+')
                    next();
                if (c < '0' or c > '9')
                    return false;
                int64_t explicitExponent = 0;
                do
                {
                    if (explicitExponent < 10000000000LL)
                        explicitExponent = explicitExponent * 10 + (c - '0');
                    next();
                } while (c >= '0' and c <= '9');
                exponent += negativeExponent ? -explicitExponent : explicitExponent;
            }
            if (not exhausted)
                return false;

            if (count == 0)
            {
                value = negative ? -0.0 : 0.0;
                return true;
            }
            while (count > 64 and converted[count - 1] == '0')
            {
                --count;
                ++exponent;
            }
            if (sticky)
            {
                converted[count++] = '1';
                --exponent;
            }
            converted[count++] = 'e';
            if (exponent < 0)
            {
                converted[count++] = '-';
                exponent           = -exponent;
            }
            char   reversed[20];
            size_t digits = 0;
            do
            {
                reversed[digits++] = static_cast<char>('0' + exponent % 10);
                exponent /= 10;
            } while (exponent != 0);
            while (digits != 0)
                converted[count++] = reversed[--digits];
            converted[count]    = 0;
            const double parsed = strtod(converted, nullptr);
            value               = negative ? -parsed : parsed;
            return true;
        });
}

static constexpr uint32_t stringViewLowercaseASCII(uint32_t codePoint)
{
    return (codePoint >= 'A' and codePoint <= 'Z') ? static_cast<uint32_t>(codePoint - 'A' + 'a') : codePoint;
}

bool SC::StringView::equalsIgnoreCaseASCII(const StringView str) const
{
    return withIterators(*this, str,
                         [](auto it1, auto it2)
                         {
                             uint32_t codePoint1 = 0;
                             uint32_t codePoint2 = 0;
                             while (true)
                             {
                                 const bool has1 = it1.advanceRead(codePoint1);
                                 const bool has2 = it2.advanceRead(codePoint2);
                                 if (has1 != has2)
                                 {
                                     return false;
                                 }
                                 if (not has1)
                                 {
                                     return true;
                                 }
                                 if (stringViewLowercaseASCII(codePoint1) != stringViewLowercaseASCII(codePoint2))
                                 {
                                     return false;
                                 }
                             }
                         });
}

bool SC::StringView::startsWith(const StringView str) const
{
    if (hasCompatibleEncoding(str))
    {
        if (str.textSizeInBytes <= textSizeInBytes)
        {
            const StringView ours({text, str.textSizeInBytes}, false, getEncoding());
            return str == ours;
        }
        return false;
    }
    return withIterator([str](auto it1) { return str.withIterator([it1](auto it2) { return it1.startsWith(it2); }); });
}

bool SC::StringView::startsWithIgnoreCaseASCII(const StringView str) const
{
    return withIterators(*this, str,
                         [](auto it1, auto it2)
                         {
                             uint32_t codePoint1 = 0;
                             uint32_t codePoint2 = 0;
                             while (it2.advanceRead(codePoint2))
                             {
                                 if (not it1.advanceRead(codePoint1))
                                 {
                                     return false;
                                 }
                                 if (stringViewLowercaseASCII(codePoint1) != stringViewLowercaseASCII(codePoint2))
                                 {
                                     return false;
                                 }
                             }
                             return true;
                         });
}

bool SC::StringView::endsWith(const StringView str) const
{
    if (hasCompatibleEncoding(str))
    {
        if (str.sizeInBytes() <= sizeInBytes())
        {
            const StringView ours({text + textSizeInBytes - str.textSizeInBytes, str.textSizeInBytes}, false,
                                  getEncoding());
            return str == ours;
        }
        return false;
    }
    return withIterator([str](auto it1) { return str.withIterator([it1](auto it2) { return it1.endsWith(it2); }); });
}

bool SC::StringView::containsString(const StringView str) const
{
    return withIterators(*this, str, [](auto it1, auto it2) { return it1.advanceAfterFinding(it2); });
}

bool SC::StringView::containsStringIgnoreCaseASCII(const StringView str) const
{
    if (str.isEmpty())
    {
        return true;
    }
    return withIterators(*this, str,
                         [](auto haystackStart, auto needleStart)
                         {
                             uint32_t ignoredCodePoint = 0;
                             while (true)
                             {
                                 auto haystack = haystackStart;
                                 auto needle   = needleStart;

                                 uint32_t haystackCodePoint = 0;
                                 uint32_t needleCodePoint   = 0;
                                 bool     matches           = true;
                                 while (needle.advanceRead(needleCodePoint))
                                 {
                                     if (not haystack.advanceRead(haystackCodePoint) or
                                         stringViewLowercaseASCII(haystackCodePoint) !=
                                             stringViewLowercaseASCII(needleCodePoint))
                                     {
                                         matches = false;
                                         break;
                                     }
                                 }
                                 if (matches)
                                 {
                                     return true;
                                 }
                                 if (not haystackStart.advanceRead(ignoredCodePoint))
                                 {
                                     return false;
                                 }
                             }
                         });
}

bool SC::StringView::splitAfter(const StringView stringToMatch, StringView& remainingAfterSplit) const
{
    return withIterators(*this, stringToMatch,
                         [&](auto it1, auto it2)
                         {
                             if (it1.advanceAfterFinding(it2))
                             {
                                 remainingAfterSplit = StringView::fromIteratorUntilEnd(it1);
                                 return true;
                             }
                             return false;
                         });
}

bool SC::StringView::splitBefore(const StringView stringToMatch, StringView& stringBeforeSplit) const
{
    return withIterators(*this, stringToMatch,
                         [&](auto it1, auto it2)
                         {
                             if (it1.advanceBeforeFinding(it2))
                             {
                                 stringBeforeSplit = StringView::fromIteratorFromStart(it1);
                                 return true;
                             }
                             return false;
                         });
}

bool SC::StringView::splitOnce(StringView separator, StringView& before, StringView& after) const
{
    if (isEmpty() or separator.isEmpty())
        return false;
    return withIterators(*this, separator,
                         [&](auto source, auto match)
                         {
                             if (not source.advanceBeforeFinding(match))
                                 return false;
                             const StringView prefix = fromIteratorFromStart(source);
                             while (match.stepForward())
                             {
                                 if (not source.stepForward())
                                     return false;
                             }
                             const StringView suffix = fromIteratorUntilEnd(source);
                             before                  = prefix;
                             after                   = suffix;
                             return true;
                         });
}

bool SC::StringView::containsCodePoint(StringCodePoint c) const
{
    return withIterator([c](auto it) { return it.advanceUntilMatches(c); });
}

bool SC::StringView::endsWithAnyOf(Span<const StringCodePoint> codePoints) const
{
    return withIterator([codePoints](auto it) { return it.endsWithAnyOf(codePoints); });
}

bool SC::StringView::startsWithAnyOf(Span<const StringCodePoint> codePoints) const
{
    return withIterator([codePoints](auto it) { return it.startsWithAnyOf(codePoints); });
}

SC::StringView SC::StringView::sliceStartEnd(size_t start, size_t end) const
{
    return withIterator(
        [&](auto it)
        {
            SC_STRINGS_ASSERT_RELEASE(it.advanceCodePoints(start));
            auto startIt = it;
            SC_STRINGS_ASSERT_RELEASE(start <= end && it.advanceCodePoints(end - start));
            const size_t distance = static_cast<size_t>(it.bytesDistanceFrom(startIt));
            return StringView({startIt.it, distance},
                              hasNullTerm and (start + distance == sizeInBytesIncludingTerminator()), getEncoding());
        });
}

SC::StringView SC::StringView::sliceStart(size_t offset) const
{
    return withIterator(
        [&](auto it)
        {
            SC_STRINGS_ASSERT_RELEASE(it.advanceCodePoints(offset));
            auto startIt = it;
            it.setToEnd();
            const size_t distance = static_cast<size_t>(it.bytesDistanceFrom(startIt));
            return StringView({startIt.it, distance},
                              hasNullTerm and (offset + distance == sizeInBytesIncludingTerminator()), getEncoding());
        });
}

SC::StringView SC::StringView::sliceEnd(size_t offset) const
{
    return withIterator(
        [&](auto it)
        {
            auto startIt = it;
            it.setToEnd();
            SC_STRINGS_ASSERT_RELEASE(it.reverseAdvanceCodePoints(offset));
            const size_t distance = static_cast<size_t>(it.bytesDistanceFrom(startIt));
            return StringView({startIt.it, distance},
                              hasNullTerm and (offset + distance == sizeInBytesIncludingTerminator()), getEncoding());
        });
}

SC::StringView SC::StringView::trimEndAnyOf(Span<const StringCodePoint> codePoints) const
{
    auto sv = *this;
    while (sv.endsWithAnyOf(codePoints))
    {
        sv = sv.sliceEnd(1);
    }
    return sv;
}

SC::StringView SC::StringView::trimStartAnyOf(Span<const StringCodePoint> codePoints) const
{
    auto sv = *this;
    while (sv.startsWithAnyOf(codePoints))
    {
        sv = sv.sliceStart(1);
    }
    return sv;
}

SC::StringView SC::StringView::trimAnyOf(Span<const StringCodePoint> codePoints) const
{
    return trimEndAnyOf(codePoints).trimStartAnyOf(codePoints);
}

SC::StringView SC::StringView::trimWhiteSpaces() const { return trimAnyOf({'\r', '\n', '\t', ' '}); }

SC::StringView SC::StringView::sliceStartLength(size_t start, size_t length) const
{
    return sliceStartEnd(start, start + length);
}

bool SC::StringView::isIntegerNumber() const
{
    return withIterator(
        [&](auto it)
        {
            (void)it.advanceIfMatchesAny({'-', '+'}); // optional
            bool matchedAtLeastOneDigit = false;
            while (it.advanceIfMatchesRange('0', '9'))
                matchedAtLeastOneDigit = true;
            return matchedAtLeastOneDigit and it.isAtEnd();
        });
}

bool SC::StringView::isFloatingNumber() const
{
    // TODO: Floating point exponential notation
    return withIterator(
        [&](auto it)
        {
            (void)it.advanceIfMatchesAny({'-', '+'}); // optional
            bool matchedAtLeastOneDigit = false;
            while (it.advanceIfMatchesRange('0', '9'))
                matchedAtLeastOneDigit = true;
            if (it.advanceIfMatches('.')) // optional
                while (it.advanceIfMatchesRange('0', '9'))
                    matchedAtLeastOneDigit = true;
            return matchedAtLeastOneDigit and it.isAtEnd();
        });
}

//-----------------------------------------------------------------------------------------------------------------------
// StringViewTokenizer
//-----------------------------------------------------------------------------------------------------------------------
[[nodiscard]] bool SC::StringViewTokenizer::isFinished() const { return remaining.isEmpty(); }

bool SC::StringViewTokenizer::tokenizeNext(Span<const StringCodePoint> separators, Options options)
{
    if (isFinished())
    {
        return false;
    }
    auto oldNonEmpty = numSplitsNonEmpty;
    remaining.withIterator(
        [&](auto iterator)
        {
            auto originalTextStart = originalText.getIterator<decltype(iterator)>();
            do
            {
                auto componentStart = iterator;
                (void)iterator.advanceUntilMatchesAny(separators, splittingCharacter);
                component = StringView::fromIterators(componentStart, iterator);
                processed = StringView::fromIterators(originalTextStart, iterator);
                (void)iterator.stepForward();
                remaining = StringView::fromIteratorUntilEnd(iterator);
                numSplitsTotal++;
                if (not component.isEmpty())
                {
                    numSplitsNonEmpty++;
                    break;
                }
                else if (options == IncludeEmpty)
                {
                    break;
                }
            } while (not remaining.isEmpty());
        });
    return options == IncludeEmpty ? true : numSplitsNonEmpty > oldNonEmpty;
}

SC::StringViewTokenizer& SC::StringViewTokenizer::countTokens(Span<const StringCodePoint> separators)
{
    while (tokenizeNext(separators, SkipEmpty)) {}
    return *this;
}
//-----------------------------------------------------------------------------------------------------------------------
// StringViewAlgorithms
//-----------------------------------------------------------------------------------------------------------------------

bool SC::StringAlgorithms::matchWildcard(StringView s1, StringView s2)
{
    return StringView::withIterators(s1, s2, [](auto it1, auto it2) { return matchWildcardIterator(it1, it2); });
}

template <typename StringIterator1, typename StringIterator2>
bool SC::StringAlgorithms::matchWildcardIterator(StringIterator1 pattern, StringIterator2 text)
{
    typename decltype(pattern)::CodePoint patternChar = 0;
    typename decltype(text)::CodePoint    textChar    = 0;
    StringIterator1                       lastPattern = pattern;
    StringIterator2                       lastText    = text;
    if (not pattern.read(patternChar))
    {
        // If pattern is empty, only match with an empty text
        return text.isAtEnd();
    }
    while (text.advanceRead(textChar))
    {
        if (patternChar == '*')
        {
            // Skip consecutive asterisks
            if (not pattern.advanceUntilDifferentFrom('*', &patternChar))
            {
                // but if pattern ends with asterisk, it matches everything
                return true;
            }
            lastPattern = pattern;
            lastText    = text;
            (void)lastText.stepForward();
        }
        else if (patternChar == '?' or patternChar == textChar)
        {
            (void)pattern.stepForward();
            (void)pattern.read(patternChar);
        }
        else if (not lastPattern.isAtStart())
        {
            pattern = lastPattern;
            text    = lastText;
            (void)pattern.read(patternChar);
            (void)lastText.stepForward();
        }
        else
        {
            return false;
        }
    }
    // Discard any trailing * and if pattern is at end
    if (pattern.advanceUntilDifferentFrom('*'))
    {
        // there are some more chars in the pattern that are unmatched
        return false;
    }
    else
    {
        // pattern is now at end and fully matched
        return true;
    }
};
