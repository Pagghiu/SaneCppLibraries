// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Includes/SaneCppJson.h"
#include "Libraries/Testing/Testing.h"

namespace SC
{
struct JsonFuzzTest;

namespace
{
struct JsonFuzzResult
{
    JsonToken    tokens[128];
    JsonDocument document;
    ResultJson   result;
};

uint64_t fuzzRandom(uint64_t& state)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

bool sameToken(const JsonToken& first, const JsonToken& second)
{
    return first.type == second.type and first.flags == second.flags and first.reserved == second.reserved and
           first.sourceStart == second.sourceStart and first.sourceSize == second.sourceSize and
           first.keyStart == second.keyStart and first.keySize == second.keySize and
           first.firstChild == second.firstChild and first.numChildren == second.numChildren and
           first.subtreeSize == second.subtreeSize;
}

bool validateTokenTree(StringSpan source, const JsonDocument& document)
{
    const Span<const JsonToken> tokens = document.tokens();
    if (tokens.empty() or tokens[0].subtreeSize != tokens.sizeInElements())
        return false;

    for (size_t index = 0; index < tokens.sizeInElements(); ++index)
    {
        const JsonToken& token = tokens[index];
        if (token.type < JsonToken::Object or token.type > JsonToken::Null or token.reserved != 0 or
            token.sourceStart > source.sizeInBytes() or token.sourceSize > source.sizeInBytes() - token.sourceStart or
            token.subtreeSize == 0 or token.subtreeSize > tokens.sizeInElements() - index)
            return false;
        if (token.hasKey() and
            (token.keyStart > source.sizeInBytes() or token.keySize > source.sizeInBytes() - token.keyStart))
            return false;

        const bool container = token.type == JsonToken::Object or token.type == JsonToken::Array;
        if (not container)
        {
            if (token.firstChild != 0 or token.numChildren != 0 or token.subtreeSize != 1)
                return false;
            continue;
        }
        if (token.numChildren == 0)
        {
            if (token.firstChild != 0 or token.subtreeSize != 1)
                return false;
            continue;
        }
        if (token.firstChild != index + 1)
            return false;

        size_t childIndex = token.firstChild;
        for (size_t child = 0; child < token.numChildren; ++child)
        {
            if (childIndex >= tokens.sizeInElements() or tokens[childIndex].subtreeSize == 0 or
                tokens[childIndex].subtreeSize > tokens.sizeInElements() - childIndex)
                return false;
            childIndex += tokens[childIndex].subtreeSize;
        }
        if (childIndex != index + token.subtreeSize)
            return false;
    }
    return true;
}

void parseComplete(StringSpan source, JsonFuzzResult& output)
{
    JsonParserStack stack[128];
    output.result = JsonDocument::parse(source, output.tokens, stack, output.document);
}

void parseIncremental(StringSpan source, JsonFuzzResult& output)
{
    JsonParserStack stack[128];
    JsonParser      parser;
    output.result = parser.init(output.tokens, stack);
    if (not output.result)
        return;

    for (size_t prefixSize = 0; prefixSize <= source.sizeInBytes(); ++prefixSize)
    {
        const StringSpan prefix({source.bytesWithoutTerminator(), prefixSize}, false, source.getEncoding());
        output.result = parser.process(prefix);
        if (not output.result)
            return;
    }
    output.result = parser.finalize(source);
    if (output.result)
        output.result = parser.getDocument(output.document);
}

bool fuzzOne(StringSpan source)
{
    JsonFuzzResult complete;
    JsonFuzzResult incremental;
    parseComplete(source, complete);
    parseIncremental(source, incremental);

    if (complete.result.error != incremental.result.error or complete.result.offset != incremental.result.offset or
        complete.result.tokensUsed != incremental.result.tokensUsed or
        complete.result.maxDepthUsed != incremental.result.maxDepthUsed)
        return false;

    if (not complete.result)
    {
        size_t line   = 0;
        size_t column = 0;
        return complete.result.offset <= source.sizeInBytes() and
               complete.result.sourceLocation(source, line, column) and line > 0 and column > 0;
    }

    const Span<const JsonToken> completeTokens    = complete.document.tokens();
    const Span<const JsonToken> incrementalTokens = incremental.document.tokens();
    if (completeTokens.sizeInElements() != incrementalTokens.sizeInElements() or
        not validateTokenTree(source, complete.document) or not validateTokenTree(source, incremental.document))
        return false;
    for (size_t index = 0; index < completeTokens.sizeInElements(); ++index)
    {
        if (not sameToken(completeTokens[index], incrementalTokens[index]))
            return false;
    }
    return true;
}

size_t copySeed(StringSpan seed, Span<char> output)
{
    const size_t size = seed.sizeInBytes() < output.sizeInElements() ? seed.sizeInBytes() : output.sizeInElements();
    for (size_t index = 0; index < size; ++index)
        output[index] = seed.bytesWithoutTerminator()[index];
    return size;
}

void mutateSeed(Span<char> buffer, size_t& size, uint64_t& state)
{
    static constexpr char alphabet[] = "{}[],:\"\\/truefalsnul-+0123456789.eE \t\r\nabcdefABCDEF";
    const size_t          operations = 1 + fuzzRandom(state) % 4;
    for (size_t operation = 0; operation < operations; ++operation)
    {
        const uint64_t choice = fuzzRandom(state);
        if (choice % 3 == 0 and size < buffer.sizeInElements())
        {
            const size_t position = size == 0 ? 0 : fuzzRandom(state) % (size + 1);
            for (size_t index = size; index > position; --index)
                buffer[index] = buffer[index - 1];
            buffer[position] = alphabet[fuzzRandom(state) % (sizeof(alphabet) - 1)];
            size += 1;
        }
        else if (choice % 3 == 1 and size != 0)
        {
            const size_t position = fuzzRandom(state) % size;
            for (size_t index = position + 1; index < size; ++index)
                buffer[index - 1] = buffer[index];
            size -= 1;
        }
        else if (size != 0)
        {
            const size_t position = fuzzRandom(state) % size;
            buffer[position]      = choice % 4 == 0 ? static_cast<char>(fuzzRandom(state))
                                                    : alphabet[fuzzRandom(state) % (sizeof(alphabet) - 1)];
        }
    }
}
} // namespace
} // namespace SC

