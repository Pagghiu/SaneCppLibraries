// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "JsonWriter.h"
#include "JsonInternal.h"

void SC::JsonWriter::reset()
{
    outputStorage     = {};
    stackStorage      = {};
    prettyIndentation = {};
    prettyNewline     = {};
    used              = 0;
    stackDepth        = 0;
    initialized       = false;
    rootWritten       = false;
    pretty            = false;
}

SC::ResultJson SC::JsonWriter::init(Span<char> output, Span<JsonWriterStack> stack)
{
    reset();
    if (output.empty() or stack.empty())
        return ResultJson(ResultJson::InvalidWriterState);
    outputStorage = output;
    stackStorage  = stack;
    initialized   = true;
    return ResultJson(true);
}

SC::ResultJson SC::JsonWriter::moveOutput(Span<char> output)
{
    if (not initialized or output.sizeInElements() < used or (output.data() == nullptr and used != 0))
    {
        ResultJson result(ResultJson::OutOfOutputStorage, used);
        result.requiredBytes = used;
        return result;
    }
    if (output.data() != outputStorage.data())
    {
        char*       destination = output.data();
        const char* source      = outputStorage.data();
        if (destination > source and destination < source + used)
        {
            for (size_t idx = used; idx > 0; --idx)
                destination[idx - 1] = source[idx - 1];
        }
        else
        {
            for (size_t idx = 0; idx < used; ++idx)
                destination[idx] = source[idx];
        }
    }
    outputStorage = output;
    return ResultJson(true);
}

SC::JsonWriter::Checkpoint SC::JsonWriter::checkpoint() const
{
    Checkpoint result;
    result.used        = used;
    result.stackDepth  = stackDepth;
    result.rootWritten = rootWritten;
    result.hasScope    = stackDepth > 0;
    if (result.hasScope)
        result.scope = stackStorage[stackDepth - 1];
    return result;
}

void SC::JsonWriter::rollback(Checkpoint checkpoint)
{
    used        = checkpoint.used;
    stackDepth  = checkpoint.stackDepth;
    rootWritten = checkpoint.rootWritten;
    if (checkpoint.hasScope and stackDepth > 0)
        stackStorage[stackDepth - 1] = checkpoint.scope;
}

SC::ResultJson SC::JsonWriter::setPretty() { return setPretty("  ", "\n"); }

SC::ResultJson SC::JsonWriter::setPretty(StringSpan indentation, StringSpan newline)
{
    if (not initialized or used != 0 or rootWritten or stackDepth != 0)
        return ResultJson(ResultJson::InvalidWriterState);
    SC_TRY(validateWriterWhitespace(indentation, newline));
    pretty            = true;
    prettyIndentation = indentation;
    prettyNewline     = newline;
    return ResultJson(true);
}

void SC::JsonWriter::setCompact()
{
    if (used == 0 and not rootWritten and stackDepth == 0)
    {
        pretty            = false;
        prettyIndentation = {};
        prettyNewline     = {};
    }
}

SC::StringSpan SC::JsonWriter::written() const
{
    return StringSpan({outputStorage.data(), used}, false, StringEncoding::Utf8);
}

SC::size_t SC::JsonWriter::capacityBytes() const { return outputStorage.sizeInElements(); }

SC::ResultJson SC::JsonWriter::appendPrettyNewline(size_t depth)
{
    if (not pretty)
        return ResultJson(true);
    SC_TRY(writerAppendView(outputStorage, used, prettyNewline));
    for (size_t idx = 0; idx < depth; ++idx)
        SC_TRY(writerAppendView(outputStorage, used, prettyIndentation));
    return ResultJson(true);
}

SC::ResultJson SC::JsonWriter::beginValue()
{
    if (not initialized)
        return ResultJson(ResultJson::InvalidWriterState);
    if (stackDepth == 0)
    {
        if (rootWritten)
            return ResultJson(ResultJson::InvalidWriterState);
        return ResultJson(true);
    }

    JsonWriterStack& scope = stackStorage[stackDepth - 1];
    if (scope.state == JsonWriter_ObjectNeedValue)
    {
        return ResultJson(true);
    }
    if (scope.state == JsonWriter_ArrayNeedValueOrEnd)
    {
        if (scope.numChildren != 0)
            SC_TRY(writerAppendByte(outputStorage, used, ','));
        SC_TRY(appendPrettyNewline(stackDepth));
        return ResultJson(true);
    }
    return ResultJson(ResultJson::InvalidWriterState);
}

