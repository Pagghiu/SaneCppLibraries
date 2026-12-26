// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Libraries/Strings/StringView.h"
#include "Libraries/Containers/Algorithms/AlgorithmBubbleSort.h"
#include "Libraries/Testing/Testing.h"
#include <locale.h>
#include <string.h>

#if SC_PLATFORM_WINDOWS
#define SC_STRING_VIEW_TEST_NO_INLINE __declspec(noinline)
#else
#define SC_STRING_VIEW_TEST_NO_INLINE __attribute__((noinline))
#endif

namespace SC
{
struct StringViewTest;
}

struct SC::StringViewTest : public SC::TestCase
{
    StringViewTest(SC::TestReport& report) : TestCase(report, "StringViewTest")
    {
        testConstructionAndParsing();
        testSlicingAndSplitting();
        testPredicates();
        testOrderingAndTermination();
    }

    SC_STRING_VIEW_TEST_NO_INLINE void testConstructionAndParsing()
    {
        using namespace SC;

        if (test_section("construction"))
        {
            StringView s("asd");
            SC_TEST_EXPECT(s.sizeInBytes() == 3);
            SC_TEST_EXPECT(s.isNullTerminated());
        }

        if (test_section("comparison"))
        {
            StringView other("asd");
            SC_TEST_EXPECT(other == "asd");
            SC_TEST_EXPECT(other != "das");

            SC_TEST_EXPECT(StringView() == "");
        }

        if (test_section("comparison ignore case ASCII"))
        {
            SC_TEST_EXPECT("Alpha"_a8.equalsIgnoreCaseASCII("alpha"_a8));
            SC_TEST_EXPECT("alpha"_a8.equalsIgnoreCaseASCII("ALPHA"_a8));
            SC_TEST_EXPECT(not "alpha"_a8.equalsIgnoreCaseASCII("alph"_a8));
            SC_TEST_EXPECT(not "alpha"_a8.equalsIgnoreCaseASCII("alpzA"_a8));
            SC_TEST_EXPECT("Stra\xc3\x9f"
                           "e"_u8.equalsIgnoreCaseASCII("stra\xc3\x9f"
                                                        "e"_u8));
            SC_TEST_EXPECT(not "Stra\xc3\x9f"
                               "e"_u8.equalsIgnoreCaseASCII("STRASSE"_a8));
            SC_TEST_EXPECT(StringView().equalsIgnoreCaseASCII(""_a8));
        }

        if (test_section("parseInt32"))
        {
            StringView other;
            int32_t    value;
            SC_TEST_EXPECT(not other.parseInt32(value));
            other = "\0";
            SC_TEST_EXPECT(not other.parseInt32(value));
            other = "+";
            SC_TEST_EXPECT(not other.parseInt32(value));
            other = "-";
            SC_TEST_EXPECT(not other.parseInt32(value));
            other = "+ ";
            SC_TEST_EXPECT(not other.parseInt32(value));
            other = "+1";
            SC_TEST_EXPECT(other.parseInt32(value));
            SC_TEST_EXPECT(value == 1);
            other = "-123";
            SC_TEST_EXPECT(other.parseInt32(value));
            SC_TEST_EXPECT(value == -123);
            other = StringView({"-456___", 4}, false, StringEncoding::Ascii);
            SC_TEST_EXPECT(other.parseInt32(value));
            SC_TEST_EXPECT(value == -456);
            SC_TEST_EXPECT(StringView("0").parseInt32(value) and value == 0);
            SC_TEST_EXPECT(StringView("-0").parseInt32(value) and value == 0);
            SC_TEST_EXPECT(not StringView("").parseInt32(value));
#if SC_COMPILER_MSVC
            SC_TEST_EXPECT(StringView(L"214").parseInt32(value) and value == 214);
            SC_TEST_EXPECT(StringView(L"+214").parseInt32(value) and value == +214);
            SC_TEST_EXPECT(StringView(L"-214").parseInt32(value) and value == -214);
            SC_TEST_EXPECT(not StringView(L"a214").parseInt32(value));
            SC_TEST_EXPECT(not StringView(L"-a14").parseInt32(value));
#else
            SC_TEST_EXPECT(StringView("\x32\x00\x31\x00\x34\x00"_u16).parseInt32(value) and value == 214);
            SC_TEST_EXPECT(StringView("\x2b\x00\x32\x00\x31\x00\x34\x00"_u16).parseInt32(value) and value == +214);
            SC_TEST_EXPECT(StringView("\x2d\x00\x32\x00\x31\x00\x34\x00"_u16).parseInt32(value) and value == -214);
            SC_TEST_EXPECT(not StringView("\x61\x00\x32\x00\x31\x00\x34\x00"_u16).parseInt32(value));
            SC_TEST_EXPECT(not StringView("\x2d\x00\x61\x00\x31\x00\x34\x00"_u16).parseInt32(value));
#endif
            SC_TEST_EXPECT(not StringView("1234567891234567").parseInt32(value)); // Too long for int32
            value = 42;
            SC_TEST_EXPECT(not StringView("1\0"
                                          "2\0"
                                          "3\0"
                                          "4\0"
                                          "5\0"
                                          "6\0"
                                          "7\0"
                                          "8\0"
                                          "9\0"
                                          "0\0"
                                          "1\0"
                                          "2\0"_u16)
                                   .parseInt32(value));
            SC_TEST_EXPECT(value == 42);
        }

        if (test_section("splitOnce"))
        {
            StringView before, after;
            SC_TEST_EXPECT(StringView("key=value=42").splitOnce("=", before, after));
            SC_TEST_EXPECT(before == "key" and after == "value=42");
            SC_TEST_EXPECT(not StringView("abc").splitOnce("", before, after));
            SC_TEST_EXPECT(not StringView("abc").splitOnce("=", before, after));
            SC_TEST_EXPECT(before == "key" and after == "value=42");
            SC_TEST_EXPECT(StringView("::").splitOnce("::", before, after));
            SC_TEST_EXPECT(before.isEmpty() and after.isEmpty());
            SC_TEST_EXPECT(StringView("a\0"
                                      "=\0"
                                      "b\0"_u16)
                               .splitOnce("=", before, after));
            SC_TEST_EXPECT(before == "a" and after == "b");
        }

        if (test_section("parseUInt64"))
        {
            uint64_t value = 0;
            SC_TEST_EXPECT(StringView("18446744073709551615").parseUInt64(value) and value == ~uint64_t(0));
            SC_TEST_EXPECT(StringView("000000000000000000000000000000000000000001").parseUInt64(value) and value == 1);
            SC_TEST_EXPECT(StringView("4\0"
                                      "2\0"_u16)
                               .parseUInt64(value) and
                           value == 42);
            SC_TEST_EXPECT(StringView("123x").sliceStartLength(0, 3).parseUInt64(value) and value == 123);
            SC_TEST_EXPECT(not StringView().parseUInt64(value));
            SC_TEST_EXPECT(not StringView("18446744073709551616").parseUInt64(value));
            SC_TEST_EXPECT(not StringView("-1").parseUInt64(value));
            SC_TEST_EXPECT(not StringView("+1").parseUInt64(value));
            SC_TEST_EXPECT(not StringView(" 1").parseUInt64(value));
            SC_TEST_EXPECT(not StringView("1 ").parseUInt64(value));
            SC_TEST_EXPECT(not StringView("1x").parseUInt64(value));
            SC_TEST_EXPECT(not StringView("1\0x"_u8).parseUInt64(value));
            SC_TEST_EXPECT(value == 123);
        }

        if (test_section("parseDouble"))
        {
            double value = 42;
            SC_TEST_EXPECT(not StringView("12.5x").parseDouble(value));
            SC_TEST_EXPECT(not StringView(" 12").parseDouble(value));
            SC_TEST_EXPECT(not StringView("12 ").parseDouble(value));
            SC_TEST_EXPECT(not StringView("1e").parseDouble(value));
            SC_TEST_EXPECT(not StringView("1e+").parseDouble(value));
            SC_TEST_EXPECT(not StringView("1.2.3").parseDouble(value));
            SC_TEST_EXPECT(not StringView("0x1p2").parseDouble(value));
            SC_TEST_EXPECT(not StringView("nan").parseDouble(value));
            SC_TEST_EXPECT(not StringView("inf").parseDouble(value));
            SC_TEST_EXPECT(not StringView("1\0"_u8).parseDouble(value));
            SC_TEST_EXPECT(not StringView("1\0x"_u8).parseDouble(value));
            SC_TEST_EXPECT(not StringView("1\0x\0"_u16).parseDouble(value));
            SC_TEST_EXPECT(value == 42);
            SC_TEST_EXPECT(StringView("0e-3").parseDouble(value) and value == 0);
            SC_TEST_EXPECT(StringView("1\0.\0"
                                      "5\0e\0"
                                      "2\0"_u16)
                               .parseDouble(value) and
                           value == 150);
            char digits[256];
            for (char& digit : digits)
                digit = '0';
            digits[253] = '1';
            digits[254] = 'x';
            digits[255] = 0;
            SC_TEST_EXPECT(StringView({digits, 254}, false, StringEncoding::Ascii).parseDouble(value) and value == 1);
            SC_TEST_EXPECT(not StringView({digits, 255}, false, StringEncoding::Ascii).parseDouble(value));
            SC_TEST_EXPECT(value == 1);
            digits[254] = '2';
            SC_TEST_EXPECT(StringView({digits, 255}, false, StringEncoding::Ascii).parseDouble(value) and value == 12);
            SC_TEST_EXPECT(StringView({digits, 255}, true, StringEncoding::Ascii).parseDouble(value) and value == 12);
            char longNumber[900];
            for (char& digit : longNumber)
                digit = '0';
            longNumber[0]   = '1';
            longNumber[1]   = '.';
            longNumber[899] = '1';
            SC_TEST_EXPECT(
                StringView({longNumber, sizeof(longNumber)}, false, StringEncoding::Ascii).parseDouble(value) and
                value == 1);
        }

        if (test_section("decimal point is independent of numeric locale"))
        {
#if SC_PLATFORM_OPENBSD
            // OpenBSD uses a period for LC_NUMERIC even in de_DE.UTF-8.
#elif SC_PLATFORM_WINDOWS or SC_PLATFORM_NETBSD
#if SC_PLATFORM_WINDOWS
            const int   previousMode = _configthreadlocale(_ENABLE_PER_THREAD_LOCALE);
            const char* localeName   = "German_Germany.1252";
#else
            // NetBSD lacks uselocale. Restore LC_NUMERIC before reporting any expectations.
            const char* localeName = "de_DE.UTF-8";
#endif
            char        saved[128];
            const char* original   = setlocale(LC_NUMERIC, nullptr);
            const bool  canRestore = original and strlen(original) < sizeof(saved);
            if (canRestore)
                memcpy(saved, original, strlen(original) + 1);
            const bool installed = canRestore and setlocale(LC_NUMERIC, localeName);
#else
            locale_t numeric = newlocale(LC_NUMERIC_MASK, "de_DE.UTF-8", nullptr);
            if (not numeric)
                numeric = newlocale(LC_NUMERIC_MASK, "de_DE.utf8", nullptr);
            locale_t   previous  = numeric ? uselocale(numeric) : nullptr;
            const bool installed = previous != nullptr;
#endif
            // A successful locale lookup does not guarantee a comma radix (e.g. Fil-C with musl).
            // Always exercise the parser, including on hosts without a German locale.
            {
                double value = 0;
                float  small = 0;
#if SC_PLATFORM_APPLE or SC_PLATFORM_WINDOWS or SC_PLATFORM_NETBSD or SC_PLATFORM_FREEBSD or defined(__GLIBC__)
                const bool commaLocale = installed and strcmp(localeconv()->decimal_point, ",") == 0;
#endif
                const bool dot      = StringView("12.5").parseDouble(value) and value == 12.5;
                const bool comma    = StringView("12,5").parseDouble(value);
                const bool exponent = StringView("-.125E+2").parseFloat(small) and small == -12.5f;
#if not SC_PLATFORM_OPENBSD
#if SC_PLATFORM_WINDOWS or SC_PLATFORM_NETBSD
                const bool restored = not installed or setlocale(LC_NUMERIC, saved) != nullptr;
#else
                const bool restored = not installed or uselocale(previous) != nullptr;
#endif
                SC_TEST_EXPECT(restored);
#if SC_PLATFORM_APPLE or SC_PLATFORM_WINDOWS or SC_PLATFORM_NETBSD or SC_PLATFORM_FREEBSD
                SC_TEST_EXPECT(commaLocale);
#elif defined(__GLIBC__)
                SC_TEST_EXPECT(not installed or commaLocale);
#endif
#endif
                SC_TEST_EXPECT(dot);
                SC_TEST_EXPECT(not comma);
                SC_TEST_EXPECT(exponent);
            }
#if SC_PLATFORM_WINDOWS
            _configthreadlocale(previousMode);
#elif not SC_PLATFORM_NETBSD and not SC_PLATFORM_OPENBSD
            if (numeric)
                freelocale(numeric);
#endif
        }

        if (test_section("parseFloat"))
        {
            StringView other;
            float      value;
            SC_TEST_EXPECT(not StringView("1.2x").parseFloat(value));
            SC_TEST_EXPECT(not other.parseFloat(value));
            other = "\0";
            SC_TEST_EXPECT(not other.parseFloat(value));
            other = "+";
            SC_TEST_EXPECT(not other.parseFloat(value));
            other = "-";
            SC_TEST_EXPECT(not other.parseFloat(value));
            other = "+ ";
            SC_TEST_EXPECT(not other.parseFloat(value));
            other = "+1";
            SC_TEST_EXPECT(other.parseFloat(value));
            SC_TEST_EXPECT(value == 1.0f);
            other = "-123";
            SC_TEST_EXPECT(other.parseFloat(value));
            SC_TEST_EXPECT(value == -123.0f);
            other = StringView({"-456___", 4}, false, StringEncoding::Ascii);
            SC_TEST_EXPECT(other.parseFloat(value));
            SC_TEST_EXPECT(value == -456.0f);
            other = StringView({"-456.2___", 6}, false, StringEncoding::Ascii);
            SC_TEST_EXPECT(other.parseFloat(value));
            SC_TEST_EXPECT(StringView(".2").parseFloat(value) and value == 0.2f);
            SC_TEST_EXPECT(StringView("-.2").parseFloat(value) and value == -0.2f);
            SC_TEST_EXPECT(StringView(".0").parseFloat(value) and value == 0.0f);
            SC_TEST_EXPECT(StringView("-.0").parseFloat(value) and value == -0.0f);
            SC_TEST_EXPECT(StringView("0").parseFloat(value) and value == 0.0f);
            SC_TEST_EXPECT(StringView("-0").parseFloat(value) and value == -0.0f);
            SC_TEST_EXPECT(StringView("0.00").parseFloat(value) and value == 0.0f);
            SC_TEST_EXPECT(not StringView("-.").parseFloat(value));
            SC_TEST_EXPECT(not StringView("-..0").parseFloat(value));
            SC_TEST_EXPECT(not StringView("").parseFloat(value));
        }
    }

