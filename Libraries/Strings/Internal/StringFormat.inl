// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

#include "../../Common/IGrowableBufferStringPath.h"
#include "../../Strings/Console.h" // TODO: Console here is a module circular dependency. Consider type-erasing with a Function
#include "../../Strings/StringConverter.h"
#include "../../Strings/StringFormat.h"

#include <inttypes.h> // PRIu64 / PRIi64
#include <stdio.h>    // snprintf
#include <wchar.h>    // wcslen

namespace SC
{

template <size_t BUFFER_SIZE = 100, size_t FORMAT_LENGTH, typename Value>
static bool formatSprintf(StringFormatOutput& data, const char (&formatSpecifier)[FORMAT_LENGTH], StringView specifier,
                          const Value value)
{
    const size_t SPECIFIER_SIZE = 50;
    char         compoundSpecifier[SPECIFIER_SIZE];
    compoundSpecifier[0]         = '%';
    const size_t specifierLength = specifier.sizeInBytes();
    if (specifierLength > sizeof(compoundSpecifier) - FORMAT_LENGTH - 2)
        return false; // if someone things it's a good idea doing a specifier > 50 chars...
    if (specifierLength > 0)
    {
        memcpy(compoundSpecifier + 1, specifier.bytesWithoutTerminator(), specifierLength);
    }
    memcpy(compoundSpecifier + 1 + specifierLength, formatSpecifier, FORMAT_LENGTH);
    compoundSpecifier[1 + specifierLength + FORMAT_LENGTH] = 0;
    char       buffer[BUFFER_SIZE];
    const int  numCharsExcludingTerminator = snprintf(buffer, sizeof(buffer), compoundSpecifier, value);
    const bool validResult =
        (numCharsExcludingTerminator >= 0) and (static_cast<size_t>(numCharsExcludingTerminator + 1) < BUFFER_SIZE);
    return validResult && data.append(StringView({buffer, static_cast<size_t>(numCharsExcludingTerminator)}, true,
                                                 StringEncoding::Ascii));
}
#if SC_COMPILER_MSVC || SC_COMPILER_CLANG_CL
#if SC_PLATFORM_64_BIT == 0
bool StringFormatterFor<ssize_t>::format(StringFormatOutput& data, const StringSpan specifier, const long value)
{
    constexpr char formatSpecifier[] = "d";
    return formatSprintf(data, formatSpecifier, specifier, value);
}
#endif
#else
#if !SC_PLATFORM_LINUX && !(SC_PLATFORM_WINDOWS && SC_PLATFORM_64_BIT) &&                                              \
    !((SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD || defined(__FTLC__)) && SC_PLATFORM_64_BIT)
bool StringFormatterFor<SC::size_t>::format(StringFormatOutput& data, const StringSpan specifier,
                                            const SC::size_t value)
{
    constexpr char formatSpecifier[] = "zu";
    return formatSprintf(data, formatSpecifier, specifier, value);
}

bool StringFormatterFor<SC::ssize_t>::format(StringFormatOutput& data, const StringSpan specifier,
                                             const SC::ssize_t value)
{
    constexpr char formatSpecifier[] = "zd";
    return formatSprintf(data, formatSpecifier, specifier, value);
}
#endif
#endif

bool StringFormatterFor<SC::int64_t>::format(StringFormatOutput& data, const StringSpan specifier,
                                             const SC::int64_t value)
{
    constexpr char formatSpecifier[] = PRIi64;
    return formatSprintf(data, formatSpecifier, specifier, value);
}

bool StringFormatterFor<SC::uint64_t>::format(StringFormatOutput& data, const StringSpan specifier,
                                              const SC::uint64_t value)
{
    constexpr char formatSpecifier[] = PRIu64;
    return formatSprintf(data, formatSpecifier, specifier, value);
}

bool StringFormatterFor<SC::int32_t>::format(StringFormatOutput& data, const StringSpan specifier,
                                             const SC::int32_t value)
{
    constexpr char formatSpecifier[] = "d";
    return formatSprintf(data, formatSpecifier, specifier, value);
}

bool StringFormatterFor<SC::uint32_t>::format(StringFormatOutput& data, const StringSpan specifier,
                                              const SC::uint32_t value)
{
    constexpr char formatSpecifier[] = "d";
    return formatSprintf(data, formatSpecifier, specifier, value);
}

bool StringFormatterFor<SC::int16_t>::format(StringFormatOutput& data, const StringSpan specifier,
                                             const SC::int16_t value)
{
    return StringFormatterFor<SC::int32_t>::format(data, specifier, value);
}

bool StringFormatterFor<SC::uint16_t>::format(StringFormatOutput& data, const StringSpan specifier,
                                              const SC::uint16_t value)
{
    return StringFormatterFor<SC::uint32_t>::format(data, specifier, value);
}
bool StringFormatterFor<SC::int8_t>::format(StringFormatOutput& data, const StringSpan specifier,
                                            const SC::int8_t value)
{
    return StringFormatterFor<SC::int32_t>::format(data, specifier, value);
}

bool StringFormatterFor<SC::uint8_t>::format(StringFormatOutput& data, const StringSpan specifier,
                                             const SC::uint8_t value)
{
    return StringFormatterFor<SC::uint32_t>::format(data, specifier, value);
}

bool StringFormatterFor<bool>::format(StringFormatOutput& data, const StringSpan specifier, const bool value)
{
    (void)(specifier);
    return data.append(value ? "true"_a8 : "false"_a8);
}

static bool formatFloatingPoint(StringFormatOutput& data, StringSpan specifier, double value)
{
    const char*  text = specifier.bytesWithoutTerminator();
    const size_t size = specifier.sizeInBytes();
    if (size == 0 or text[size - 1] != 'e')
        return formatSprintf(data, "f", specifier, value);

    // Accept e or .Ne. Never pass the format string itself to printf.
    int precision = 6;
    if (size > 1)
    {
        if (size < 3 or text[0] != '.')
            return false;
        precision = 0;
        for (size_t idx = 1; idx + 1 < size; ++idx)
        {
            if (text[idx] < '0' or text[idx] > '9')
                return false;
            precision = precision * 10 + (text[idx] - '0');
            if (precision > 17)
                return false;
        }
    }

    char      buffer[64];
    const int length = ::snprintf(buffer, sizeof(buffer), "%.*e", precision, value);
    if (length <= 0 or static_cast<size_t>(length) >= sizeof(buffer))
        return false;
    const size_t lead = buffer[0] == '-' ? 2 : 1;
    if (buffer[lead - 1] < '0' or buffer[lead - 1] > '9')
        return false;
    // The locale radix can be multiple bytes. Keep the requested digits and exponent.
    size_t exponent = lead;
    while (exponent < static_cast<size_t>(length) and buffer[exponent] != 'e')
        ++exponent;
    if (exponent == static_cast<size_t>(length) or exponent < lead + static_cast<size_t>(precision))
        return false;
    const size_t fraction = exponent - static_cast<size_t>(precision);
    SC_TRY(data.append(StringView({buffer, lead}, false, StringEncoding::Ascii)));
    if (precision > 0)
        SC_TRY(data.append("."));
    return data.append(
        StringView({buffer + fraction, static_cast<size_t>(length) - fraction}, true, StringEncoding::Ascii));
}

bool StringFormatterFor<float>::format(StringFormatOutput& data, const StringSpan specifier, const float value)
{
    return formatFloatingPoint(data, specifier, static_cast<double>(value));
}

bool StringFormatterFor<double>::format(StringFormatOutput& data, const StringSpan specifier, const double value)
{
    return formatFloatingPoint(data, specifier, value);
}

bool StringFormatterFor<char>::format(StringFormatOutput& data, const StringSpan specifier, const char value)
{
    (void)(specifier);
    return data.append(StringView({&value, sizeof(value)}, false, StringEncoding::Ascii));
}

bool StringFormatterFor<const char*>::format(StringFormatOutput& data, const StringSpan specifier, const char* value)
{
    (void)(specifier);
    return data.append(StringView::fromNullTerminated(value, StringEncoding::Ascii));
}

bool StringFormatterFor<const void*>::format(StringFormatOutput& data, const StringSpan specifier, const void* value)
{
    constexpr char formatSpecifier[] = "p";
    return formatSprintf(data, formatSpecifier, specifier, value);
}

#if SC_PLATFORM_WINDOWS
bool StringFormatterFor<wchar_t>::format(StringFormatOutput& data, const StringSpan specifier, const wchar_t value)
{
    (void)(specifier);
    return data.append(StringView({&value, 1}, false));
}

bool StringFormatterFor<const wchar_t*>::format(StringFormatOutput& data, const StringSpan specifier,
                                                const wchar_t* value)
{
    (void)(specifier);
    return data.append(StringView({value, wcslen(value)}, true));
}
#endif

bool StringFormatterFor<StringView>::format(StringFormatOutput& data, const StringSpan specifier,
                                            const StringView value)
{
    (void)(specifier);
    return data.append(value);
}

bool StringFormatterFor<StringSpan>::format(StringFormatOutput& data, const StringSpan specifier, StringSpan value)
{
    (void)(specifier);
    return data.append(value);
}

bool StringFormatterFor<StringPath>::format(StringFormatOutput& data, const StringSpan specifier, const StringPath& str)
{
    return StringFormatterFor<StringSpan>::format(data, specifier, str.view());
}

//-----------------------------------------------------------------------------------------------------------------------
// StringFormatOutput
//-----------------------------------------------------------------------------------------------------------------------
bool StringFormatOutput::append(StringView text)
{
    if (text.isEmpty())
    {
        return true;
    }
    if (console != nullptr)
    {
        if (useStdOut)
        {
            console->print(text);
        }
        else
        {
            console->printError(text);
        }
        return true;
    }
    else if (growableBuffer != nullptr)
    {
        return StringConverter::appendEncodingTo(encoding, text, *growableBuffer, StringConverter::DoNotTerminate);
    }
    else
    {
        SC_STRINGS_ASSERT_DEBUG("StringFormatOutput::write - Forgot to set buffer or console" && 0);
        return false;
    }
}

StringFormatOutput::StringFormatOutput(StringEncoding encoding, Console& newConsole, bool useStdOut)
    : encoding(encoding), useStdOut(useStdOut)
{
    console = &newConsole;
}

void StringFormatOutput::onFormatBegin()
{
    if (growableBuffer != nullptr)
    {
        backupSize = growableBuffer->getDirectAccess().sizeInBytes;
    }
}

bool StringFormatOutput::onFormatSucceeded()
{
    if (growableBuffer != nullptr)
    {
        SC_TRY(StringConverter::appendEncodingTo(encoding, {}, *growableBuffer, StringConverter::DoNotTerminate));
        growableBuffer = nullptr;
        return true;
    }
    return true;
}

void StringFormatOutput::onFormatFailed()
{
    if (growableBuffer != nullptr)
    {
        SC_STRINGS_ASSERT_RELEASE(growableBuffer->resizeWithoutInitializing(backupSize));
        growableBuffer = nullptr;
    }
}

} // namespace SC