void SC::JsonWriter::endValue()
{
    if (stackDepth == 0)
    {
        rootWritten = true;
        return;
    }

    JsonWriterStack& scope = stackStorage[stackDepth - 1];
    scope.numChildren += 1;
    if (scope.state == JsonWriter_ObjectNeedValue)
        scope.state = JsonWriter_ObjectNeedKeyOrEnd;
}

SC::ResultJson SC::JsonWriter::scalar(StringSpan text)
{
    const Checkpoint restore = checkpoint();
    ResultJson       result  = beginValue();
    if (not result)
    {
        rollback(restore);
        return result;
    }
    result = writerAppendView(outputStorage, used, text);
    if (not result)
    {
        rollback(restore);
        return result;
    }
    endValue();
    return ResultJson(true);
}

SC::ResultJson SC::JsonWriter::beginObject()
{
    const Checkpoint restore = checkpoint();
    ResultJson       result  = beginValue();
    if (not result)
    {
        rollback(restore);
        return result;
    }
    if (stackDepth >= stackStorage.sizeInElements())
    {
        rollback(restore);
        ResultJson capacity(ResultJson::OutOfNestingStorage, used, 0, stackDepth);
        capacity.requiredDepth = stackDepth + 1;
        return capacity;
    }
    result = writerAppendByte(outputStorage, used, '{');
    if (not result)
    {
        rollback(restore);
        return result;
    }

    JsonWriterStack& scope = stackStorage[stackDepth++];
    scope                  = {};
    scope.state            = JsonWriter_ObjectNeedKeyOrEnd;
    return ResultJson(true);
}

SC::ResultJson SC::JsonWriter::endObject()
{
    const Checkpoint restore = checkpoint();
    if (not initialized or stackDepth == 0)
        return ResultJson(ResultJson::InvalidWriterState);
    JsonWriterStack& scope = stackStorage[stackDepth - 1];
    if (scope.state != JsonWriter_ObjectNeedKeyOrEnd)
        return ResultJson(ResultJson::InvalidWriterState);
    if (pretty and scope.numChildren != 0)
    {
        ResultJson result = appendPrettyNewline(stackDepth - 1);
        if (not result)
        {
            rollback(restore);
            return result;
        }
    }
    ResultJson result = writerAppendByte(outputStorage, used, '}');
    if (not result)
    {
        rollback(restore);
        return result;
    }
    stackDepth -= 1;
    endValue();
    return ResultJson(true);
}

SC::ResultJson SC::JsonWriter::beginArray()
{
    const Checkpoint restore = checkpoint();
    ResultJson       result  = beginValue();
    if (not result)
    {
        rollback(restore);
        return result;
    }
    if (stackDepth >= stackStorage.sizeInElements())
    {
        rollback(restore);
        ResultJson capacity(ResultJson::OutOfNestingStorage, used, 0, stackDepth);
        capacity.requiredDepth = stackDepth + 1;
        return capacity;
    }
    result = writerAppendByte(outputStorage, used, '[');
    if (not result)
    {
        rollback(restore);
        return result;
    }

    JsonWriterStack& scope = stackStorage[stackDepth++];
    scope                  = {};
    scope.state            = JsonWriter_ArrayNeedValueOrEnd;
    return ResultJson(true);
}

SC::ResultJson SC::JsonWriter::endArray()
{
    const Checkpoint restore = checkpoint();
    if (not initialized or stackDepth == 0)
        return ResultJson(ResultJson::InvalidWriterState);
    JsonWriterStack& scope = stackStorage[stackDepth - 1];
    if (scope.state != JsonWriter_ArrayNeedValueOrEnd)
        return ResultJson(ResultJson::InvalidWriterState);
    if (pretty and scope.numChildren != 0)
    {
        ResultJson result = appendPrettyNewline(stackDepth - 1);
        if (not result)
        {
            rollback(restore);
            return result;
        }
    }
    ResultJson result = writerAppendByte(outputStorage, used, ']');
    if (not result)
    {
        rollback(restore);
        return result;
    }
    stackDepth -= 1;
    endValue();
    return ResultJson(true);
}