    SC_STRING_VIEW_TEST_NO_INLINE void testSlicingAndSplitting()
    {
        using namespace SC;

        if (test_section("startsWith/endsWith"))
        {
            StringView test;
            for (int i = 0; i < 2; ++i)
            {
                if (i == 0)
                    test = StringView("\x43\x00\x69\x00\x61\x00\x6f\x00\x5f\x00\x31\x00\x32\x00\x33\x00\x00"_u16);
                if (i == 1)
                    test = "Ciao_123"_a8;
                if (i == 2)
                    test = "Ciao_123"_u8;
                SC_TEST_EXPECT(test.startsWithAnyOf({'C', '_'}));
                SC_TEST_EXPECT(test.endsWithAnyOf({'3', 'z'}));
                SC_TEST_EXPECT(test.startsWith("Ciao"));
                SC_TEST_EXPECT(test.startsWith("Ciao"_u8));
                SC_TEST_EXPECT(test.startsWith("\x43\x00\x69\x00\x61\x00\x6f\x00\x00"_u16));
                SC_TEST_EXPECT(test.endsWith("\x31\x00\x32\x00\x33\x00\x00"_u16));
                SC_TEST_EXPECT(test.endsWith("123"));
                SC_TEST_EXPECT(test.endsWith("123"_u8));
                SC_TEST_EXPECT(not test.startsWithAnyOf({'D', '_'}));
                SC_TEST_EXPECT(not test.endsWithAnyOf({'4', 'z'}));
                SC_TEST_EXPECT(not test.startsWith("Cia_"));
                SC_TEST_EXPECT(not test.endsWith("1_3"));
            }

            StringView test2;
            SC_TEST_EXPECT(not test2.startsWithAnyOf({'a', '_'}));
            SC_TEST_EXPECT(not test2.endsWithAnyOf({'a', 'z'}));
            SC_TEST_EXPECT(test2.startsWith(""));
            SC_TEST_EXPECT(not test2.startsWith("A"));
            SC_TEST_EXPECT(test2.endsWith(""));
            SC_TEST_EXPECT(not test2.endsWith("A"));
        }

        if (test_section("startsWith ignore case ASCII"))
        {
            SC_TEST_EXPECT("windows-gnu-x86_64"_a8.startsWithIgnoreCaseASCII("WINDOWS"_a8));
            SC_TEST_EXPECT("windows-gnu-x86_64"_a8.startsWithIgnoreCaseASCII("win"_a8));
            SC_TEST_EXPECT(not "windows-gnu-x86_64"_a8.startsWithIgnoreCaseASCII("gnu"_a8));
            SC_TEST_EXPECT(not ""_a8.startsWithIgnoreCaseASCII("A"_a8));
            SC_TEST_EXPECT("caf\xc3\xa9-runner"_u8.startsWithIgnoreCaseASCII("CAF\xc3\xa9"_u8));
            SC_TEST_EXPECT(not "caf\xc3\xa9-runner"_u8.startsWithIgnoreCaseASCII("CAF\xc3\x89"_u8));
        }

        if (test_section("view"))
        {
            StringView str = "123_567";
            SC_TEST_EXPECT(str.sliceStartLength(7, 0) == "");
            SC_TEST_EXPECT(str.sliceStartLength(0, 3) == "123");
            SC_TEST_EXPECT(str.sliceStartEnd(0, 3) == "123");
            SC_TEST_EXPECT(str.sliceStartLength(4, 3) == "567");
            SC_TEST_EXPECT(str.sliceStartEnd(4, 7) == "567");
            SC_TEST_EXPECT(str.sliceStart(4) == "567");
            SC_TEST_EXPECT(str.sliceEnd(4) == "123");

            SC_TEST_EXPECT("myTest_\n__"_a8.trimEndAnyOf({'_', '\n'}) == "myTest");
            SC_TEST_EXPECT("myTest"_a8.trimEndAnyOf({'_'}) == "myTest");
            SC_TEST_EXPECT("_\n__myTest"_a8.trimStartAnyOf({'_', '\n'}) == "myTest");
            SC_TEST_EXPECT("_myTest"_a8.trimStartAnyOf({'_'}) == "myTest");

            SC_TEST_EXPECT("  \n_myTest__\n\t"_a8.trimWhiteSpaces() == "_myTest__");
            SC_TEST_EXPECT("\nmyTest \r"_a8.trimWhiteSpaces() == "myTest");
        }
        if (test_section("split"))
        {
            {
                StringViewTokenizer tokenizer("_123__567___");
                int                 numInvocations = 0;
                while (tokenizer.tokenizeNext('_', StringViewTokenizer::SkipEmpty))
                {
                    numInvocations++;
                    if (tokenizer.numSplitsNonEmpty == 1)
                    {
                        SC_TEST_EXPECT(tokenizer.component == "123");
                    }
                    else if (tokenizer.numSplitsNonEmpty == 2)
                    {
                        SC_TEST_EXPECT(tokenizer.component == "567");
                    }
                }
                SC_TEST_EXPECT(numInvocations == 2);
                SC_TEST_EXPECT(tokenizer.numSplitsNonEmpty == 2);
                SC_TEST_EXPECT(tokenizer.numSplitsTotal == 6);
            }
            {
                SC_TEST_EXPECT(StringViewTokenizer("___").countTokens('_').numSplitsNonEmpty == 0);
                SC_TEST_EXPECT(StringViewTokenizer("___").countTokens('_').numSplitsTotal == 3);
            }
            {
                SC_TEST_EXPECT(StringViewTokenizer("").countTokens('_').numSplitsNonEmpty == 0);
                SC_TEST_EXPECT(StringViewTokenizer("").countTokens('_').numSplitsTotal == 0);
            }
            {
                StringViewTokenizer lines("Line1\nLine2\nLine3\n");
                SC_TEST_EXPECT(lines.tokenizeNextLine());
                SC_TEST_EXPECT(lines.component == "Line1");
                SC_TEST_EXPECT(lines.tokenizeNextLine());
                SC_TEST_EXPECT(lines.component == "Line2");
                SC_TEST_EXPECT(lines.tokenizeNextLine());
                SC_TEST_EXPECT(lines.component == "Line3");
                SC_TEST_EXPECT(not lines.tokenizeNextLine());
            }
            constexpr auto keyValue16 =
                "\x4b\x00\x45\x00\x59\x00\x20\x00\x3d\x00\x20\x00\x56\x00\x41\x00\x4c\x00\x55\x00\x45\x00"_u16;
            constexpr auto keyValue8 = "KEY = VALUE"_u8;
            for (int idx = 0; idx < 2; ++idx)
            {
                StringView str(idx == 0 ? keyValue8 : keyValue16);
                StringView split;
                SC_TEST_EXPECT(str.splitAfter(" = ", split));
                SC_TEST_EXPECT(split == "VALUE");
            }
            for (int idx = 0; idx < 2; ++idx)
            {
                StringView str(idx == 0 ? keyValue8 : keyValue16);
                StringView split;
                SC_TEST_EXPECT(str.splitBefore(" = ", split));
                SC_TEST_EXPECT(split == "KEY");
            }
        }
    }