struct SC::JsonFuzzTest : public SC::TestCase
{
    JsonFuzzTest(SC::TestReport& report) : TestCase(report, "JsonFuzzTest")
    {
        if (test_section("complete and incremental parser equivalence"))
        {
            uint64_t state = 0xd1b54a32d192ed03ull;
            char     input[96];
            bool     rawInputsValid = true;
            for (size_t fuzzCase = 0; fuzzCase < 1024; ++fuzzCase)
            {
                const size_t size = fuzzRandom(state) % (sizeof(input) + 1);
                for (size_t index = 0; index < size; ++index)
                    input[index] = static_cast<char>(fuzzRandom(state));
                if (not fuzzOne({{input, size}, false, StringEncoding::Ascii}))
                {
                    report.console.print("Raw fuzz case {} failed with state {}\n", fuzzCase, state);
                    rawInputsValid = false;
                    break;
                }
            }
            SC_TEST_EXPECT(rawInputsValid);

            static constexpr StringSpan seeds[] = {
                "null",
                "true",
                "false",
                "0",
                "-1.25e+9",
                "\"text\"",
                "\"\\uD834\\uDD1E\"",
                "[]",
                "[1,true,null]",
                "{}",
                "{\"a\":1}",
                "{\"a.b\":[{}]}",
                "{\"x\":{\"y\":\"z\"}}",
            };
            bool mutationsValid = true;
            for (size_t fuzzCase = 0; fuzzCase < 1024; ++fuzzCase)
            {
                size_t size = copySeed(seeds[fuzzRandom(state) % (sizeof(seeds) / sizeof(seeds[0]))], input);
                mutateSeed(input, size, state);
                if (not fuzzOne({{input, size}, false, StringEncoding::Ascii}))
                {
                    report.console.print("Mutation fuzz case {} failed with state {}\n", fuzzCase, state);
                    mutationsValid = false;
                    break;
                }
            }
            SC_TEST_EXPECT(mutationsValid);
        }
    }
};

namespace SC
{
void runJsonFuzzTest(SC::TestReport& report) { JsonFuzzTest test(report); }
} // namespace SC