SC::ResultJson SC::JsonWriter::key(StringSpan value)
{
    const Checkpoint restore = checkpoint();
    if (not initialized or stackDepth == 0)
        return ResultJson(ResultJson::InvalidWriterState);
    JsonWriterStack& scope = stackStorage[stackDepth - 1];
    if (scope.state != JsonWriter_ObjectNeedKeyOrEnd)
        return ResultJson(ResultJson::InvalidWriterState);

    if (scope.numChildren != 0)
    {
        ResultJson result = writerAppendByte(outputStorage, used, ',');
        if (not result)
        {
            rollback(restore);
            return result;
        }
    }
    ResultJson result = appendPrettyNewline(stackDepth);
    if (not result)
    {
        rollback(restore);
        return result;
    }
    result = writerAppendEscapedString(outputStorage, used, value);
    if (not result)
    {
        rollback(restore);
        return result;
    }
    result = writerAppendByte(outputStorage, used, ':');
    if (not result)
    {
        rollback(restore);
        return result;
    }
    if (pretty)
    {
        result = writerAppendByte(outputStorage, used, ' ');
        if (not result)
        {
            rollback(restore);
            return result;
        }
    }
    scope.state = JsonWriter_ObjectNeedValue;
    return ResultJson(true);
}

SC::ResultJson SC::JsonWriter::string(StringSpan value)
{
    const Checkpoint restore = checkpoint();
    ResultJson       result  = beginValue();
    if (not result)
    {
        rollback(restore);
        return result;
    }
    result = writerAppendEscapedString(outputStorage, used, value);
    if (not result)
    {
        rollback(restore);
        return result;
    }
    endValue();
    return ResultJson(true);
}

SC::ResultJson SC::JsonWriter::int64(int64_t value)
{
    const Checkpoint restore = checkpoint();
    ResultJson       result  = beginValue();
    if (not result)
    {
        rollback(restore);
        return result;
    }
    if (value < 0)
    {
        result = writerAppendByte(outputStorage, used, '-');
        if (not result)
        {
            rollback(restore);
            return result;
        }
        const uint64_t magnitude = (~static_cast<uint64_t>(value)) + 1;
        result                   = writerAppendUInt64(outputStorage, used, magnitude);
    }
    else
    {
        result = writerAppendUInt64(outputStorage, used, static_cast<uint64_t>(value));
    }
    if (not result)
    {
        rollback(restore);
        return result;
    }
    endValue();
    return ResultJson(true);
}

SC::ResultJson SC::JsonWriter::uint64(uint64_t value)
{
    const Checkpoint restore = checkpoint();
    ResultJson       result  = beginValue();
    if (not result)
    {
        rollback(restore);
        return result;
    }
    result = writerAppendUInt64(outputStorage, used, value);
    if (not result)
    {
        rollback(restore);
        return result;
    }
    endValue();
    return ResultJson(true);
}

SC::ResultJson SC::JsonWriter::number(StringSpan value)
{
    SC_TRY(validateJsonNumberLexeme(value));
    return scalar(value);
}

SC::ResultJson SC::JsonWriter::doubleValue(double value)
{
    const Checkpoint restore = checkpoint();
    ResultJson       result  = beginValue();
    if (not result)
    {
        rollback(restore);
        return result;
    }
    result = writerAppendDouble(outputStorage, used, value);
    if (not result)
    {
        rollback(restore);
        return result;
    }
    endValue();
    return ResultJson(true);
}

SC::ResultJson SC::JsonWriter::boolean(bool value)
{
    if (value)
        return scalar("true");
    return scalar("false");
}

SC::ResultJson SC::JsonWriter::nullValue() { return scalar("null"); }