    SC_STRING_VIEW_TEST_NO_INLINE void testPredicates()
    {
        using namespace SC;

        if (test_section("isInteger"))
        {
            SC_TEST_EXPECT("0"_a8.isIntegerNumber());
            SC_TEST_EXPECT(not ""_a8.isIntegerNumber());
            SC_TEST_EXPECT(not "-"_a8.isIntegerNumber());
            SC_TEST_EXPECT(not "."_a8.isIntegerNumber());
            SC_TEST_EXPECT(not "-."_a8.isIntegerNumber());
            SC_TEST_EXPECT("-34"_a8.isIntegerNumber());
            SC_TEST_EXPECT("+12"_a8.isIntegerNumber());
            SC_TEST_EXPECT(not "+12$"_a8.isIntegerNumber());
            SC_TEST_EXPECT(not "$+12"_a8.isIntegerNumber());
            SC_TEST_EXPECT(not "+$12"_a8.isIntegerNumber());
        }
        if (test_section("isFloating"))
        {
            SC_TEST_EXPECT("0"_a8.isFloatingNumber());
            SC_TEST_EXPECT(not ""_a8.isFloatingNumber());
            SC_TEST_EXPECT(not "-"_a8.isFloatingNumber());
            SC_TEST_EXPECT(not "."_a8.isFloatingNumber());
            SC_TEST_EXPECT(not "-."_a8.isFloatingNumber());
            SC_TEST_EXPECT("-34"_a8.isFloatingNumber());
            SC_TEST_EXPECT("+12"_a8.isFloatingNumber());
            SC_TEST_EXPECT(not "+12$"_a8.isFloatingNumber());
            SC_TEST_EXPECT(not "$+12"_a8.isFloatingNumber());
            SC_TEST_EXPECT(not "+$12"_a8.isFloatingNumber());
            SC_TEST_EXPECT("-34."_a8.isFloatingNumber());
            SC_TEST_EXPECT("-34.0"_a8.isFloatingNumber());
            SC_TEST_EXPECT("0.34"_a8.isFloatingNumber());
            SC_TEST_EXPECT(not "-34.0_"_a8.isFloatingNumber());
        }
        if (test_section("contains"))
        {
            StringView asd = "123 456"_a8;
            SC_TEST_EXPECT(asd.containsString("123"));
            SC_TEST_EXPECT(asd.containsString("456"));
            SC_TEST_EXPECT(not asd.containsString("124"));
            SC_TEST_EXPECT(not asd.containsString("4567"));
            size_t overlapPoints = 0;
            SC_TEST_EXPECT(not asd.fullyOverlaps("123___", overlapPoints) and overlapPoints == 3);
        }
        if (test_section("contains ignore case ASCII"))
        {
            SC_TEST_EXPECT("x86_64-w64-windows-gnu"_a8.containsStringIgnoreCaseASCII("WINDOWS"_a8));
            SC_TEST_EXPECT("x86_64-w64-windows-gnu"_a8.containsStringIgnoreCaseASCII("gnu"_a8));
            SC_TEST_EXPECT("x86_64-w64-windows-gnu"_a8.containsStringIgnoreCaseASCII(""_a8));
            SC_TEST_EXPECT(not "x86_64-w64-windows-gnu"_a8.containsStringIgnoreCaseASCII("musl"_a8));
            SC_TEST_EXPECT("caf\xc3\xa9-runner"_u8.containsStringIgnoreCaseASCII("CAF\xc3\xa9"_u8));
            SC_TEST_EXPECT(not "caf\xc3\xa9-runner"_u8.containsStringIgnoreCaseASCII("CAF\xc3\x89"_u8));
        }
    }

