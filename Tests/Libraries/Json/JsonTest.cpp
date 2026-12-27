// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Includes/SaneCppJson.h"
#include "Libraries/Common/PlatformMacrosInstructionSet.h"
#include "Libraries/Testing/Testing.h"
#if SC_PLATFORM_NETBSD && SC_PLATFORM_ARM64
#include <fenv.h>
#endif
#include <string.h>
#if defined(SC_JSON_TEST_SUITE_ROOT)
#include "JsonTestSuite/JsonTestSuite.h"
#endif

namespace SC
{
struct JsonTest;

ResultJson snippetForJsonReadDocument()
{
    // clang-format off
//! [jsonReadDocumentSnippet]
const char source[] = "{\"name\":\"Ada\",\"items\":[1,2,3],\"enabled\":true,\"name\":\"Lovelace\"}";

JsonToken       tokens[16];
JsonParserStack stack[8];
JsonDocument    document;
SC_TRY(JsonDocument::parse(source, tokens, stack, document));

JsonToken root;
if (not document.getRoot(root) or root.type != JsonToken::Object)
    return ResultJson(ResultJson::InvalidValue);

JsonToken name;
if (not document.find(root, "name", name) or document.rawString(name) != "Ada")
    return ResultJson(ResultJson::InvalidValue);

JsonToken items;
JsonToken second;
if (not document.find(root, "items", items) or not document.childAt(items, 1, second))
    return ResultJson(ResultJson::InvalidValue);

int64_t value = 0;
SC_TRY(document.asInt64(second, value));
//! [jsonReadDocumentSnippet]
    // clang-format on
    return value == 2 ? ResultJson(true) : ResultJson(ResultJson::InvalidValue);
}

ResultJson snippetForJsonIncrementalParser()
{
    // clang-format off
//! [jsonIncrementalParserSnippet]
JsonToken       tokens[64];
JsonParserStack stack[16];
JsonParser      parser;
SC_TRY(parser.init(tokens, stack));

StringSpan source1 = "{\"a\"";
SC_TRY(parser.process(source1));

StringSpan source2 = "{\"a\":1}";
SC_TRY(parser.process(source2));
SC_TRY(parser.finalize(source2));

JsonDocument document;
SC_TRY(parser.getDocument(document));
int64_t value = 0;
SC_TRY(document.asInt64("a", value));
//! [jsonIncrementalParserSnippet]
    // clang-format on
    return value == 1 ? ResultJson(true) : ResultJson(ResultJson::InvalidValue);
}

ResultJson snippetForJsonWriterObject()
{
    // clang-format off
//! [jsonWriterObjectSnippet]
char            output[128];
JsonWriterStack stack[8];
JsonWriter      writer;
SC_TRY(writer.init(output, stack));

SC_TRY(writer.beginObject());
SC_TRY(writer.key("name"));
SC_TRY(writer.string("Ada"));
SC_TRY(writer.key("enabled"));
SC_TRY(writer.boolean(true));
SC_TRY(writer.endObject());
//! [jsonWriterObjectSnippet]
    // clang-format on
    return writer.written() == "{\"name\":\"Ada\",\"enabled\":true}" ? ResultJson(true)
                                                                     : ResultJson(ResultJson::InvalidValue);
}

ResultJson snippetForJsonWriterRetry()
{
    // clang-format off
//! [jsonWriterRetrySnippet]
char            smallOutput[7];
char            largeOutput[64];
JsonWriterStack stack[4];
JsonWriter      writer;
SC_TRY(writer.init(smallOutput, stack));
SC_TRY(writer.beginArray());

ResultJson first = writer.string("first");
if (first.error != ResultJson::OutOfOutputStorage)
    return ResultJson(ResultJson::InvalidValue);

SC_TRY(writer.moveOutput(largeOutput));
SC_TRY(writer.string("first"));
SC_TRY(writer.uint64(2));
SC_TRY(writer.boolean(false));
SC_TRY(writer.endArray());
//! [jsonWriterRetrySnippet]
    // clang-format on
    return writer.written() == "[\"first\",2,false]" ? ResultJson(true) : ResultJson(ResultJson::InvalidValue);
}

ResultJson snippetForJsonParserCapacity()
{
    // clang-format off
//! [jsonParserCapacitySnippet]
JsonToken       oneToken[1];
JsonParserStack stack[8];
JsonDocument    document;
ResultJson      tokenResult = JsonDocument::parse("[1]", oneToken, stack, document);
if (tokenResult.error != ResultJson::OutOfTokenStorage)
    return ResultJson(ResultJson::InvalidValue);

JsonToken       tokens[8];
JsonParserStack oneStack[1];
ResultJson      depthResult = JsonDocument::parse("[[]]", tokens, oneStack, document);
//! [jsonParserCapacitySnippet]
    // clang-format on
    return tokenResult.requiredTokens == 2 and depthResult.error == ResultJson::OutOfNestingStorage and
                   depthResult.maxDepthUsed == 1 and depthResult.requiredDepth == 2
               ? ResultJson(true)
               : ResultJson(ResultJson::InvalidValue);
}
} // namespace SC

struct SC::JsonTest : public SC::TestCase
{
    struct Fixture
    {
        JsonToken       tokens[128];
        JsonParserStack stack[32];
        JsonDocument    document;

        ResultJson parse(StringSpan source) { return JsonDocument::parse(source, tokens, stack, document); }
    };

    static bool parseOk(StringSpan source)
    {
        Fixture fixture;
        return fixture.parse(source);
    }

    static ResultJson parseError(StringSpan source)
    {
        Fixture fixture;
        return fixture.parse(source);
    }

    static bool sameTokens(Span<const JsonToken> first, Span<const JsonToken> second)
    {
        if (first.sizeInElements() != second.sizeInElements())
            return false;
        for (size_t index = 0; index < first.sizeInElements(); ++index)
        {
            const JsonToken& lhs = first[index];
            const JsonToken& rhs = second[index];
            if (lhs.type != rhs.type or lhs.flags != rhs.flags or lhs.reserved != rhs.reserved or
                lhs.sourceStart != rhs.sourceStart or lhs.sourceSize != rhs.sourceSize or
                lhs.keyStart != rhs.keyStart or lhs.keySize != rhs.keySize or lhs.firstChild != rhs.firstChild or
                lhs.numChildren != rhs.numChildren or lhs.subtreeSize != rhs.subtreeSize)
                return false;
        }
        return true;
    }

