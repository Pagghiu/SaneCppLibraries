// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "JsonCommon.h"

namespace SC
{
struct SC_JSON_EXPORT JsonWriterStack;
struct SC_JSON_EXPORT JsonWriter;
} // namespace SC

struct SC::JsonWriterStack
{
    uint32_t tokenIndex  = 0;
    uint32_t numChildren = 0;
    uint32_t keyStart    = 0;
    uint32_t keySize     = 0;
    uint8_t  state       = 0;
    uint8_t  flags       = 0;
};

struct SC::JsonWriter
{
    /// @brief Starts a writer using caller-owned output and nesting storage.
    /// @details Both spans must remain valid and unmodified until writing ends, reset() is called, or output is
    /// replaced by moveOutput(). init() does not clear output bytes.
    ResultJson init(Span<char> output, Span<JsonWriterStack> stack);

    /// @brief Moves the written prefix into a replacement output span, including overlapping spans.
    /// @details The new span must hold bytesWritten() bytes. A failed move leaves the writer unchanged.
    ResultJson moveOutput(Span<char> output);

    ResultJson setPretty();
    /// @details Custom indentation and newline spans are borrowed until writing ends or reset() is called.
    ResultJson setPretty(StringSpan indentation, StringSpan newline);
    void       setCompact();

    ResultJson beginObject();
    ResultJson endObject();
    ResultJson beginArray();
    ResultJson endArray();

    /// @details Every value/key operation is transactional: on failure, bytes and writer state are rolled back so the
    /// same operation can be retried after moveOutput().
    ResultJson key(StringSpan value);
    ResultJson string(StringSpan value);
    ResultJson int64(int64_t value);
    ResultJson uint64(uint64_t value);
    /// @brief Writes a validated JSON number without changing its spelling.
    ResultJson number(StringSpan value);
    /// @brief Writes a finite double using normalized 17-significant-digit scientific notation.
    /// @details The spelling round-trips through JsonDocument::asDouble but is not necessarily shortest. Negative zero
    /// is written as 0.0; NaN and infinity return InvalidNumber.
    ResultJson doubleValue(double value);
    ResultJson boolean(bool value);
    ResultJson nullValue();

    /// @brief Returns the written prefix, which may be incomplete and is not null-terminated.
    [[nodiscard]] StringSpan written() const SC_LANGUAGE_LIFETIME_BOUND;
    [[nodiscard]] size_t     bytesWritten() const { return used; }
    [[nodiscard]] size_t     capacityBytes() const;
    [[nodiscard]] bool       isComplete() const { return initialized and rootWritten and stackDepth == 0; }

    /// @brief Discards writer state without clearing caller-owned output or stack bytes.
    void reset();

  private:
    Span<char>            outputStorage;
    Span<JsonWriterStack> stackStorage;
    StringSpan            prettyIndentation;
    StringSpan            prettyNewline;
    size_t                used        = 0;
    size_t                stackDepth  = 0;
    bool                  initialized = false;
    bool                  rootWritten = false;
    bool                  pretty      = false;

    struct Checkpoint
    {
        JsonWriterStack scope;
        size_t          used        = 0;
        size_t          stackDepth  = 0;
        bool            rootWritten = false;
        bool            hasScope    = false;
    };

    [[nodiscard]] Checkpoint checkpoint() const;
    void                     rollback(Checkpoint checkpoint);

    ResultJson beginValue();
    void       endValue();
    ResultJson scalar(StringSpan text);
    ResultJson appendPrettyNewline(size_t depth);
};