    SC_STRING_VIEW_TEST_NO_INLINE void testOrderingAndTermination()
    {
        using namespace SC;

        if (test_section("compare"))
        {
            StringView sv[3] = {
                StringView("3"),
                StringView("1"),
                StringView("2"),
            };
            Algorithms::bubbleSort(sv, sv + 3, [](StringView a, StringView b) { return a < b; });
            SC_TEST_EXPECT(sv[0] == "1");
            SC_TEST_EXPECT(sv[1] == "2");
            SC_TEST_EXPECT(sv[2] == "3");
            Algorithms::bubbleSort(sv, sv + 3, [](StringView a, StringView b)
                                   { return a.compare(b) == StringView::Comparison::Bigger; });
            SC_TEST_EXPECT(sv[0] == "3");
            SC_TEST_EXPECT(sv[1] == "2");
            SC_TEST_EXPECT(sv[2] == "1");
        }
        if (test_section("compare UTF"))
        {
            // àèìòù (1 UTF16-LE sequence, 2 UTF8 sequence)
            SC_TEST_EXPECT("\xc3\xa0\xc3\xa8\xc3\xac\xc3\xb2\xc3\xb9"_u8.compare(
                               "\xe0\x0\xe8\x0\xec\x0\xf2\x0\xf9\x0"_u16) == StringView::Comparison::Equals);

            // 日本語語語 (1 UTF16-LE sequence, 3 UTF8 sequence)
            StringView stringUtf8  = StringView("\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e\xe8\xaa\x9e\xe8\xaa\x9e"_u8);
            StringView stringUtf16 = StringView("\xE5\x65\x2C\x67\x9E\x8a\x9E\x8a\x9E\x8a\x00"_u16); // LE

            SC_TEST_EXPECT(stringUtf8.compare(stringUtf16) == StringView::Comparison::Equals);
            SC_TEST_EXPECT(stringUtf16.compare(stringUtf8) == StringView::Comparison::Equals);
            SC_TEST_EXPECT(stringUtf8 == stringUtf16);
            SC_TEST_EXPECT(stringUtf16 == stringUtf8);
            // U+24B62 (2 UTF16-LE sequence, 4 UTF8 sequence)
            SC_TEST_EXPECT("\xf0\xa4\xad\xa2"_u8.compare("\x52\xD8\x62\xDF\x00"_u16) == StringView::Comparison::Equals);
            StringView aASCII = "A"_a8;
            StringView bUTF8  = "B"_u8;
            StringView aUTF8  = "A"_u8;
            StringView cUTF16 = "C\0\0"_u16;
            StringView aUTF16 = "A\0\0"_u16;
            SC_TEST_EXPECT(aASCII.compare(bUTF8) == StringView::Comparison::Smaller);
            SC_TEST_EXPECT(bUTF8.compare(aASCII) == StringView::Comparison::Bigger);
            SC_TEST_EXPECT(bUTF8.compare(cUTF16) == StringView::Comparison::Smaller);
            SC_TEST_EXPECT(cUTF16.compare(bUTF8) == StringView::Comparison::Bigger);
            SC_TEST_EXPECT(cUTF16.compare(aASCII) == StringView::Comparison::Bigger);
            SC_TEST_EXPECT(aASCII.compare(cUTF16) == StringView::Comparison::Smaller);
            SC_TEST_EXPECT(aASCII.compare(aUTF8) == StringView::Comparison::Equals);
            SC_TEST_EXPECT(aUTF8.compare(aASCII) == StringView::Comparison::Equals);
            SC_TEST_EXPECT(aASCII.compare(aUTF16) == StringView::Comparison::Equals);
            SC_TEST_EXPECT(aUTF16.compare(aASCII) == StringView::Comparison::Equals);
            SC_TEST_EXPECT(aUTF8.compare(aUTF16) == StringView::Comparison::Equals);
            SC_TEST_EXPECT(aUTF16.compare(aUTF8) == StringView::Comparison::Equals);
        }
        if (test_section("wildcard"))
        {
            SC_TEST_EXPECT(StringAlgorithms::matchWildcard("", ""));
            SC_TEST_EXPECT(StringAlgorithms::matchWildcard("1?3", "123"));
            SC_TEST_EXPECT(StringAlgorithms::matchWildcard("1*3", "12223"));
            SC_TEST_EXPECT(StringAlgorithms::matchWildcard("*2", "12"));
            SC_TEST_EXPECT(not StringAlgorithms::matchWildcard("*1", "12"));
            SC_TEST_EXPECT(not StringAlgorithms::matchWildcard("*1", "112"));
            SC_TEST_EXPECT(not StringAlgorithms::matchWildcard("**1", "112"));
            SC_TEST_EXPECT(not StringAlgorithms::matchWildcard("*?1", "112"));
            SC_TEST_EXPECT(StringAlgorithms::matchWildcard("1*", "12123"));
            SC_TEST_EXPECT(StringAlgorithms::matchWildcard("*/myString", "myString/myString/myString"));
            SC_TEST_EXPECT(StringAlgorithms::matchWildcard("**/myString", "myString/myString/myString"));
            SC_TEST_EXPECT(not StringAlgorithms::matchWildcard("*/String", "myString/myString/myString"));
            SC_TEST_EXPECT(StringAlgorithms::matchWildcard("*/Directory/File.cpp", "/Root/Directory/File.cpp"));
        }
        if (test_section("fromNullTerminated"))
        {
            StringView s1 = StringView::fromNullTerminated("ASD", StringEncoding::Ascii);
            SC_TEST_EXPECT(s1.getEncoding() == StringEncoding::Ascii);
            SC_TEST_EXPECT(s1.isNullTerminated());
            SC_TEST_EXPECT(s1 == "ASD");
            StringView s2 = StringView::fromNullTerminated("", StringEncoding::Ascii);
            SC_TEST_EXPECT(s2.getEncoding() == StringEncoding::Ascii);
            SC_TEST_EXPECT(s2.isNullTerminated());
            SC_TEST_EXPECT(s2 == "");
            SC_TEST_EXPECT(s2.isEmpty());
            const char* nullstr = nullptr;
            StringView  s3      = StringView::fromNullTerminated(nullstr, StringEncoding::Ascii);
            SC_TEST_EXPECT(s3.getEncoding() == StringEncoding::Ascii);
            SC_TEST_EXPECT(not s3.isNullTerminated());
            SC_TEST_EXPECT(s3 == "");
            SC_TEST_EXPECT(s3.isEmpty());
        }
    }
};

namespace SC
{
void runStringViewTest(SC::TestReport& report) { StringViewTest test(report); }
} // namespace SC
