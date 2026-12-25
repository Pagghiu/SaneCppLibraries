// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once

#include "Libraries/FileSystem/FileSystem.h"
#include "Libraries/FileSystemIterator/FileSystemIterator.h"
#include "Libraries/Memory/String.h"
#include "Libraries/Strings/StringView.h"

namespace SC
{
struct JsonTestSuite
{
    static constexpr size_t MaxInputSize         = 250001;
    static constexpr size_t MaxAcceptedInputSize = 1000;

    static JsonToken       tokens[MaxInputSize + 1];
    static JsonParserStack stack[MaxInputSize + 1];

    static JsonToken       incrementalTokens[MaxAcceptedInputSize + 1];
    static JsonParserStack incrementalStack[MaxAcceptedInputSize + 1];

    static bool shouldAccept(StringView name)
    {
        if (name.startsWith("y_"))
            return true;
        if (name.startsWith("n_"))
            return false;
        if (name.startsWith("i_number_"))
            return true;
        if (name == "i_structure_500_nested_arrays.json")
            return true;
        if (name == "i_structure_UTF-8_BOM_empty_object.json")
            return true;
        return false;
    }

    static bool tokensEqual(Span<const JsonToken> first, Span<const JsonToken> second)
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

    static bool read(FileSystem& fileSystem, StringSpan name, String& source)
    {
        return static_cast<bool>(fileSystem.read(name, source));
    }

    static void runCorpus(TestCase& test, FileSystem& fileSystem, FileSystemIterator& iterator)
    {
        size_t count = 0;
        while (iterator.enumerateNext())
        {
            const FileSystemIterator::Entry& entry = iterator.get();
            if (entry.isDirectory())
                continue;

            String source        = StringEncoding::Utf8;
            bool   matchesPolicy = read(fileSystem, entry.name, source);
            if (matchesPolicy)
            {
                JsonDocument document;
                const bool   parsed = JsonDocument::parse(source.view(), tokens, stack, document);
                matchesPolicy       = shouldAccept(StringView(entry.name)) ? parsed : not parsed;
            }
            test.recordExpectation(entry.name, matchesPolicy);
            count += 1;
        }
        test.recordExpectation("JSONTestSuite iterator", iterator.checkErrors());
        test.recordExpectation("JSONTestSuite case count", count == 318);
    }

    static void runIncremental(TestCase& test, FileSystem& fileSystem, FileSystemIterator& iterator)
    {
        size_t count = 0;
        while (iterator.enumerateNext())
        {
            const FileSystemIterator::Entry& entry = iterator.get();
            if (entry.isDirectory() or not shouldAccept(StringView(entry.name)))
                continue;

            String source  = StringEncoding::Utf8;
            bool   matches = read(fileSystem, entry.name, source);

            JsonDocument reference;
            matches = matches and JsonDocument::parse(source.view(), tokens, stack, reference);
            for (size_t split = 0; matches and split <= source.view().sizeInBytes(); ++split)
            {
                JsonParser parser;
                matches = parser.init(incrementalTokens, incrementalStack);
                const StringSpan prefix({source.view().bytesWithoutTerminator(), split}, false, StringEncoding::Utf8);
                matches = matches and parser.process(prefix);
                matches = matches and parser.process(source.view());
                matches = matches and parser.finalize(source.view());

                JsonDocument incremental;
                matches = matches and parser.getDocument(incremental);
                matches = matches and tokensEqual(reference.tokens(), incremental.tokens());
            }
            test.recordExpectation(entry.name, matches);
            count += 1;
        }
        test.recordExpectation("JSONTestSuite iterator", iterator.checkErrors());
        test.recordExpectation("JSONTestSuite accepted case count", count == 107);
    }

    static void run(TestCase& test)
    {
        const StringSpan root = SC_JSON_TEST_SUITE_ROOT;
        FileSystem       fileSystem;
        if (not test.recordExpectation("JSONTestSuite root", fileSystem.init(root)))
            return;

        if (test.test_section("JSONTestSuite corpus"))
        {
            FileSystemIterator::FolderState folder[1];
            FileSystemIterator              iterator;
            if (not test.recordExpectation("JSONTestSuite iterator", iterator.init(root, folder)))
                return;
            runCorpus(test, fileSystem, iterator);
        }
        if (test.test_section("JSONTestSuite incremental split points"))
        {
            FileSystemIterator::FolderState folder[1];
            FileSystemIterator              iterator;
            if (not test.recordExpectation("JSONTestSuite iterator", iterator.init(root, folder)))
                return;
            runIncremental(test, fileSystem, iterator);
        }
    }
};

JsonToken       JsonTestSuite::tokens[JsonTestSuite::MaxInputSize + 1];
JsonParserStack JsonTestSuite::stack[JsonTestSuite::MaxInputSize + 1];

JsonToken       JsonTestSuite::incrementalTokens[JsonTestSuite::MaxAcceptedInputSize + 1];
JsonParserStack JsonTestSuite::incrementalStack[JsonTestSuite::MaxAcceptedInputSize + 1];
} // namespace SC