    JsonTest(SC::TestReport& report) : TestCase(report, "JsonTest")
    {
        if (test_section("parse roots"))
        {
            SC_TEST_EXPECT(parseOk("null"));
            SC_TEST_EXPECT(parseOk("true"));
            SC_TEST_EXPECT(parseOk("false"));
            SC_TEST_EXPECT(parseOk("123"));
            SC_TEST_EXPECT(parseOk("\"hello\""));
            SC_TEST_EXPECT(parseOk("[]"));
            SC_TEST_EXPECT(parseOk("{}"));
            SC_TEST_EXPECT(parseOk(" \t\r\n{\"a\":1} \n"));
            SC_TEST_EXPECT(parseError("").error == ResultJson::UnexpectedEnd);
            SC_TEST_EXPECT(parseError("{} {}").error == ResultJson::TrailingCharacters);
        }

#if defined(SC_JSON_TEST_SUITE_ROOT)
        JsonTestSuite::run(*this);
#endif

        if (test_section("object array traversal"))
        {
            SC_TEST_EXPECT(snippetForJsonReadDocument());

            const char source[] = "{\"name\":\"Ada\",\"items\":[1,2,3],\"enabled\":true,\"name\":\"Lovelace\"}";

            JsonToken       tokens[16];
            JsonParserStack stack[8];
            JsonDocument    document;
            SC_TEST_EXPECT(JsonDocument::parse(source, tokens, stack, document));

            JsonToken root;
            SC_TEST_EXPECT(document.getRoot(root));
            SC_TEST_EXPECT(root.type == JsonToken::Object);
            SC_TEST_EXPECT(root.numChildren == 4);

            JsonToken name;
            SC_TEST_EXPECT(document.find(root, "name", name));
            SC_TEST_EXPECT(document.rawString(name) == "Ada");

            JsonToken items;
            SC_TEST_EXPECT(document.find(root, "items", items));
            JsonToken second;
            SC_TEST_EXPECT(document.childAt(items, 1, second));
            int64_t value = 0;
            SC_TEST_EXPECT(document.asInt64(second, value));
            SC_TEST_EXPECT(value == 2);

            JsonChildIterator iterator;
            SC_TEST_EXPECT(document.iterate(root, iterator));
            JsonToken child;
            size_t    count = 0;
            while (iterator.next(child))
            {
                SC_TEST_EXPECT(child.hasKey());
                count += 1;
            }
            SC_TEST_EXPECT(count == 4);
        }

        if (test_section("numbers"))
        {
            Fixture fixture;
            SC_TEST_EXPECT(fixture.parse("{\"i\":-12,\"u\":42,\"f\":1.25,\"e\":1e3,\"mz\":-0}"));

            int64_t i = 0;
            SC_TEST_EXPECT(fixture.document.asInt64("i", i));
            SC_TEST_EXPECT(i == -12);

            uint64_t u = 0;
            SC_TEST_EXPECT(fixture.document.asUInt64("u", u));
            SC_TEST_EXPECT(u == 42);

            SC_TEST_EXPECT(not fixture.document.asInt64("f", i));
            SC_TEST_EXPECT(not fixture.document.asInt64("e", i));
            SC_TEST_EXPECT(not fixture.document.asUInt64("mz", u));

            SC_TEST_EXPECT(parseError("01").error == ResultJson::InvalidNumber);
            SC_TEST_EXPECT(parseError("1.").error == ResultJson::UnexpectedEnd);
            SC_TEST_EXPECT(parseError("1e").error == ResultJson::UnexpectedEnd);

            double d = 0.0;
            SC_TEST_EXPECT(fixture.document.asDouble("i", d));
            SC_TEST_EXPECT(d == -12.0);
            SC_TEST_EXPECT(fixture.document.asDouble("f", d));
            SC_TEST_EXPECT(d == 1.25);
            SC_TEST_EXPECT(fixture.document.asDouble("e", d));
            SC_TEST_EXPECT(d == 1000.0);
            SC_TEST_EXPECT(fixture.document.asDouble("mz", d));
            SC_TEST_EXPECT(d == 0.0);
            Fixture underflow;
            SC_TEST_EXPECT(underflow.parse("1e-400"));
            JsonToken root;
            SC_TEST_EXPECT(underflow.document.getRoot(root));
            SC_TEST_EXPECT(underflow.document.asDouble(root, d));
            SC_TEST_EXPECT(d == 0.0);

            Fixture overflow;
            SC_TEST_EXPECT(overflow.parse("1e309"));
            SC_TEST_EXPECT(overflow.document.getRoot(root));
            SC_TEST_EXPECT(overflow.document.asDouble(root, d).error == ResultJson::NumberOverflow);

            Fixture maximum;
            SC_TEST_EXPECT(maximum.parse("1.7976931348623157e308"));
            SC_TEST_EXPECT(maximum.document.getRoot(root));
            SC_TEST_EXPECT(maximum.document.asDouble(root, d));
            SC_TEST_EXPECT(d == 1.7976931348623157e308);

            Fixture nearMaximum;
            SC_TEST_EXPECT(nearMaximum.parse("1.79769313486231505e308"));
            SC_TEST_EXPECT(nearMaximum.document.getRoot(root));
            SC_TEST_EXPECT(nearMaximum.document.asDouble(root, d));
            SC_TEST_EXPECT(d == 1.79769313486231505e308);

            Fixture aboveMaximum;
            SC_TEST_EXPECT(aboveMaximum.parse("1.7976931348623158e308"));
            SC_TEST_EXPECT(aboveMaximum.document.getRoot(root));
            SC_TEST_EXPECT(aboveMaximum.document.asDouble(root, d).error == ResultJson::NumberOverflow);

            Fixture rounding;
            SC_TEST_EXPECT(
                rounding.parse("[1.0000000000000001111,1.00000000000000011102230246251565404236316680908203125,"
                               "1.00000000000000011102230246251565404236316680908203124,"
                               "-1.00000000000000011102230246251565404236316680908203125000001]"));
            SC_TEST_EXPECT(rounding.document.asDouble("[0]", d));
            SC_TEST_EXPECT(d == 1.0000000000000002);
            SC_TEST_EXPECT(rounding.document.asDouble("[1]", d));
            SC_TEST_EXPECT(d == 1.0);
            SC_TEST_EXPECT(rounding.document.asDouble("[2]", d));
            SC_TEST_EXPECT(d == 1.0);
            SC_TEST_EXPECT(rounding.document.asDouble("[3]", d));
            SC_TEST_EXPECT(d == -1.0000000000000002);

            const char midpoint[] = "1.00000000000000011102230246251565404236316680908203125";
            char       longNumber[900];
            for (size_t index = 0; index < sizeof(longNumber); ++index)
                longNumber[index] = index < sizeof(midpoint) - 1 ? midpoint[index] : '0';
            SC_TEST_EXPECT(rounding.parse({{longNumber, sizeof(longNumber)}, false, StringEncoding::Ascii}));
            SC_TEST_EXPECT(rounding.document.getRoot(root));
            SC_TEST_EXPECT(rounding.document.asDouble(root, d));
            SC_TEST_EXPECT(d == 1.0);
            longNumber[sizeof(longNumber) - 1] = '1';
            SC_TEST_EXPECT(rounding.parse({{longNumber, sizeof(longNumber)}, false, StringEncoding::Ascii}));
            SC_TEST_EXPECT(rounding.document.getRoot(root));
            SC_TEST_EXPECT(rounding.document.asDouble(root, d));
            SC_TEST_EXPECT(d == 1.0000000000000002);
            for (size_t index = 2; index < sizeof(midpoint) - 1; ++index)
                longNumber[index] = '0';
            SC_TEST_EXPECT(rounding.parse({{longNumber, sizeof(longNumber)}, false, StringEncoding::Ascii}));
            SC_TEST_EXPECT(rounding.document.getRoot(root));
            SC_TEST_EXPECT(rounding.document.asDouble(root, d));
            SC_TEST_EXPECT(d == 1.0);
        }

        if (test_section("malformed syntax"))
        {
            SC_TEST_EXPECT(not parseOk("{\"a\" 1}"));
            SC_TEST_EXPECT(not parseOk("{\"a\":}"));
            SC_TEST_EXPECT(not parseOk("{\"a\":1 \"b\":2}"));
            SC_TEST_EXPECT(not parseOk("{\"a\":1,}"));
            SC_TEST_EXPECT(not parseOk("[1,]"));
            SC_TEST_EXPECT(not parseOk("]"));
            SC_TEST_EXPECT(not parseOk("[}"));

            const char multiline[] = "{\n  \"a\": 1,\n  \"b\": ]\n}";
            ResultJson error       = parseError(multiline);
            size_t     line        = 0;
            size_t     column      = 0;
            SC_TEST_EXPECT(error.error == ResultJson::UnexpectedToken);
            SC_TEST_EXPECT(error.sourceLocation(multiline, line, column));
            SC_TEST_EXPECT(line == 3);
            SC_TEST_EXPECT(column == 8);
        }

        if (test_section("strings and escapes"))
        {
            Fixture fixture;
            SC_TEST_EXPECT(fixture.parse("{\"a\\n\":\"line\\nvalue\",\"empty\":\"\",\"unicode\":\"\\u0041\"}"));

            JsonToken value;
            SC_TEST_EXPECT(fixture.document.findPath("a\n", value));
            SC_TEST_EXPECT(value.stringHasEscapes());

            char       buffer[64];
            StringSpan unescaped;
            SC_TEST_EXPECT(fixture.document.unescapeString(value, buffer, unescaped));
            SC_TEST_EXPECT(unescaped == "line\nvalue");

            StringSpan raw;
            SC_TEST_EXPECT(fixture.document.rawString("unicode", raw));
            SC_TEST_EXPECT(raw == "\\u0041");

            SC_TEST_EXPECT(parseError("\"\\x\"").error == ResultJson::InvalidStringEscape);
            SC_TEST_EXPECT(parseError("\"").error == ResultJson::UnexpectedEnd);
            SC_TEST_EXPECT(parseError("\"\n\"").error == ResultJson::InvalidString);

            const char bom[] = {static_cast<char>(0xef), static_cast<char>(0xbb), static_cast<char>(0xbf), '{', '}'};
            SC_TEST_EXPECT(parseOk(StringSpan({bom, sizeof(bom)}, false, StringEncoding::Utf8)));

            Fixture unicode;
            SC_TEST_EXPECT(unicode.parse("\"\\uD834\\uDD1E\""));
            JsonToken root;
            SC_TEST_EXPECT(unicode.document.getRoot(root));
            char       utf8Buffer[8];
            StringSpan decoded;
            SC_TEST_EXPECT(unicode.document.unescapeString(root, utf8Buffer, decoded));
            const char gClef[] = {static_cast<char>(0xf0), static_cast<char>(0x9d), static_cast<char>(0x84),
                                  static_cast<char>(0x9e)};
            SC_TEST_EXPECT(decoded == StringSpan({gClef, sizeof(gClef)}, false, StringEncoding::Utf8));

            SC_TEST_EXPECT(parseError("\"\\uDD1E\"").error == ResultJson::InvalidStringEscape);
            SC_TEST_EXPECT(not parseOk("\"\\uD834\""));

            const char invalidUtf8[] = {'"', static_cast<char>(0xc0), static_cast<char>(0x80), '"'};
            SC_TEST_EXPECT(
                parseError(StringSpan({invalidUtf8, sizeof(invalidUtf8)}, false, StringEncoding::Utf8)).error ==
                ResultJson::InvalidUtf8);

            char tiny[4];
            SC_TEST_EXPECT(fixture.document.unescapeString(value, tiny, unescaped).error ==
                           ResultJson::OutOfOutputStorage);
        }

        if (test_section("path lookup"))
        {
            Fixture fixture;
            SC_TEST_EXPECT(fixture.parse("{\"myObject\":{\"subField\":{\"value\":9},\"values\":[4,5,6]},\"users\":[{"
                                         "\"name\":\"A\"},{\"name\":\"B\"}],\"matrix\":[[1,2],[3,4]],\"numbers\":["
                                         "1.25,2.5e2],\"special\":{\"a.b\":7,\"x[y]\":8,\"quote\\\"key\":9,"
                                         "\"\\u0064ot.key\":10}}"));

            int64_t value = 0;
            SC_TEST_EXPECT(fixture.document.asInt64("myObject.subField.value", value));
            SC_TEST_EXPECT(value == 9);

            int idx = 2;
            SC_TEST_EXPECT(fixture.document.asInt64("myObject.values[{0}]", value, idx));
            SC_TEST_EXPECT(value == 6);

            StringSpan name;
            int        user = 1;
            SC_TEST_EXPECT(fixture.document.rawString("users[{0}].name", name, user));
            SC_TEST_EXPECT(name == "B");

            JsonToken::Type type = JsonToken::Invalid;
            SC_TEST_EXPECT(fixture.document.typeOf("users[0]", type));
            SC_TEST_EXPECT(type == JsonToken::Object);

            JsonToken foundName;
            SC_TEST_EXPECT(fixture.document.findPath("users[0].name", foundName));
            SC_TEST_EXPECT(not fixture.document.asInt64("users[0].name", value));
            SC_TEST_EXPECT(fixture.document.asInt64("missing.value", value).error == ResultJson::PathNotFound);
            SC_TEST_EXPECT(fixture.document.asInt64("users[{0}].name", value, -1).error ==
                           ResultJson::InvalidPathIndex);
            SC_TEST_EXPECT(fixture.document.asInt64("users[{1}].name", value, 0).error == ResultJson::InvalidPathIndex);
            SC_TEST_EXPECT(fixture.document.asInt64("users.{0}.name", value, 0).error == ResultJson::InvalidPath);

            SC_TEST_EXPECT(fixture.document.asInt64("matrix[1][0]", value));
            SC_TEST_EXPECT(value == 3);

            SC_TEST_EXPECT(fixture.document.asInt64("special[\"a.b\"]", value));
            SC_TEST_EXPECT(value == 7);
            SC_TEST_EXPECT(fixture.document.asInt64("[\"special\"][\"x[y]\"]", value));
            SC_TEST_EXPECT(value == 8);
            SC_TEST_EXPECT(fixture.document.asInt64("special[\"quote\\\"key\"]", value));
            SC_TEST_EXPECT(value == 9);
            SC_TEST_EXPECT(fixture.document.asInt64("special[\"\\u0064ot.key\"]", value));
            SC_TEST_EXPECT(value == 10);

            double number = 0.0;
            int    index  = 1;
            SC_TEST_EXPECT(fixture.document.asDouble("numbers[{0}]", number, index));
            SC_TEST_EXPECT(number == 250.0);

            SC_TEST_EXPECT(fixture.document.findPath("users[0].", foundName).error == ResultJson::InvalidPath);
            SC_TEST_EXPECT(fixture.document.findPath("users..name", foundName).error == ResultJson::InvalidPath);
            SC_TEST_EXPECT(fixture.document.findPath("users[0", foundName).error == ResultJson::InvalidPath);
            SC_TEST_EXPECT(fixture.document.findPath("users[]", foundName).error == ResultJson::InvalidPathIndex);
            SC_TEST_EXPECT(fixture.document.findPath("users[-1]", foundName).error == ResultJson::InvalidPathIndex);
            SC_TEST_EXPECT(fixture.document.findPath("users[{0}]", foundName).error == ResultJson::InvalidPathIndex);
            SC_TEST_EXPECT(fixture.document.findPath("special[\"a.b]", foundName).error == ResultJson::InvalidPath);
            SC_TEST_EXPECT(fixture.document.findPath("special[\"bad\\q\"]", foundName).error ==
                           ResultJson::InvalidPath);
        }

        if (test_section("wide object lookup"))
        {
            static char      source[65536];
            static JsonToken wideTokens[4104];
            JsonWriterStack  writerStack[4];
            JsonWriter       writer;
            SC_TEST_EXPECT(writer.init(source, writerStack));
            SC_TEST_EXPECT(writer.beginObject());
            for (size_t index = 0; index < 4096; ++index)
            {
                SC_TEST_EXPECT(writer.key("a"));
                SC_TEST_EXPECT(writer.uint64(index));
            }
            SC_TEST_EXPECT(writer.key("nested"));
            SC_TEST_EXPECT(writer.beginArray());
            SC_TEST_EXPECT(writer.beginObject());
            SC_TEST_EXPECT(writer.key("late.key"));
            SC_TEST_EXPECT(writer.nullValue());
            SC_TEST_EXPECT(writer.endObject());
            SC_TEST_EXPECT(writer.endArray());
            SC_TEST_EXPECT(writer.key("late.key"));
            SC_TEST_EXPECT(writer.uint64(42));
            SC_TEST_EXPECT(writer.key("late.key"));
            SC_TEST_EXPECT(writer.uint64(43));
            SC_TEST_EXPECT(writer.endObject());
            JsonParserStack stack[4];
            JsonDocument    document;
            SC_TEST_EXPECT(JsonDocument::parse(writer.written(), wideTokens, stack, document));
            JsonToken value;
            SC_TEST_EXPECT(not document.find(wideTokens[0], "missing", value));
            SC_TEST_EXPECT(document.findPath("[\"missing\"]", value).error == ResultJson::PathNotFound);
            SC_TEST_EXPECT(document.find(wideTokens[0], "late.key", value));
            SC_TEST_EXPECT(document.rawNumber(value) == "42");
            SC_TEST_EXPECT(document.findPath("[\"late\\u002ekey\"]", value));
            SC_TEST_EXPECT(document.rawNumber(value) == "42");
            SC_TEST_EXPECT(document.findPath("nested[0][\"late.key\"]", value));
            SC_TEST_EXPECT(document.isNull(value));
        }

        if (test_section("streaming"))
        {
            SC_TEST_EXPECT(snippetForJsonIncrementalParser());

            JsonToken       tokens[64];
            JsonParserStack stack[16];
            JsonParser      parser;
            SC_TEST_EXPECT(parser.init(tokens, stack));

            char source1[] = "{\"a\"";
            SC_TEST_EXPECT(parser.process(StringSpan({source1, sizeof(source1) - 1}, false, StringEncoding::Utf8)));
            SC_TEST_EXPECT(not parser.isFinished());

            char source2[] = "{\"a\":1}";
            SC_TEST_EXPECT(parser.process(StringSpan({source2, sizeof(source2) - 1}, false, StringEncoding::Utf8)));
            SC_TEST_EXPECT(parser.isFinished());
            SC_TEST_EXPECT(parser.finalize(StringSpan({source2, sizeof(source2) - 1}, false, StringEncoding::Utf8)));

            JsonDocument document;
            SC_TEST_EXPECT(parser.getDocument(document));
            int64_t value = 0;
            SC_TEST_EXPECT(document.asInt64("a", value));
            SC_TEST_EXPECT(value == 1);

            char smaller[] = "{}";
            SC_TEST_EXPECT(
                parser.process(StringSpan({smaller, sizeof(smaller) - 1}, false, StringEncoding::Utf8)).error ==
                ResultJson::SourceShrank);

            JsonParser incomplete;
            SC_TEST_EXPECT(incomplete.init(tokens, stack));
            SC_TEST_EXPECT(incomplete.finalize("{\"a\":").error == ResultJson::UnexpectedEnd);

            JsonParser trailing;
            SC_TEST_EXPECT(trailing.init(tokens, stack));
            SC_TEST_EXPECT(trailing.process("{}x").error == ResultJson::TrailingCharacters);

            const char streamed[] = "{\"text\":\"a\\uD834\\uDD1E\",\"array\":[1,true,null,{\"n\":-12.5e2}]}";
            JsonParser oneByte;
            SC_TEST_EXPECT(oneByte.init(tokens, stack));
            for (size_t idx = 1; idx < sizeof(streamed); ++idx)
            {
                SC_TEST_EXPECT(oneByte.process(StringSpan({streamed, idx}, false, StringEncoding::Utf8)));
            }
            SC_TEST_EXPECT(oneByte.isFinished());
            SC_TEST_EXPECT(oneByte.finalize(StringSpan({streamed, sizeof(streamed) - 1}, false, StringEncoding::Utf8)));

            JsonDocument streamedDocument;
            SC_TEST_EXPECT(oneByte.getDocument(streamedDocument));
            double streamedNumber = 0.0;
            SC_TEST_EXPECT(streamedDocument.asDouble("array[3].n", streamedNumber));
            SC_TEST_EXPECT(streamedNumber == -1250.0);

            const char scalarPrefix[] = "12";
            JsonParser scalar;
            SC_TEST_EXPECT(scalar.init(tokens, stack));
            SC_TEST_EXPECT(
                scalar.process(StringSpan({scalarPrefix, sizeof(scalarPrefix) - 1}, false, StringEncoding::Utf8)));
            SC_TEST_EXPECT(not scalar.isFinished());
            SC_TEST_EXPECT(
                scalar.finalize(StringSpan({scalarPrefix, sizeof(scalarPrefix) - 1}, false, StringEncoding::Utf8)));
            SC_TEST_EXPECT(scalar.isFinished());
        }

        if (test_section("parser lifecycle and truncated retry"))
        {
            JsonDocument document;
            JsonParser   uninitialized;
            SC_TEST_EXPECT(uninitialized.process("{}").error == ResultJson::InvalidParserState);
            SC_TEST_EXPECT(uninitialized.finalize("{}").error == ResultJson::InvalidParserState);
            SC_TEST_EXPECT(uninitialized.getDocument(document).error == ResultJson::InvalidParserState);

            JsonToken       tokens[64];
            JsonParserStack stack[16];
            JsonParser      invalidStorage;
            SC_TEST_EXPECT(invalidStorage.init({}, stack).error == ResultJson::InvalidParserState);
            SC_TEST_EXPECT(invalidStorage.init(tokens, {}).error == ResultJson::InvalidParserState);

            const char       source[] = "{\"text\":\"line\\nvalue\",\"array\":[1,true,null,{\"n\":-12.5e2}]}";
            const StringSpan fullSource({source, sizeof(source) - 1}, false, StringEncoding::Utf8);
            JsonToken        referenceTokens[64];
            JsonParserStack  referenceStack[16];
            JsonDocument     reference;
            ResultJson referenceResult = JsonDocument::parse(fullSource, referenceTokens, referenceStack, reference);
            SC_TEST_EXPECT(referenceResult);
            SC_TEST_EXPECT(referenceResult.tokensUsed == 8);
            SC_TEST_EXPECT(referenceResult.maxDepthUsed == 4);

            for (size_t prefixSize = 0; prefixSize < sizeof(source) - 1; ++prefixSize)
            {
                JsonToken       retryTokens[64];
                JsonParserStack retryStack[16];
                JsonParser      retry;
                SC_TEST_EXPECT(retry.init(retryTokens, retryStack));

                const StringSpan prefix({source, prefixSize}, false, StringEncoding::Utf8);
                SC_TEST_EXPECT(retry.finalize(prefix).error == ResultJson::UnexpectedEnd);
                SC_TEST_EXPECT(not retry.isFinished());
                SC_TEST_EXPECT(retry.getDocument(document).error == ResultJson::InvalidParserState);

                SC_TEST_EXPECT(retry.finalize(fullSource));
                SC_TEST_EXPECT(retry.isFinished());
                SC_TEST_EXPECT(retry.getDocument(document));
                SC_TEST_EXPECT(sameTokens(reference.tokens(), document.tokens()));
            }

            JsonParser finalized;
            SC_TEST_EXPECT(finalized.init(tokens, stack));
            SC_TEST_EXPECT(finalized.process(fullSource));
            SC_TEST_EXPECT(finalized.isFinished());
            SC_TEST_EXPECT(finalized.getDocument(document).error == ResultJson::InvalidParserState);
            ResultJson finalizedResult = finalized.finalize(fullSource);
            SC_TEST_EXPECT(finalizedResult);
            SC_TEST_EXPECT(finalizedResult.tokensUsed == 8);
            SC_TEST_EXPECT(finalizedResult.maxDepthUsed == 4);
            SC_TEST_EXPECT(finalized.finalize(fullSource));
            SC_TEST_EXPECT(finalized.getDocument(document));

            JsonParser rejected;
            SC_TEST_EXPECT(rejected.init(tokens, stack));
            SC_TEST_EXPECT(rejected.finalize("{}"));
            SC_TEST_EXPECT(rejected.finalize("{}x").error == ResultJson::TrailingCharacters);
            JsonDocument unavailable;
            SC_TEST_EXPECT(rejected.getDocument(unavailable).error == ResultJson::InvalidParserState);
            SC_TEST_EXPECT(not unavailable.isValid());
            SC_TEST_EXPECT(not rejected.isFinished());
            SC_TEST_EXPECT(rejected.finalize("{}x").error == ResultJson::InvalidParserState);
            SC_TEST_EXPECT(rejected.init(tokens, stack));
            SC_TEST_EXPECT(rejected.finalize("{}"));
            SC_TEST_EXPECT(rejected.process("{} "));
            SC_TEST_EXPECT(rejected.getDocument(unavailable).error == ResultJson::InvalidParserState);
            SC_TEST_EXPECT(rejected.finalize("{} "));
            SC_TEST_EXPECT(rejected.getDocument(unavailable));
            SC_TEST_EXPECT(rejected.init(tokens, stack));
            SC_TEST_EXPECT(rejected.finalize("{}"));
            SC_TEST_EXPECT(rejected.process("{}x").error == ResultJson::TrailingCharacters);
            SC_TEST_EXPECT(rejected.getDocument(unavailable).error == ResultJson::InvalidParserState);

            const char asciiPrefix[] = "{";
            JsonParser encodingChanged;
            SC_TEST_EXPECT(encodingChanged.init(tokens, stack));
            SC_TEST_EXPECT(encodingChanged.process(
                StringSpan({asciiPrefix, sizeof(asciiPrefix) - 1}, false, StringEncoding::Ascii)));
            SC_TEST_EXPECT(encodingChanged.process(fullSource).error == ResultJson::EncodingChanged);

            encodingChanged.reset();
            SC_TEST_EXPECT(encodingChanged.process(fullSource).error == ResultJson::InvalidParserState);
            SC_TEST_EXPECT(encodingChanged.init(tokens, stack));
            SC_TEST_EXPECT(encodingChanged.finalize(fullSource));

            Fixture preserved;
            SC_TEST_EXPECT(preserved.parse("{\"value\":7}"));
            JsonToken       failedTokens[8];
            JsonParserStack failedStack[4];
            SC_TEST_EXPECT(JsonDocument::parse("{", failedTokens, failedStack, preserved.document).error ==
                           ResultJson::UnexpectedEnd);
            int64_t preservedValue = 0;
            SC_TEST_EXPECT(preserved.document.asInt64("value", preservedValue));
            SC_TEST_EXPECT(preservedValue == 7);
        }

        if (test_section("storage limits"))
        {
            SC_TEST_EXPECT(snippetForJsonParserCapacity());

            JsonToken       oneToken[1];
            JsonParserStack stack[8];
            JsonDocument    document;
            ResultJson      tokenCapacity = JsonDocument::parse("[1]", oneToken, stack, document);
            SC_TEST_EXPECT(tokenCapacity.error == ResultJson::OutOfTokenStorage);
            SC_TEST_EXPECT(tokenCapacity.toResult().isError(JsonResultCategory, ResultJson::OutOfTokenStorage));
            SC_TEST_EXPECT(tokenCapacity.requiredTokens == 2);

            JsonToken       tokens[8];
            JsonParserStack oneStack[1];
            ResultJson      nested = JsonDocument::parse("[[]]", tokens, oneStack, document);
            SC_TEST_EXPECT(nested.error == ResultJson::OutOfNestingStorage);
            SC_TEST_EXPECT(nested.maxDepthUsed == 1);
            SC_TEST_EXPECT(nested.requiredDepth == 2);
        }

        if (test_section("writer basic object"))
        {
            SC_TEST_EXPECT(snippetForJsonWriterObject());
        }

        if (test_section("writer completion state"))
        {
            char            output[32];
            JsonWriterStack stack[4];
            JsonWriter      writer;
            SC_TEST_EXPECT(not writer.isComplete());
            SC_TEST_EXPECT(writer.init(output, stack));
            SC_TEST_EXPECT(not writer.isComplete());
            SC_TEST_EXPECT(writer.beginObject());
            SC_TEST_EXPECT(not writer.isComplete());
            SC_TEST_EXPECT(writer.key("value"));
            SC_TEST_EXPECT(not writer.isComplete());
            SC_TEST_EXPECT(writer.int64(1));
            SC_TEST_EXPECT(not writer.isComplete());
            SC_TEST_EXPECT(writer.endObject());
            SC_TEST_EXPECT(writer.isComplete());
            SC_TEST_EXPECT(writer.written() == "{\"value\":1}");
            SC_TEST_EXPECT(writer.string("second").error == ResultJson::InvalidWriterState);
            SC_TEST_EXPECT(writer.isComplete());
            writer.reset();
            SC_TEST_EXPECT(not writer.isComplete());
            SC_TEST_EXPECT(writer.written().isEmpty());
        }

        if (test_section("writer"))
        {
            SC_TEST_EXPECT(snippetForJsonWriterRetry());

            char            output[256];
            JsonWriterStack writerStack[16];
            JsonWriter      writer;
            SC_TEST_EXPECT(writer.init(output, writerStack));

            SC_TEST_EXPECT(writer.beginObject());
            SC_TEST_EXPECT(writer.key("name"));
            SC_TEST_EXPECT(writer.string("Ada\nLovelace"));
            SC_TEST_EXPECT(writer.key("enabled"));
            SC_TEST_EXPECT(writer.boolean(true));
            SC_TEST_EXPECT(writer.key("values"));
            SC_TEST_EXPECT(writer.beginArray());
            SC_TEST_EXPECT(writer.int64(-12));
            SC_TEST_EXPECT(writer.uint64(42));
            SC_TEST_EXPECT(writer.doubleValue(1.25));
            SC_TEST_EXPECT(writer.doubleValue(-0.03125));
            SC_TEST_EXPECT(writer.nullValue());
            SC_TEST_EXPECT(writer.endArray());
            SC_TEST_EXPECT(writer.key("escaped"));
            SC_TEST_EXPECT(writer.string(StringSpan({"\"\x01", 2}, false, StringEncoding::Ascii)));
            SC_TEST_EXPECT(writer.endObject());

            SC_TEST_EXPECT(writer.written() ==
                           "{\"name\":\"Ada\\nLovelace\",\"enabled\":true,\"values\":[-12,42,1.25e0,-3.125e-2,null],"
                           "\"escaped\":\"\\\"\\u0001\"}");

            JsonToken       tokens[64];
            JsonParserStack stack[16];
            JsonDocument    document;
            SC_TEST_EXPECT(JsonDocument::parse(writer.written(), tokens, stack, document));

            StringSpan name;
            SC_TEST_EXPECT(document.rawString("name", name));
            SC_TEST_EXPECT(name == "Ada\\nLovelace");

            int64_t value = 0;
            SC_TEST_EXPECT(document.asInt64("values[0]", value));
            SC_TEST_EXPECT(value == -12);

            double doubleValue = 0.0;
            SC_TEST_EXPECT(document.asDouble("values[2]", doubleValue));
            SC_TEST_EXPECT(doubleValue == 1.25);
            SC_TEST_EXPECT(document.asDouble("values[3]", doubleValue));
            SC_TEST_EXPECT(doubleValue == -0.03125);

            JsonWriter invalid;
            SC_TEST_EXPECT(invalid.string("x").error == ResultJson::InvalidWriterState);
            SC_TEST_EXPECT(writer.string("second").error == ResultJson::InvalidWriterState);

            char            pendingOutput[32];
            JsonWriterStack pendingStack[4];
            JsonWriter      pending;
            SC_TEST_EXPECT(pending.init(pendingOutput, pendingStack));
            SC_TEST_EXPECT(pending.beginObject());
            SC_TEST_EXPECT(pending.key("x"));
            SC_TEST_EXPECT(pending.endObject().error == ResultJson::InvalidWriterState);

            char            tinyOutput[4];
            JsonWriterStack tinyStack[4];
            JsonWriter      tiny;
            SC_TEST_EXPECT(tiny.init(tinyOutput, tinyStack));
            ResultJson outputCapacity = tiny.string("hello");
            SC_TEST_EXPECT(outputCapacity.error == ResultJson::OutOfOutputStorage);
            SC_TEST_EXPECT(outputCapacity.requiredBytes > sizeof(tinyOutput));

            JsonWriterStack oneStack[1];
            JsonWriter      nested;
            SC_TEST_EXPECT(nested.init(output, oneStack));
            SC_TEST_EXPECT(nested.beginArray());
            ResultJson nestingCapacity = nested.beginArray();
            SC_TEST_EXPECT(nestingCapacity.error == ResultJson::OutOfNestingStorage);
            SC_TEST_EXPECT(nestingCapacity.requiredDepth == 2);

            char            retrySmall[7];
            char            retryLarge[64];
            JsonWriterStack retryStack[4];
            JsonWriter      retryWriter;
            SC_TEST_EXPECT(retryWriter.init(retrySmall, retryStack));
            SC_TEST_EXPECT(retryWriter.beginArray());
            SC_TEST_EXPECT(retryWriter.string("first").error == ResultJson::OutOfOutputStorage);
            SC_TEST_EXPECT(retryWriter.written() == "[");
            SC_TEST_EXPECT(retryWriter.moveOutput(retryLarge));
            SC_TEST_EXPECT(retryWriter.string("first"));
            SC_TEST_EXPECT(retryWriter.uint64(2));
            SC_TEST_EXPECT(retryWriter.boolean(false));
            SC_TEST_EXPECT(retryWriter.endArray());
            SC_TEST_EXPECT(retryWriter.written() == "[\"first\",2,false]");
            SC_TEST_EXPECT(retryWriter.capacityBytes() == sizeof(retryLarge));

            JsonWriter pretty;
            SC_TEST_EXPECT(pretty.init(output, writerStack));
            SC_TEST_EXPECT(pretty.setPretty());
            SC_TEST_EXPECT(pretty.beginObject());
            SC_TEST_EXPECT(pretty.key("name"));
            SC_TEST_EXPECT(pretty.string("Ada"));
            SC_TEST_EXPECT(pretty.key("values"));
            SC_TEST_EXPECT(pretty.beginArray());
            SC_TEST_EXPECT(pretty.int64(1));
            SC_TEST_EXPECT(pretty.boolean(true));
            SC_TEST_EXPECT(pretty.endArray());
            SC_TEST_EXPECT(pretty.endObject());
            SC_TEST_EXPECT(pretty.written() == "{\n  \"name\": \"Ada\",\n  \"values\": [\n    1,\n    true\n  ]\n}");

            JsonWriter invalidPretty;
            SC_TEST_EXPECT(invalidPretty.init(output, writerStack));
            SC_TEST_EXPECT(invalidPretty.setPretty("x", "\n").error == ResultJson::InvalidValue);
            SC_TEST_EXPECT(invalidPretty.setPretty("  ", "x").error == ResultJson::InvalidValue);

            char            doubleOutput[128];
            JsonWriterStack doubleStack[8];
            JsonWriter      doubleWriter;
            SC_TEST_EXPECT(doubleWriter.init(doubleOutput, doubleStack));
            SC_TEST_EXPECT(doubleWriter.beginArray());
            SC_TEST_EXPECT(doubleWriter.doubleValue(0.0));
            SC_TEST_EXPECT(doubleWriter.doubleValue(1.0e20));
            SC_TEST_EXPECT(doubleWriter.doubleValue(1.0e-20));
            SC_TEST_EXPECT(doubleWriter.endArray());

            JsonToken       doubleTokens[8];
            JsonParserStack doubleParseStack[8];
            JsonDocument    doubleDocument;
            SC_TEST_EXPECT(JsonDocument::parse(doubleWriter.written(), doubleTokens, doubleParseStack, doubleDocument));
            SC_TEST_EXPECT(doubleDocument.asDouble("[0]", doubleValue));
            SC_TEST_EXPECT(doubleValue == 0.0);
            SC_TEST_EXPECT(doubleDocument.asDouble("[1]", doubleValue));
            SC_TEST_EXPECT(doubleValue > 9.999e19 and doubleValue < 1.001e20);
            SC_TEST_EXPECT(doubleDocument.asDouble("[2]", doubleValue));
            SC_TEST_EXPECT(doubleValue > 9.999e-21 and doubleValue < 1.001e-20);

#if SC_PLATFORM_NETBSD && SC_PLATFORM_ARM64
            fenv_t original;
            SC_TEST_EXPECT(::fegetenv(&original) == 0);
#endif
            const double    roundTripValues[] = {0.0,
                                                 -0.0,
                                                 1.0,
                                                 -1.0,
                                                 0.1,
                                                 1.2345678901234567,
                                                 9007199254740991.0,
                                                 2.2250738585072014e-308,
                                                 4.9406564584124654e-324,
                                                 -4.9406564584124654e-324,
                                                 1.7976931348623157e308};
            char            roundTripOutput[512];
            JsonWriterStack roundTripWriterStack[2];
            JsonWriter      roundTripWriter;
            SC_TEST_EXPECT(roundTripWriter.init(roundTripOutput, roundTripWriterStack));
            SC_TEST_EXPECT(roundTripWriter.beginArray());
            for (const double roundTripValue : roundTripValues)
                SC_TEST_EXPECT(roundTripWriter.doubleValue(roundTripValue));
            SC_TEST_EXPECT(roundTripWriter.endArray());
            SC_TEST_EXPECT(roundTripWriter.written() ==
                           "[0.0,0.0,1.0e0,-1.0e0,1.0000000000000001e-1,1.2345678901234567e0,"
                           "9.007199254740991e15,"
                           "2.2250738585072014e-308,4.9406564584124654e-324,"
                           "-4.9406564584124654e-324,1.7976931348623157e308]");

#if SC_PLATFORM_NETBSD && SC_PLATFORM_ARM64
            fenv_t afterWrite;
            SC_TEST_EXPECT(::fegetenv(&afterWrite) == 0);
            SC_TEST_EXPECT(afterWrite.__fpcr == original.__fpcr);
#endif
            JsonToken       roundTripTokens[16];
            JsonParserStack roundTripParserStack[2];
            JsonDocument    roundTripDocument;
            SC_TEST_EXPECT(JsonDocument::parse(roundTripWriter.written(), roundTripTokens, roundTripParserStack,
                                               roundTripDocument));
            for (size_t index = 0; index < sizeof(roundTripValues) / sizeof(roundTripValues[0]); ++index)
            {
                JsonToken token;
                SC_TEST_EXPECT(roundTripDocument.childAt(roundTripTokens[0], index, token));
                double parsed = 0.0;
                SC_TEST_EXPECT(roundTripDocument.asDouble(token, parsed));
                // The writer normalizes signed zero. Compare all other values by representation
                // because a flush-to-zero comparison can hide a lost subnormal.
                const double negativeZero = -0.0;
                const double expected     = ::memcmp(&roundTripValues[index], &negativeZero, sizeof(double)) == 0
                                                ? 0.0
                                                : roundTripValues[index];
                SC_TEST_EXPECT(::memcmp(&parsed, &expected, sizeof(parsed)) == 0);
            }

#if SC_PLATFORM_NETBSD && SC_PLATFORM_ARM64
            fenv_t afterRead;
            SC_TEST_EXPECT(::fegetenv(&afterRead) == 0);
            SC_TEST_EXPECT(afterRead.__fpcr == original.__fpcr);
#endif
            union DoubleBits
            {
                uint64_t bits;
                double   value;
            } generated;
            uint64_t state = 0x9e3779b97f4a7c15ull;
            for (size_t index = 0; index < 4096; ++index)
            {
                state ^= state << 13;
                state ^= state >> 7;
                state ^= state << 17;
                generated.bits = state;
                if ((generated.bits & 0x7ff0000000000000ull) == 0x7ff0000000000000ull)
                    continue;

                char            generatedOutput[64];
                JsonWriterStack generatedWriterStack[1];
                JsonWriter      generatedWriter;
                SC_TEST_EXPECT(generatedWriter.init(generatedOutput, generatedWriterStack));
                SC_TEST_EXPECT(generatedWriter.doubleValue(generated.value));

                JsonToken       generatedToken[1];
                JsonParserStack generatedParserStack[1];
                JsonDocument    generatedDocument;
                SC_TEST_EXPECT(JsonDocument::parse(generatedWriter.written(), generatedToken, generatedParserStack,
                                                   generatedDocument));
                double parsed = 0.0;
                SC_TEST_EXPECT(generatedDocument.asDouble(generatedToken[0], parsed));
                SC_TEST_EXPECT(parsed == generated.value);
            }

            JsonWriter invalidDouble;
            SC_TEST_EXPECT(invalidDouble.init(doubleOutput, doubleStack));
            SC_TEST_EXPECT(not invalidDouble.number("01"));
            SC_TEST_EXPECT(not invalidDouble.number("1,2"));
            SC_TEST_EXPECT(invalidDouble.written().isEmpty());
            SC_TEST_EXPECT(invalidDouble.number("1.2300e+4"));
            SC_TEST_EXPECT(invalidDouble.written() == "1.2300e+4");
            SC_TEST_EXPECT(invalidDouble.init(doubleOutput, doubleStack));
            generated.bits = 0x7ff8000000000000ull;
            SC_TEST_EXPECT(invalidDouble.doubleValue(generated.value).error == ResultJson::InvalidNumber);
        }
    }
};

namespace SC
{
void runJsonTest(SC::TestReport& report) { JsonTest test(report); }
} // namespace SC
