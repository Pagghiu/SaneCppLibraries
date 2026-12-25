// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
//---------------------------------------------------------------------------------------------------------------------
// Description:
// Repeatable Json parser/writer throughput and caller-owned storage measurements.
//---------------------------------------------------------------------------------------------------------------------
// Usage:
//   ./SC.sh build run JsonBenchmark Release
//---------------------------------------------------------------------------------------------------------------------
#include "../../Libraries/Json/JsonReader.h"
#include "../../Libraries/Json/JsonWriter.h"
#include "../../Libraries/Strings/Console.h"
#include "../../Libraries/Time/Time.h"

namespace SC
{
static constexpr size_t JsonBenchmarkIterations = 200000;
static constexpr char   JsonBenchmarkSource[] =
    "{\"service\":\"catalog\",\"version\":17,\"enabled\":true,\"limits\":{\"requests\":2500,\"burst\":64,"
    "\"timeout\":1.25},\"routes\":[{\"method\":\"GET\",\"path\":\"/items\"},{\"method\":\"POST\",\"path\":"
    "\"/items\"},{\"method\":\"GET\",\"path\":\"/items/{id}\"}],\"tags\":[\"public\",\"v1\",\"cacheable\"],"
    "\"metadata\":null}";

static Result benchmarkParser(Console& console)
{
    JsonToken       tokens[64];
    JsonParserStack stack[16];
    JsonDocument    document;
    ResultJson      sizing = JsonDocument::parse(JsonBenchmarkSource, tokens, stack, document);
    SC_TRY(sizing);

    size_t                      checksum = 0;
    Time::HighResolutionCounter start;
    start.snap();
    for (size_t iteration = 0; iteration < JsonBenchmarkIterations; ++iteration)
    {
        ResultJson result = JsonDocument::parse(JsonBenchmarkSource, tokens, stack, document);
        SC_TRY(result);
        checksum += result.tokensUsed;
    }
    Time::HighResolutionCounter finish;
    finish.snap();

    const size_t  sourceBytes = sizeof(JsonBenchmarkSource) - 1;
    const int64_t elapsedNs   = finish.subtractExact(start).toNanoseconds().ns;
    const int64_t safeNs      = elapsedNs > 0 ? elapsedNs : 1;
    const size_t  nsPerParse  = static_cast<size_t>(safeNs / static_cast<int64_t>(JsonBenchmarkIterations));
    const size_t  mbPerSecond = sourceBytes * JsonBenchmarkIterations * 1000 / static_cast<size_t>(safeNs);

    console.print("parser: iterations={} sourceBytes={} elapsedNs={} nsPerParse={} MB/s={} checksum={}\n",
                  JsonBenchmarkIterations, sourceBytes, static_cast<size_t>(safeNs), nsPerParse, mbPerSecond, checksum);
    console.print("parser storage used: tokens={} tokenBytes={} maxDepth={} stackBytes={}\n", sizing.tokensUsed,
                  sizing.tokensUsed * sizeof(JsonToken), sizing.maxDepthUsed,
                  sizing.maxDepthUsed * sizeof(JsonParserStack));
    return Result(true);
}

static Result writeBenchmarkDocument(JsonWriter& writer)
{
    SC_TRY(writer.beginObject());
    SC_TRY(writer.key("service"));
    SC_TRY(writer.string("catalog"));
    SC_TRY(writer.key("version"));
    SC_TRY(writer.uint64(17));
    SC_TRY(writer.key("enabled"));
    SC_TRY(writer.boolean(true));
    SC_TRY(writer.key("limits"));
    SC_TRY(writer.beginObject());
    SC_TRY(writer.key("requests"));
    SC_TRY(writer.uint64(2500));
    SC_TRY(writer.key("burst"));
    SC_TRY(writer.uint64(64));
    SC_TRY(writer.key("timeout"));
    SC_TRY(writer.doubleValue(1.25));
    SC_TRY(writer.endObject());
    SC_TRY(writer.key("tags"));
    SC_TRY(writer.beginArray());
    SC_TRY(writer.string("public"));
    SC_TRY(writer.string("v1"));
    SC_TRY(writer.string("cacheable"));
    SC_TRY(writer.endArray());
    SC_TRY(writer.key("metadata"));
    SC_TRY(writer.nullValue());
    SC_TRY(writer.endObject());
    return writer.isComplete() ? Result(true) : Result::Error(JsonResultCategory, ResultJson::InvalidWriterState);
}

static Result benchmarkWriter(Console& console)
{
    char            output[512];
    JsonWriterStack stack[16];
    size_t          checksum = 0;

    Time::HighResolutionCounter start;
    start.snap();
    for (size_t iteration = 0; iteration < JsonBenchmarkIterations; ++iteration)
    {
        JsonWriter writer;
        SC_TRY(writer.init(output, stack));
        SC_TRY(writeBenchmarkDocument(writer));
        checksum += writer.bytesWritten();
    }
    Time::HighResolutionCounter finish;
    finish.snap();

    JsonWriter sizingWriter;
    SC_TRY(sizingWriter.init(output, stack));
    SC_TRY(writeBenchmarkDocument(sizingWriter));

    const int64_t elapsedNs  = finish.subtractExact(start).toNanoseconds().ns;
    const int64_t safeNs     = elapsedNs > 0 ? elapsedNs : 1;
    const size_t  nsPerWrite = static_cast<size_t>(safeNs / static_cast<int64_t>(JsonBenchmarkIterations));
    const size_t  mbPerSecond =
        sizingWriter.bytesWritten() * JsonBenchmarkIterations * 1000 / static_cast<size_t>(safeNs);
    console.print("writer: iterations={} outputBytes={} elapsedNs={} nsPerWrite={} MB/s={} checksum={}\n",
                  JsonBenchmarkIterations, sizingWriter.bytesWritten(), static_cast<size_t>(safeNs), nsPerWrite,
                  mbPerSecond, checksum);
    console.print("writer storage supplied: outputBytes={} stackEntries={} stackBytes={}\n", sizeof(output),
                  sizeof(stack) / sizeof(stack[0]), sizeof(stack));
    return Result(true);
}

static Result benchmarkLookup(Console& console)
{
    static char      source[131072];
    static JsonToken tokens[16385];
    JsonParserStack  stack[4];
    for (size_t count = 2048; count <= 16384; count *= 2)
    {
        JsonWriter      writer;
        JsonWriterStack writerStack[4];
        SC_TRY(writer.init(source, writerStack));
        SC_TRY(writer.beginObject());
        for (size_t index = 0; index < count; ++index)
        {
            SC_TRY(writer.key("a"));
            SC_TRY(writer.uint64(0));
        }
        SC_TRY(writer.endObject());
        JsonDocument document;
        SC_TRY(JsonDocument::parse(writer.written(), tokens, stack, document));
        for (bool quoted : {false, true})
        {
            Time::HighResolutionCounter start, finish;
            start.snap();
            for (size_t repeat = 0; repeat < 8; ++repeat)
            {
                JsonToken value;
                if (quoted ? document.findPath("[\"missing\"]", value).error != ResultJson::PathNotFound
                           : document.find(tokens[0], "missing", value))
                    return Result(false);
            }
            finish.snap();
            const size_t elapsed = static_cast<size_t>(finish.subtractExact(start).toNanoseconds().ns);
            console.print("lookup: quoted={} members={} nsPerLookup={} nsPer1000Members={}\n", quoted, count,
                          elapsed / 8, elapsed * 1000 / (8 * count));
        }
    }
    return Result(true);
}

static Result runJsonBenchmark()
{
    Console::tryAttachingToParentConsole();
    Console console;
    console.print("JsonBenchmark: sizeof(JsonToken)={} sizeof(JsonParserStack)={} sizeof(JsonWriterStack)={}\n",
                  sizeof(JsonToken), sizeof(JsonParserStack), sizeof(JsonWriterStack));
    SC_TRY(benchmarkParser(console));
    SC_TRY(benchmarkLookup(console));
    return benchmarkWriter(console);
}
} // namespace SC

int main() { return SC::runJsonBenchmark() ? 0 : -1; }
