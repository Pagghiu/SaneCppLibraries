// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Libraries/Json/JsonCommon.h"
#include "Libraries/Json/JsonReader.h"
#include "Libraries/Json/JsonWriter.h"

namespace
{
struct ConsumePublicJsonHeaderSymbols
{
    ConsumePublicJsonHeaderSymbols()
    {
        SC::ResultJson        result;
        SC::JsonToken         token;
        SC::JsonParserStack   parserStack;
        SC::JsonParser        parser;
        SC::JsonDocument      document;
        SC::JsonChildIterator childIterator;
        SC::JsonWriterStack   writerStack;
        SC::JsonWriter        writer;

        token.type = SC::JsonToken::Number;

        (void)result;
        (void)token;
        (void)parserStack;
        (void)parser;
        (void)document;
        (void)childIterator;
        (void)writerStack;
        (void)writer;
    }
} consumePublicJsonHeaderSymbols;
} // namespace
