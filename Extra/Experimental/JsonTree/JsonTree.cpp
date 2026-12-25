// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "JsonTree.h"
#include "../../../Libraries/Json/JsonInternal.h"
#include "JsonTreeInternal.h"

bool SC::JsonTreeIterator::next(JsonValueRef& value)
{
    if (tree == nullptr or nextIndex == JsonValueRef::InvalidIndex)
        return false;
    if (nextIndex >= tree->nodesUsed)
        return false;
    const JsonTreeNode& node = tree->nodeStorage[nextIndex];
    nextIndex                = node.nextSibling;
    if (node.isRemoved())
        return next(value);
    value = tree->makeValueRef(static_cast<uint32_t>(&node - tree->nodeStorage.data()));
    return true;
}

namespace
{

template <typename T>
void copyOverlapSafe(SC::Span<T> destination, SC::Span<T> source, SC::size_t count)
{
    if (count == 0 or destination.data() == source.data())
        return;
    if (destination.data() > source.data() and destination.data() < source.data() + count)
    {
        for (SC::size_t idx = count; idx > 0; --idx)
            destination[idx - 1] = source[idx - 1];
    }
    else
    {
        for (SC::size_t idx = 0; idx < count; ++idx)
            destination[idx] = source[idx];
    }
}

} // namespace

SC::JsonValue SC::JsonValue::object()
{
    JsonValue value;
    value.kind = Kind_Object;
    return value;
}

SC::JsonValue SC::JsonValue::array()
{
    JsonValue value;
    value.kind = Kind_Array;
    return value;
}

SC::JsonValue SC::JsonValue::string(StringSpan stringValue)
{
    JsonValue value;
    value.kind                = Kind_String;
    value.payload.stringValue = stringValue;
    return value;
}

SC::JsonValue SC::JsonValue::int64(int64_t intValue)
{
    JsonValue value;
    value.kind             = Kind_Int64;
    value.payload.intValue = intValue;
    return value;
}

SC::JsonValue SC::JsonValue::uint64(uint64_t uintValue)
{
    JsonValue value;
    value.kind              = Kind_UInt64;
    value.payload.uintValue = uintValue;
    return value;
}

SC::JsonValue SC::JsonValue::doubleValue(double valueDouble)
{
    JsonValue value;
    value.kind                = Kind_Double;
    value.payload.doubleValue = valueDouble;
    return value;
}

SC::JsonValue SC::JsonValue::boolean(bool boolValue)
{
    JsonValue value;
    value.kind              = Kind_Bool;
    value.payload.boolValue = boolValue;
    return value;
}

SC::JsonValue SC::JsonValue::nullValue()
{
    JsonValue value;
    value.kind = Kind_Null;
    return value;
}

SC::JsonValue SC::JsonValue::rawNumber(StringSpan numberValue)
{
    JsonValue value;
    value.kind                = Kind_RawNumber;
    value.payload.stringValue = numberValue;
    return value;
}

SC::JsonValueType SC::JsonValue::type() const
{
    switch (kind)
    {
    case Kind_Object: return JsonValue_Object;
    case Kind_Array: return JsonValue_Array;
    case Kind_String: return JsonValue_String;
    case Kind_Int64:
    case Kind_UInt64:
    case Kind_Double:
    case Kind_RawNumber: return JsonValue_Number;
    case Kind_Bool: return JsonValue_Bool;
    case Kind_Null: return JsonValue_Null;
    case Kind_Invalid: break;
    }
    return JsonValue_Invalid;
}

SC::ResultJsonTree SC::JsonTree::init(Span<JsonTreeNode> nodes, Span<char> strings)
{
    nodeStorage   = nodes;
    stringStorage = strings;
    initialized   = true;
    clear();
    if (nodeStorage.empty())
        return ResultJsonTree(ResultJsonTree::InvalidTreeState);
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::moveNodeStorage(Span<JsonTreeNode> nodes)
{
    if (not initialized or nodes.sizeInElements() < nodesUsed or (nodes.data() == nullptr and nodesUsed != 0))
        return makeCapacityError(ResultJsonTree::OutOfNodeStorage, nodesUsed, 0);
    copyOverlapSafe<JsonTreeNode>(nodes, nodeStorage, nodesUsed);
    nodeStorage = nodes;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::moveStringStorage(Span<char> strings)
{
    if (not initialized or strings.sizeInElements() < stringsUsed or (strings.data() == nullptr and stringsUsed != 0))
        return makeCapacityError(ResultJsonTree::OutOfStringStorage, 0, stringsUsed);
    copyOverlapSafe<char>(strings, stringStorage, stringsUsed);
    stringStorage = strings;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::moveStorage(Span<JsonTreeNode> nodes, Span<char> strings)
{
    if (not initialized)
        return ResultJsonTree(ResultJsonTree::InvalidTreeState);
    if (nodes.sizeInElements() < nodesUsed or (nodes.data() == nullptr and nodesUsed != 0))
        return makeCapacityError(ResultJsonTree::OutOfNodeStorage, nodesUsed, 0);
    if (strings.sizeInElements() < stringsUsed or (strings.data() == nullptr and stringsUsed != 0))
        return makeCapacityError(ResultJsonTree::OutOfStringStorage, 0, stringsUsed);
    copyOverlapSafe<JsonTreeNode>(nodes, nodeStorage, nodesUsed);
    copyOverlapSafe<char>(strings, stringStorage, stringsUsed);
    nodeStorage   = nodes;
    stringStorage = strings;
    return ResultJsonTree(true);
}

void SC::JsonTree::clear()
{
    nodesUsed   = 0;
    stringsUsed = 0;
    rootIndex   = JsonValueRef::InvalidIndex;
}

SC::ResultJsonTree SC::JsonTree::compactStrings()
{
    if (not initialized)
        return ResultJsonTree(ResultJsonTree::InvalidTreeState);

    char* data = stringStorage.data();
    if (data == nullptr and stringsUsed != 0)
        return ResultJsonTree(ResultJsonTree::InvalidTreeState);

    size_t writeOffset  = 0;
    auto   compactSlice = [&](uint32_t& start, uint32_t size) -> ResultJsonTree
    {
        if (start > stringsUsed or size > stringsUsed - start)
            return ResultJsonTree(ResultJson::InvalidValue);
        if (writeOffset > MaxU32 or size > MaxU32 - writeOffset)
            return ResultJsonTree(ResultJson::DocumentTooLarge);
        for (size_t idx = 0; idx < size; ++idx)
            data[writeOffset + idx] = data[static_cast<size_t>(start) + idx];
        start = static_cast<uint32_t>(writeOffset);
        writeOffset += size;
        return ResultJsonTree(true);
    };

    // Nodes can be reused after removal, so node order does not imply string
    // allocation order. Process live slices by their original offset to ensure
    // that moving one slice towards the front never overwrites an unread slice.
    const size_t originalStringsUsed = stringsUsed;
    size_t       searchOffset        = 0;
    while (searchOffset <= originalStringsUsed)
    {
        size_t nextOffset = originalStringsUsed + 1;
        for (size_t idx = 0; idx < nodesUsed; ++idx)
        {
            const JsonTreeNode& node = nodeStorage[idx];
            if (node.isRemoved())
                continue;
            if (node.hasKey() and node.keyStart >= searchOffset and node.keyStart < nextOffset)
                nextOffset = node.keyStart;
            if ((node.type == JsonValue_String or node.type == JsonValue_Number) and node.valueStart >= searchOffset and
                node.valueStart < nextOffset)
                nextOffset = node.valueStart;
        }
        if (nextOffset > originalStringsUsed)
            break;

        // Multiple empty strings can share an offset, so update every slice at
        // this offset before advancing the search.
        for (size_t idx = 0; idx < nodesUsed; ++idx)
        {
            JsonTreeNode& node = nodeStorage[idx];
            if (node.isRemoved())
                continue;
            if (node.hasKey() and node.keyStart == nextOffset)
                SC_TRY(compactSlice(node.keyStart, node.keySize));
            if ((node.type == JsonValue_String or node.type == JsonValue_Number) and node.valueStart == nextOffset)
                SC_TRY(compactSlice(node.valueStart, node.valueSize));
        }
        searchOffset = nextOffset + 1;
    }

    stringsUsed = writeOffset;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::validateValue(JsonValueRef value, JsonTreeNode*& node)
{
    if (not initialized or not value.isValid() or value.index >= nodesUsed)
        return ResultJsonTree(ResultJson::InvalidValue);
    node = &nodeStorage[value.index];
    if (node->isRemoved() or node->type == JsonValue_Invalid or node->generation != value.generation)
        return ResultJsonTree(ResultJson::InvalidValue);
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::validateValue(JsonValueRef value, const JsonTreeNode*& node) const
{
    if (not initialized or not value.isValid() or value.index >= nodesUsed)
        return ResultJsonTree(ResultJson::InvalidValue);
    node = &nodeStorage[value.index];
    if (node->isRemoved() or node->type == JsonValue_Invalid or node->generation != value.generation)
        return ResultJsonTree(ResultJson::InvalidValue);
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::allocateNode(JsonValueType type, uint32_t parent, uint32_t& index)
{
    if (not initialized)
        return ResultJsonTree(ResultJsonTree::InvalidTreeState);
    index = JsonValueRef::InvalidIndex;
    for (size_t candidate = 0; candidate < nodesUsed; ++candidate)
    {
        if (nodeStorage[candidate].isRemoved())
        {
            index = static_cast<uint32_t>(candidate);
            break;
        }
    }
    if (index == JsonValueRef::InvalidIndex)
    {
        if (nodesUsed > MaxU32)
            return ResultJsonTree(ResultJson::DocumentTooLarge);
        if (lastGeneration == MaxU32)
            return ResultJsonTree(ResultJson::DocumentTooLarge);
        if (nodesUsed >= nodeStorage.sizeInElements())
            return makeCapacityError(ResultJsonTree::OutOfNodeStorage, nodesUsed + 1, 0);
        index = static_cast<uint32_t>(nodesUsed++);
    }

    if (lastGeneration == MaxU32)
        return ResultJsonTree(ResultJson::DocumentTooLarge);
    lastGeneration += 1;

    JsonTreeNode& node = nodeStorage[index];
    node               = {};
    node.type          = type;
    node.generation    = lastGeneration;
    node.parent        = parent;
    return ResultJsonTree(true);
}

SC::JsonValueRef SC::JsonTree::makeValueRef(uint32_t index) const
{
    JsonValueRef value;
    value.index = index;
    if (index < nodesUsed)
        value.generation = nodeStorage[index].generation;
    return value;
}

SC::ResultJsonTree SC::JsonTree::copyString(StringSpan value, uint32_t& start, uint32_t& size)
{
    SC_TRY(validateLogicalString(value));
    if (stringsUsed > MaxU32 or value.sizeInBytes() > MaxU32 - stringsUsed)
        return ResultJsonTree(ResultJson::DocumentTooLarge);

    const size_t required = stringsUsed + value.sizeInBytes();
    if (required > stringStorage.sizeInElements())
        return makeCapacityError(ResultJsonTree::OutOfStringStorage, 0, required);
    char* data = stringStorage.data();
    if (data == nullptr and required != 0)
        return makeCapacityError(ResultJsonTree::OutOfStringStorage, 0, required);

    start             = static_cast<uint32_t>(stringsUsed);
    size              = static_cast<uint32_t>(value.sizeInBytes());
    const char* bytes = value.bytesWithoutTerminator();
    for (size_t idx = 0; idx < value.sizeInBytes(); ++idx)
        data[stringsUsed + idx] = bytes[idx];
    stringsUsed = required;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::copyDouble(double value, uint32_t& start, uint32_t& size)
{
    char   buffer[32];
    size_t used = 0;
    SC_TRY(writerAppendDouble(buffer, used, value));
    return copyString(StringSpan({buffer, used}, false, StringEncoding::Ascii), start, size);
}

SC::ResultJsonTree SC::JsonTree::copyInt64(int64_t value, uint32_t& start, uint32_t& size)
{
    char   buffer[32];
    size_t used = 0;
    if (value < 0)
    {
        SC_TRY(writerAppendByte(buffer, used, '-'));
        const uint64_t magnitude = (~static_cast<uint64_t>(value)) + 1;
        SC_TRY(writerAppendUInt64(buffer, used, magnitude));
    }
    else
    {
        SC_TRY(writerAppendUInt64(buffer, used, static_cast<uint64_t>(value)));
    }
    return copyString(StringSpan({buffer, used}, false, StringEncoding::Ascii), start, size);
}

SC::ResultJsonTree SC::JsonTree::copyUInt64(uint64_t value, uint32_t& start, uint32_t& size)
{
    char   buffer[32];
    size_t used = 0;
    SC_TRY(writerAppendUInt64(buffer, used, value));
    return copyString(StringSpan({buffer, used}, false, StringEncoding::Ascii), start, size);
}

SC::ResultJsonTree SC::JsonTree::copyRawNumber(StringSpan value, uint32_t& start, uint32_t& size)
{
    SC_TRY(validateJsonNumberLexeme(value));
    return copyString(value, start, size);
}

SC::ResultJsonTree SC::JsonTree::copyJsonString(StringSpan raw, bool hasEscapes, uint32_t& start, uint32_t& size)
{
    if (not hasEscapes)
        return copyString(raw, start, size);

    if (stringsUsed > MaxU32 or raw.sizeInBytes() > MaxU32 - stringsUsed)
        return ResultJsonTree(ResultJson::DocumentTooLarge);

    const size_t required = stringsUsed + raw.sizeInBytes();
    if (required > stringStorage.sizeInElements())
        return makeCapacityError(ResultJsonTree::OutOfStringStorage, 0, required);
    char* data = stringStorage.data();
    if (data == nullptr and required != 0)
        return makeCapacityError(ResultJsonTree::OutOfStringStorage, 0, required);

    StringSpan unescaped;
    SC_TRY(unescapeSpan(raw, Span<char>(data + stringsUsed, raw.sizeInBytes()), unescaped));
    start       = static_cast<uint32_t>(stringsUsed);
    size        = static_cast<uint32_t>(unescaped.sizeInBytes());
    stringsUsed = stringsUsed + unescaped.sizeInBytes();
    return ResultJsonTree(true);
}

SC::StringSpan SC::JsonTree::stringSlice(uint32_t start, uint32_t size) const
{
    const char* data = stringStorage.data();
    if (data == nullptr and size != 0)
        return {};
    return StringSpan({data + start, size}, false, StringEncoding::Utf8);
}

SC::ResultJsonTree SC::JsonTree::appendChild(uint32_t parent, uint32_t child)
{
    if (parent == JsonValueRef::InvalidIndex)
        return ResultJsonTree(true);
    if (parent >= nodesUsed or child >= nodesUsed)
        return ResultJsonTree(ResultJsonTree::InvalidParent);
    JsonTreeNode& parentNode = nodeStorage[parent];
    JsonTreeNode& childNode  = nodeStorage[child];
    if (parentNode.type != JsonValue_Object and parentNode.type != JsonValue_Array)
        return ResultJsonTree(ResultJson::WrongTokenType);
    SC_TRY(bumpStructureVersion(parentNode));
    childNode.parent      = parent;
    childNode.nextSibling = JsonValueRef::InvalidIndex;
    if (parentNode.firstChild == JsonValueRef::InvalidIndex)
    {
        parentNode.firstChild = child;
        parentNode.lastChild  = child;
    }
    else
    {
        nodeStorage[parentNode.lastChild].nextSibling = child;
        parentNode.lastChild                          = child;
    }
    parentNode.numChildren += 1;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::insertChildAt(uint32_t parent, uint32_t child, size_t index)
{
    if (parent >= nodesUsed or child >= nodesUsed)
        return ResultJsonTree(ResultJsonTree::InvalidParent);
    JsonTreeNode& parentNode = nodeStorage[parent];
    if (parentNode.type != JsonValue_Array)
        return ResultJsonTree(ResultJson::WrongTokenType);
    if (index > parentNode.numChildren)
        return ResultJsonTree(ResultJson::PathNotFound);
    if (index == parentNode.numChildren)
        return appendChild(parent, child);

    uint32_t previous = JsonValueRef::InvalidIndex;
    uint32_t current  = parentNode.firstChild;
    for (size_t idx = 0; idx < index; ++idx)
    {
        previous = current;
        current  = nodeStorage[current].nextSibling;
    }
    if (current == JsonValueRef::InvalidIndex)
        return ResultJsonTree(ResultJson::InvalidValue);

    SC_TRY(bumpStructureVersion(parentNode));
    JsonTreeNode& childNode = nodeStorage[child];
    childNode.parent        = parent;
    childNode.nextSibling   = current;
    if (previous == JsonValueRef::InvalidIndex)
        parentNode.firstChild = child;
    else
        nodeStorage[previous].nextSibling = child;
    parentNode.numChildren += 1;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::replaceChild(uint32_t parent, uint32_t oldChild, uint32_t newChild)
{
    if (parent >= nodesUsed or oldChild >= nodesUsed or newChild >= nodesUsed)
        return ResultJsonTree(ResultJsonTree::InvalidParent);

    JsonTreeNode& parentNode = nodeStorage[parent];
    uint32_t      previous   = JsonValueRef::InvalidIndex;
    uint32_t      current    = parentNode.firstChild;
    while (current != JsonValueRef::InvalidIndex)
    {
        if (current == oldChild)
            break;
        previous = current;
        current  = nodeStorage[current].nextSibling;
    }
    if (current != oldChild)
        return ResultJsonTree(ResultJsonTree::InvalidParent);

    SC_TRY(bumpStructureVersion(parentNode));
    JsonTreeNode& oldNode = nodeStorage[oldChild];
    JsonTreeNode& newNode = nodeStorage[newChild];
    newNode.parent        = parent;
    newNode.nextSibling   = oldNode.nextSibling;
    if (previous == JsonValueRef::InvalidIndex)
        parentNode.firstChild = newChild;
    else
        nodeStorage[previous].nextSibling = newChild;
    if (parentNode.lastChild == oldChild)
        parentNode.lastChild = newChild;
    oldNode.parent      = JsonValueRef::InvalidIndex;
    oldNode.nextSibling = JsonValueRef::InvalidIndex;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::unlinkFromParent(uint32_t index)
{
    if (index >= nodesUsed)
        return ResultJsonTree(ResultJson::InvalidValue);
    JsonTreeNode& node = nodeStorage[index];
    if (node.parent == JsonValueRef::InvalidIndex)
        return ResultJsonTree(ResultJsonTree::InvalidOperation);
    if (node.parent >= nodesUsed)
        return ResultJsonTree(ResultJsonTree::InvalidParent);

    JsonTreeNode& parent   = nodeStorage[node.parent];
    uint32_t      previous = JsonValueRef::InvalidIndex;
    uint32_t      current  = parent.firstChild;
    while (current != JsonValueRef::InvalidIndex)
    {
        if (current == index)
            break;
        previous = current;
        current  = nodeStorage[current].nextSibling;
    }
    if (current != index)
        return ResultJsonTree(ResultJsonTree::InvalidParent);

    SC_TRY(bumpStructureVersion(parent));
    if (previous == JsonValueRef::InvalidIndex)
        parent.firstChild = node.nextSibling;
    else
        nodeStorage[previous].nextSibling = node.nextSibling;
    if (parent.lastChild == index)
        parent.lastChild = previous;
    if (parent.numChildren != 0)
        parent.numChildren -= 1;
    node.nextSibling = JsonValueRef::InvalidIndex;
    node.parent      = JsonValueRef::InvalidIndex;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::bumpStructureVersion(JsonTreeNode& node)
{
    if (node.payload == MaxU64)
        return ResultJsonTree(ResultJson::DocumentTooLarge);
    node.payload += 1;
    return ResultJsonTree(true);
}

void SC::JsonTree::tombstoneSubtree(uint32_t index)
{
    if (index >= nodesUsed)
        return;
    JsonTreeNode& node  = nodeStorage[index];
    uint32_t      child = node.firstChild;
    while (child != JsonValueRef::InvalidIndex)
    {
        const uint32_t next = nodeStorage[child].nextSibling;
        tombstoneSubtree(child);
        child = next;
    }
    node.flags |= JsonTreeNode::Flag_Removed;
    node.type        = JsonValue_Invalid;
    node.firstChild  = JsonValueRef::InvalidIndex;
    node.lastChild   = JsonValueRef::InvalidIndex;
    node.nextSibling = JsonValueRef::InvalidIndex;
    node.numChildren = 0;
}

SC::ResultJsonTree SC::JsonTree::replaceValue(uint32_t index, JsonValueType type)
{
    if (index >= nodesUsed)
        return ResultJsonTree(ResultJson::InvalidValue);
    JsonTreeNode&  node             = nodeStorage[index];
    const bool     oldContainer     = node.type == JsonValue_Object or node.type == JsonValue_Array;
    const bool     newContainer     = type == JsonValue_Object or type == JsonValue_Array;
    const uint64_t structureVersion = node.payload;
    if (oldContainer and newContainer and node.payload == MaxU64)
        return ResultJsonTree(ResultJson::DocumentTooLarge);

    uint32_t child = node.firstChild;
    while (child != JsonValueRef::InvalidIndex)
    {
        const uint32_t next = nodeStorage[child].nextSibling;
        tombstoneSubtree(child);
        child = next;
    }

    const uint8_t  keyFlags    = node.flags & JsonTreeNode::Flag_HasKey;
    const uint32_t generation  = node.generation;
    const uint32_t parent      = node.parent;
    const uint32_t keyStart    = node.keyStart;
    const uint32_t keySize     = node.keySize;
    const uint32_t nextSibling = node.nextSibling;
    node                       = {};
    node.type                  = type;
    node.flags                 = keyFlags;
    node.generation            = generation;
    node.parent                = parent;
    node.keyStart              = keyStart;
    node.keySize               = keySize;
    node.nextSibling           = nextSibling;
    if (newContainer)
        node.payload = oldContainer ? structureVersion + 1 : 1;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::replaceWithString(uint32_t index, JsonValueType type, uint32_t start, uint32_t size)
{
    SC_TRY(replaceValue(index, type));
    JsonTreeNode& node = nodeStorage[index];
    node.valueStart    = start;
    node.valueSize     = size;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::root(JsonValueRef& root) const
{
    if (rootIndex == JsonValueRef::InvalidIndex)
        return ResultJsonTree(ResultJson::InvalidValue);
    root = makeValueRef(rootIndex);
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::typeOf(JsonValueRef value, JsonValueType& type) const
{
    const JsonTreeNode* node;
    SC_TRY(validateValue(value, node));
    type = node->type;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::children(JsonValueRef parent, JsonTreeIterator& iterator) const
{
    const JsonTreeNode* node;
    SC_TRY(validateValue(parent, node));
    if (node->type != JsonValue_Object and node->type != JsonValue_Array)
        return ResultJsonTree(ResultJson::WrongTokenType);
    iterator.tree      = this;
    iterator.nextIndex = node->firstChild;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::key(JsonValueRef value, StringSpan& key) const
{
    const JsonTreeNode* node;
    SC_TRY(validateValue(value, node));
    if (not node->hasKey())
        return ResultJsonTree(ResultJson::WrongTokenType);
    key = stringSlice(node->keyStart, node->keySize);
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::asString(JsonValueRef value, StringSpan& valueString) const
{
    const JsonTreeNode* node;
    SC_TRY(validateValue(value, node));
    if (node->type != JsonValue_String)
        return ResultJsonTree(ResultJson::WrongTokenType);
    valueString = stringSlice(node->valueStart, node->valueSize);
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::rawNumber(JsonValueRef value, StringSpan& number) const
{
    const JsonTreeNode* node;
    SC_TRY(validateValue(value, node));
    if (node->type != JsonValue_Number)
        return ResultJsonTree(ResultJson::WrongTokenType);
    number = stringSlice(node->valueStart, node->valueSize);
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::asInt64(JsonValueRef value, int64_t& valueInt) const
{
    const JsonTreeNode* node;
    SC_TRY(validateValue(value, node));
    if (node->type != JsonValue_Number)
        return ResultJsonTree(ResultJson::WrongTokenType);
    const StringSpan text = stringSlice(node->valueStart, node->valueSize);
    if (not isIntegerLexeme(text))
        return ResultJsonTree(ResultJson::WrongTokenType);
    bool   negative = false;
    size_t start    = 0;
    if (text.bytesWithoutTerminator()[0] == '-')
    {
        negative = true;
        start    = 1;
    }
    StringSpan digits({text.bytesWithoutTerminator() + start, text.sizeInBytes() - start}, false,
                      StringEncoding::Ascii);
    uint64_t   parsed = 0;
    if (not parseUnsigned(digits, parsed))
        return ResultJsonTree(ResultJson::IntegerOverflow);
    constexpr uint64_t int64Max = static_cast<uint64_t>((~static_cast<uint64_t>(0)) >> 1);
    if (negative)
    {
        if (parsed > int64Max + 1)
            return ResultJsonTree(ResultJson::IntegerOverflow);
        if (parsed == int64Max + 1)
            valueInt = static_cast<int64_t>(static_cast<uint64_t>(1) << 63);
        else
            valueInt = -static_cast<int64_t>(parsed);
    }
    else
    {
        if (parsed > int64Max)
            return ResultJsonTree(ResultJson::IntegerOverflow);
        valueInt = static_cast<int64_t>(parsed);
    }
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::asUInt64(JsonValueRef value, uint64_t& valueUInt) const
{
    const JsonTreeNode* node;
    SC_TRY(validateValue(value, node));
    if (node->type != JsonValue_Number)
        return ResultJsonTree(ResultJson::WrongTokenType);
    const StringSpan text = stringSlice(node->valueStart, node->valueSize);
    if (not isIntegerLexeme(text) or (text.sizeInBytes() > 0 and text.bytesWithoutTerminator()[0] == '-'))
        return ResultJsonTree(ResultJson::WrongTokenType);
    if (not parseUnsigned(text, valueUInt))
        return ResultJsonTree(ResultJson::IntegerOverflow);
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::asDouble(JsonValueRef value, double& valueDouble) const
{
    const JsonTreeNode* node;
    SC_TRY(validateValue(value, node));
    if (node->type != JsonValue_Number)
        return ResultJsonTree(ResultJson::WrongTokenType);
    return parseDoubleLexeme(stringSlice(node->valueStart, node->valueSize), valueDouble);
}

SC::ResultJsonTree SC::JsonTree::asBool(JsonValueRef value, bool& valueBool) const
{
    const JsonTreeNode* node;
    SC_TRY(validateValue(value, node));
    if (node->type != JsonValue_Bool)
        return ResultJsonTree(ResultJson::WrongTokenType);
    valueBool = node->payload != 0;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::isNull(JsonValueRef value) const
{
    const JsonTreeNode* node;
    SC_TRY(validateValue(value, node));
    if (node->type != JsonValue_Null)
        return ResultJsonTree(ResultJson::WrongTokenType);
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::find(JsonValueRef object, StringSpan key, JsonValueRef& value) const
{
    SC_TRY(validateLogicalString(key));
    const JsonTreeNode* node;
    SC_TRY(validateValue(object, node));
    if (node->type != JsonValue_Object)
        return ResultJsonTree(ResultJson::WrongTokenType);
    uint32_t child = node->firstChild;
    while (child != JsonValueRef::InvalidIndex)
    {
        const JsonTreeNode& childNode = nodeStorage[child];
        if (not childNode.isRemoved() and childNode.hasKey() and
            stringEqualsView(stringSlice(childNode.keyStart, childNode.keySize), key))
        {
            value = makeValueRef(child);
            return ResultJsonTree(true);
        }
        child = childNode.nextSibling;
    }
    return ResultJsonTree(ResultJson::PathNotFound);
}

SC::ResultJsonTree SC::JsonTree::at(JsonValueRef array, size_t index, JsonValueRef& value) const
{
    const JsonTreeNode* node;
    SC_TRY(validateValue(array, node));
    if (node->type != JsonValue_Array)
        return ResultJsonTree(ResultJson::WrongTokenType);
    if (index >= node->numChildren)
        return ResultJsonTree(ResultJson::PathNotFound);
    uint32_t child = node->firstChild;
    for (size_t idx = 0; idx < index; ++idx)
        child = nodeStorage[child].nextSibling;
    if (child == JsonValueRef::InvalidIndex)
        return ResultJsonTree(ResultJson::InvalidValue);
    value = makeValueRef(child);
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::findPath(StringSpan path, JsonValueRef& value) const
{
    return findPath(path, {}, value);
}

SC::ResultJsonTree SC::JsonTree::findPath(JsonValueRef from, StringSpan path, JsonValueRef& value) const
{
    return findPath(from, path, {}, value);
}

SC::ResultJsonTree SC::JsonTree::findPath(StringSpan path, Span<const int64_t> indexes, JsonValueRef& value) const
{
    JsonValueRef rootValue;
    SC_TRY(root(rootValue));
    return findPath(rootValue, path, indexes, value);
}

SC::ResultJsonTree SC::JsonTree::findPath(JsonValueRef from, StringSpan path, Span<const int64_t> indexes,
                                          JsonValueRef& value) const
{
    if (path.isEmpty())
        return ResultJsonTree(ResultJson::InvalidPath);
    JsonValueRef current = from;
    const char*  bytes   = path.bytesWithoutTerminator();
    size_t       pos     = 0;
    while (pos < path.sizeInBytes())
    {
        if (bytes[pos] == '.')
            return ResultJsonTree(ResultJson::InvalidPath, pos);
        if (isQuotedPathKey(path, pos))
        {
            const size_t start = pos;
            StringSpan   escapedKey;
            SC_TRY(parseQuotedPathKey(path, pos, escapedKey));

            const JsonTreeNode* object;
            SC_TRY(validateValue(current, object));
            if (object->type != JsonValue_Object)
                return ResultJsonTree(ResultJson::PathNotFound, start);
            uint32_t child = object->firstChild;
            bool     found = false;
            while (child != JsonValueRef::InvalidIndex)
            {
                const JsonTreeNode& childNode = nodeStorage[child];
                if (not childNode.isRemoved() and childNode.hasKey() and
                    stringEqualsEscaped(escapedKey, stringSlice(childNode.keyStart, childNode.keySize)))
                {
                    current = makeValueRef(child);
                    found   = true;
                    break;
                }
                child = childNode.nextSibling;
            }
            if (not found)
                return ResultJsonTree(ResultJson::PathNotFound, start);
        }
        else if (bytes[pos] != '[')
        {
            const size_t start = pos;
            while (pos < path.sizeInBytes() and bytes[pos] != '.' and bytes[pos] != '[')
            {
                if (bytes[pos] == '{' or bytes[pos] == '}')
                    return ResultJsonTree(ResultJson::InvalidPath, pos);
                pos += 1;
            }
            if (pos == start)
                return ResultJsonTree(ResultJson::InvalidPath, pos);
            StringSpan     key({bytes + start, pos - start}, false, path.getEncoding());
            JsonValueRef   next;
            ResultJsonTree found = find(current, key, next);
            if (not found)
            {
                if (found.error == ResultJson::PathNotFound)
                    return ResultJsonTree(ResultJson::PathNotFound, start);
                return found;
            }
            current = next;
        }
        while (pos < path.sizeInBytes() and bytes[pos] == '[' and not isQuotedPathKey(path, pos))
        {
            const size_t start = pos + 1;
            pos += 1;
            while (pos < path.sizeInBytes() and bytes[pos] != ']')
                pos += 1;
            if (pos >= path.sizeInBytes())
                return ResultJsonTree(ResultJson::InvalidPath, start);
            StringSpan indexText({bytes + start, pos - start}, false, StringEncoding::Ascii);
            size_t     childIndex = 0;
            SC_TRY(parsePathIndex(indexText, indexes, childIndex));
            JsonValueRef   next;
            ResultJsonTree found = at(current, childIndex, next);
            if (not found)
            {
                if (found.error == ResultJson::PathNotFound)
                    return ResultJsonTree(ResultJson::PathNotFound, start);
                return found;
            }
            current = next;
            pos += 1;
        }
        if (pos < path.sizeInBytes())
        {
            if (isQuotedPathKey(path, pos))
                continue;
            if (bytes[pos] != '.')
                return ResultJsonTree(ResultJson::InvalidPath, pos);
            pos += 1;
            if (pos >= path.sizeInBytes())
                return ResultJsonTree(ResultJson::InvalidPath, pos);
        }
    }
    value = current;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::typeOf(StringSpan path, JsonValueType& type) const { return typeOf(path, {}, type); }

SC::ResultJsonTree SC::JsonTree::typeOf(StringSpan path, Span<const int64_t> indexes, JsonValueType& type) const
{
    JsonValueRef value;
    SC_TRY(findPath(path, indexes, value));
    return typeOf(value, type);
}

SC::ResultJsonTree SC::JsonTree::asString(StringSpan path, StringSpan& valueString) const
{
    return asString(path, {}, valueString);
}

SC::ResultJsonTree SC::JsonTree::asString(StringSpan path, Span<const int64_t> indexes, StringSpan& valueString) const
{
    JsonValueRef value;
    SC_TRY(findPath(path, indexes, value));
    return asString(value, valueString);
}

SC::ResultJsonTree SC::JsonTree::asInt64(StringSpan path, int64_t& valueInt) const
{
    return asInt64(path, {}, valueInt);
}

SC::ResultJsonTree SC::JsonTree::asInt64(StringSpan path, Span<const int64_t> indexes, int64_t& valueInt) const
{
    JsonValueRef value;
    SC_TRY(findPath(path, indexes, value));
    return asInt64(value, valueInt);
}

SC::ResultJsonTree SC::JsonTree::asUInt64(StringSpan path, uint64_t& valueUInt) const
{
    return asUInt64(path, {}, valueUInt);
}

SC::ResultJsonTree SC::JsonTree::asUInt64(StringSpan path, Span<const int64_t> indexes, uint64_t& valueUInt) const
{
    JsonValueRef value;
    SC_TRY(findPath(path, indexes, value));
    return asUInt64(value, valueUInt);
}

SC::ResultJsonTree SC::JsonTree::asDouble(StringSpan path, double& valueDouble) const
{
    return asDouble(path, {}, valueDouble);
}

SC::ResultJsonTree SC::JsonTree::asDouble(StringSpan path, Span<const int64_t> indexes, double& valueDouble) const
{
    JsonValueRef value;
    SC_TRY(findPath(path, indexes, value));
    return asDouble(value, valueDouble);
}

SC::ResultJsonTree SC::JsonTree::asBool(StringSpan path, bool& valueBool) const { return asBool(path, {}, valueBool); }

SC::ResultJsonTree SC::JsonTree::asBool(StringSpan path, Span<const int64_t> indexes, bool& valueBool) const
{
    JsonValueRef value;
    SC_TRY(findPath(path, indexes, value));
    return asBool(value, valueBool);
}

SC::ResultJsonTree SC::JsonTree::isNull(StringSpan path) const { return isNull(path, {}); }

SC::ResultJsonTree SC::JsonTree::isNull(StringSpan path, Span<const int64_t> indexes) const
{
    JsonValueRef value;
    SC_TRY(findPath(path, indexes, value));
    return isNull(value);
}

SC::ResultJsonTree SC::JsonTree::appendMember(JsonValueRef object, StringSpan key, JsonValueRef& value,
                                              JsonValueType type)
{
    JsonTreeNode* parent;
    SC_TRY(validateValue(object, parent));
    if (parent->type != JsonValue_Object)
        return ResultJsonTree(ResultJson::WrongTokenType);

    const size_t   stringCheckpoint = stringsUsed;
    uint32_t       keyStart         = 0;
    uint32_t       keySize          = 0;
    ResultJsonTree copied           = copyString(key, keyStart, keySize);
    if (not copied)
    {
        stringsUsed = stringCheckpoint;
        return copied;
    }

    uint32_t       index     = 0;
    ResultJsonTree allocated = allocateNode(type, object.index, index);
    if (not allocated)
    {
        stringsUsed = stringCheckpoint;
        return allocated;
    }

    JsonTreeNode& node = nodeStorage[index];
    node.flags |= JsonTreeNode::Flag_HasKey;
    node.keyStart = keyStart;
    node.keySize  = keySize;
    SC_TRY(appendChild(object.index, index));
    value = makeValueRef(index);
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::upsert(JsonValueRef object, StringSpan key, JsonValueRef& value, JsonValueType type)
{
    ResultJsonTree found = find(object, key, value);
    if (found)
    {
        return replaceValue(value.index, type);
    }
    if (found.error != ResultJson::PathNotFound)
        return found;
    return appendMember(object, key, value, type);
}

SC::ResultJsonTree SC::JsonTree::appendElement(JsonValueRef array, JsonValueRef& value, JsonValueType type)
{
    JsonTreeNode* parent;
    SC_TRY(validateValue(array, parent));
    if (parent->type != JsonValue_Array)
        return ResultJsonTree(ResultJson::WrongTokenType);
    uint32_t index = 0;
    SC_TRY(allocateNode(type, array.index, index));
    SC_TRY(appendChild(array.index, index));
    value = makeValueRef(index);
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::insertElement(JsonValueRef array, size_t index, JsonValueRef& value,
                                               JsonValueType type)
{
    JsonTreeNode* parent;
    SC_TRY(validateValue(array, parent));
    if (parent->type != JsonValue_Array)
        return ResultJsonTree(ResultJson::WrongTokenType);
    if (index > parent->numChildren)
        return ResultJsonTree(ResultJson::PathNotFound);
    uint32_t nodeIndex = 0;
    SC_TRY(allocateNode(type, JsonValueRef::InvalidIndex, nodeIndex));
    SC_TRY(insertChildAt(array.index, nodeIndex, index));
    value = makeValueRef(nodeIndex);
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::setAt(JsonValueRef array, size_t index, JsonValueRef& value, JsonValueType type)
{
    SC_TRY(at(array, index, value));
    return replaceValue(value.index, type);
}

SC::ResultJsonTree SC::JsonTree::setPayload(JsonValueRef object, StringSpan key, JsonValueType type, uint64_t payload)
{
    JsonValueRef value;
    SC_TRY(upsert(object, key, value, type));
    nodeStorage[value.index].payload = payload;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::appendMemberPayload(JsonValueRef object, StringSpan key, JsonValueType type,
                                                     uint64_t payload)
{
    JsonValueRef value;
    SC_TRY(appendMember(object, key, value, type));
    nodeStorage[value.index].payload = payload;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::appendPayload(JsonValueRef array, JsonValueType type, uint64_t payload)
{
    JsonValueRef value;
    SC_TRY(appendElement(array, value, type));
    nodeStorage[value.index].payload = payload;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::insertPayload(JsonValueRef array, size_t index, JsonValueType type, uint64_t payload)
{
    JsonValueRef value;
    SC_TRY(insertElement(array, index, value, type));
    nodeStorage[value.index].payload = payload;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::setAtPayload(JsonValueRef array, size_t index, JsonValueType type, uint64_t payload)
{
    JsonValueRef value;
    SC_TRY(setAt(array, index, value, type));
    nodeStorage[value.index].payload = payload;
    return ResultJsonTree(true);
}

void SC::JsonTree::discardDetachedValue(JsonValueRef valueRef, size_t nodeCheckpoint, size_t stringCheckpoint)
{
    if (valueRef.isValid())
        tombstoneSubtree(valueRef.index);
    while (nodesUsed > nodeCheckpoint and nodeStorage[nodesUsed - 1].isRemoved())
        nodesUsed -= 1;
    stringsUsed = stringCheckpoint;
}

SC::ResultJsonTree SC::JsonTree::allocateDetachedValue(JsonValue value, StringSpan key, bool hasKey,
                                                       JsonValueRef& valueRef, bool keyHasEscapes)
{
    valueRef                 = {};
    const JsonValueType type = value.type();
    if (type == JsonValue_Invalid)
        return ResultJsonTree(ResultJson::InvalidValue);

    const size_t nodeCheckpoint   = nodesUsed;
    const size_t stringCheckpoint = stringsUsed;
    uint32_t     keyStart         = 0;
    uint32_t     keySize          = 0;
    if (hasKey)
    {
        ResultJsonTree copiedKey =
            keyHasEscapes ? copyJsonString(key, true, keyStart, keySize) : copyString(key, keyStart, keySize);
        if (not copiedKey)
        {
            stringsUsed = stringCheckpoint;
            return copiedKey;
        }
    }

    uint32_t       index     = 0;
    ResultJsonTree allocated = allocateNode(type, JsonValueRef::InvalidIndex, index);
    if (not allocated)
    {
        stringsUsed = stringCheckpoint;
        return allocated;
    }

    valueRef           = makeValueRef(index);
    JsonTreeNode& node = nodeStorage[index];
    if (hasKey)
    {
        node.flags |= JsonTreeNode::Flag_HasKey;
        node.keyStart = keyStart;
        node.keySize  = keySize;
    }

    uint32_t       start  = 0;
    uint32_t       size   = 0;
    ResultJsonTree copied = true;
    switch (value.kind)
    {
    case JsonValue::Kind_Object:
    case JsonValue::Kind_Array:
    case JsonValue::Kind_Null: break;
    case JsonValue::Kind_String: copied = copyString(value.payload.stringValue, start, size); break;
    case JsonValue::Kind_Int64: copied = copyInt64(value.payload.intValue, start, size); break;
    case JsonValue::Kind_UInt64: copied = copyUInt64(value.payload.uintValue, start, size); break;
    case JsonValue::Kind_Double: copied = copyDouble(value.payload.doubleValue, start, size); break;
    case JsonValue::Kind_Bool: node.payload = value.payload.boolValue ? 1 : 0; break;
    case JsonValue::Kind_RawNumber: copied = copyRawNumber(value.payload.stringValue, start, size); break;
    case JsonValue::Kind_Invalid: copied = ResultJsonTree(ResultJson::InvalidValue); break;
    }
    if (not copied)
    {
        discardDetachedValue(valueRef, nodeCheckpoint, stringCheckpoint);
        valueRef = {};
        return copied;
    }
    if (type == JsonValue_String or type == JsonValue_Number)
    {
        node.valueStart = start;
        node.valueSize  = size;
    }
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::replaceWithValue(JsonValueRef valueRef, JsonValue value)
{
    JsonTreeNode* node;
    SC_TRY(validateValue(valueRef, node));

    switch (value.kind)
    {
    case JsonValue::Kind_Object: return replaceValue(valueRef.index, JsonValue_Object);
    case JsonValue::Kind_Array: return replaceValue(valueRef.index, JsonValue_Array);
    case JsonValue::Kind_String:
    case JsonValue::Kind_Int64:
    case JsonValue::Kind_UInt64:
    case JsonValue::Kind_Double:
    case JsonValue::Kind_RawNumber: {
        const size_t   checkpoint = stringsUsed;
        uint32_t       start      = 0;
        uint32_t       size       = 0;
        ResultJsonTree copied     = true;
        switch (value.kind)
        {
        case JsonValue::Kind_String: copied = copyString(value.payload.stringValue, start, size); break;
        case JsonValue::Kind_Int64: copied = copyInt64(value.payload.intValue, start, size); break;
        case JsonValue::Kind_UInt64: copied = copyUInt64(value.payload.uintValue, start, size); break;
        case JsonValue::Kind_Double: copied = copyDouble(value.payload.doubleValue, start, size); break;
        case JsonValue::Kind_RawNumber: copied = copyRawNumber(value.payload.stringValue, start, size); break;
        default: break;
        }
        if (not copied)
        {
            stringsUsed = checkpoint;
            return copied;
        }
        const JsonValueType type     = value.kind == JsonValue::Kind_String ? JsonValue_String : JsonValue_Number;
        ResultJsonTree      replaced = replaceWithString(valueRef.index, type, start, size);
        if (not replaced)
        {
            stringsUsed = checkpoint;
            return replaced;
        }
        return ResultJsonTree(true);
    }
    case JsonValue::Kind_Bool:
        SC_TRY(replaceValue(valueRef.index, JsonValue_Bool));
        nodeStorage[valueRef.index].payload = value.payload.boolValue ? 1 : 0;
        return ResultJsonTree(true);
    case JsonValue::Kind_Null: return replaceValue(valueRef.index, JsonValue_Null);
    case JsonValue::Kind_Invalid: break;
    }
    return ResultJsonTree(ResultJson::InvalidValue);
}

SC::ResultJsonTree SC::JsonTree::setRoot(JsonValue value, JsonValueRef& root)
{
    if (rootIndex == JsonValueRef::InvalidIndex)
    {
        JsonValueRef created;
        SC_TRY(allocateDetachedValue(value, {}, false, created));
        rootIndex = created.index;
        root      = created;
        return ResultJsonTree(true);
    }

    JsonValueRef existing = makeValueRef(rootIndex);
    SC_TRY(replaceWithValue(existing, value));
    root = makeValueRef(rootIndex);
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::setRoot(JsonValue value)
{
    JsonValueRef root;
    return setRoot(value, root);
}

SC::ResultJsonTree SC::JsonTree::setMember(JsonValueRef object, StringSpan key, JsonValue value, JsonValueRef& valueRef)
{
    JsonTreeNode* parent;
    SC_TRY(validateValue(object, parent));
    if (parent->type != JsonValue_Object)
        return ResultJsonTree(ResultJson::WrongTokenType);

    JsonValueRef   found;
    ResultJsonTree result = find(object, key, found);
    if (result)
    {
        SC_TRY(replaceWithValue(found, value));
        valueRef = found;
        return ResultJsonTree(true);
    }
    if (result.error != ResultJson::PathNotFound)
        return result;
    return appendMember(object, key, value, valueRef);
}

SC::ResultJsonTree SC::JsonTree::setMember(JsonValueRef object, StringSpan key, JsonValue value)
{
    JsonValueRef valueRef;
    return setMember(object, key, value, valueRef);
}

SC::ResultJsonTree SC::JsonTree::pathTargetForMutation(StringSpan path, Span<const int64_t> indexes,
                                                       JsonPathMissingPolicy missingPolicy, JsonValueRef& target,
                                                       JsonValueRef& parent, StringSpan& key, bool& keyHasEscapes,
                                                       bool& createLeaf)
{
    createLeaf            = false;
    keyHasEscapes         = false;
    ResultJsonTree result = findPath(path, indexes, target);
    if (result)
        return ResultJsonTree(true);
    if (result.error != ResultJson::PathNotFound or missingPolicy != JsonPath_CreateLeaf)
        return result;

    StringSpan parentPath;
    SC_TRY(splitCreateLeafPath(path, parentPath, key, keyHasEscapes));
    if (parentPath.isEmpty())
    {
        SC_TRY(root(parent));
    }
    else
    {
        SC_TRY(findPath(parentPath, indexes, parent));
    }
    const JsonTreeNode* parentNode;
    SC_TRY(validateValue(parent, parentNode));
    if (parentNode->type != JsonValue_Object)
        return ResultJsonTree(ResultJson::WrongTokenType);
    createLeaf = true;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::setPath(StringSpan path, JsonValue value, JsonPathMissingPolicy missingPolicy,
                                         JsonValueRef& valueRef)
{
    return setPath(path, {}, value, missingPolicy, valueRef);
}

SC::ResultJsonTree SC::JsonTree::setPath(StringSpan path, JsonValue value, JsonPathMissingPolicy missingPolicy)
{
    JsonValueRef valueRef;
    return setPath(path, value, missingPolicy, valueRef);
}

SC::ResultJsonTree SC::JsonTree::setPath(StringSpan path, Span<const int64_t> indexes, JsonValue value,
                                         JsonPathMissingPolicy missingPolicy)
{
    JsonValueRef valueRef;
    return setPath(path, indexes, value, missingPolicy, valueRef);
}

SC::ResultJsonTree SC::JsonTree::setPath(StringSpan path, Span<const int64_t> indexes, JsonValue value,
                                         JsonPathMissingPolicy missingPolicy, JsonValueRef& valueRef)
{
    JsonValueRef target;
    JsonValueRef parent;
    StringSpan   key;
    bool         keyHasEscapes = false;
    bool         createLeaf    = false;
    SC_TRY(pathTargetForMutation(path, indexes, missingPolicy, target, parent, key, keyHasEscapes, createLeaf));
    if (createLeaf)
    {
        const size_t nodeCheckpoint   = nodesUsed;
        const size_t stringCheckpoint = stringsUsed;
        JsonValueRef child;
        SC_TRY(allocateDetachedValue(value, key, true, child, keyHasEscapes));
        ResultJsonTree appended = appendChild(parent.index, child.index);
        if (not appended)
        {
            discardDetachedValue(child, nodeCheckpoint, stringCheckpoint);
            return appended;
        }
        valueRef = child;
        return ResultJsonTree(true);
    }
    SC_TRY(replaceWithValue(target, value));
    valueRef = target;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::appendMember(JsonValueRef object, StringSpan key, JsonValue value,
                                              JsonValueRef& valueRef)
{
    JsonTreeNode* parent;
    SC_TRY(validateValue(object, parent));
    if (parent->type != JsonValue_Object)
        return ResultJsonTree(ResultJson::WrongTokenType);

    const size_t nodeCheckpoint   = nodesUsed;
    const size_t stringCheckpoint = stringsUsed;
    JsonValueRef child;
    SC_TRY(allocateDetachedValue(value, key, true, child));
    ResultJsonTree appended = appendChild(object.index, child.index);
    if (not appended)
    {
        discardDetachedValue(child, nodeCheckpoint, stringCheckpoint);
        return appended;
    }
    valueRef = child;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::appendMember(JsonValueRef object, StringSpan key, JsonValue value)
{
    JsonValueRef valueRef;
    return appendMember(object, key, value, valueRef);
}

SC::ResultJsonTree SC::JsonTree::appendElement(JsonValueRef array, JsonValue value, JsonValueRef& valueRef)
{
    JsonTreeNode* parent;
    SC_TRY(validateValue(array, parent));
    if (parent->type != JsonValue_Array)
        return ResultJsonTree(ResultJson::WrongTokenType);

    const size_t nodeCheckpoint   = nodesUsed;
    const size_t stringCheckpoint = stringsUsed;
    JsonValueRef child;
    SC_TRY(allocateDetachedValue(value, {}, false, child));
    ResultJsonTree appended = appendChild(array.index, child.index);
    if (not appended)
    {
        discardDetachedValue(child, nodeCheckpoint, stringCheckpoint);
        return appended;
    }
    valueRef = child;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::appendElement(JsonValueRef array, JsonValue value)
{
    JsonValueRef valueRef;
    return appendElement(array, value, valueRef);
}

SC::ResultJsonTree SC::JsonTree::insertElement(JsonValueRef array, size_t index, JsonValue value,
                                               JsonValueRef& valueRef)
{
    JsonTreeNode* parent;
    SC_TRY(validateValue(array, parent));
    if (parent->type != JsonValue_Array)
        return ResultJsonTree(ResultJson::WrongTokenType);
    if (index > parent->numChildren)
        return ResultJsonTree(ResultJson::PathNotFound);

    const size_t nodeCheckpoint   = nodesUsed;
    const size_t stringCheckpoint = stringsUsed;
    JsonValueRef child;
    SC_TRY(allocateDetachedValue(value, {}, false, child));
    ResultJsonTree inserted = insertChildAt(array.index, child.index, index);
    if (not inserted)
    {
        discardDetachedValue(child, nodeCheckpoint, stringCheckpoint);
        return inserted;
    }
    valueRef = child;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::insertElement(JsonValueRef array, size_t index, JsonValue value)
{
    JsonValueRef valueRef;
    return insertElement(array, index, value, valueRef);
}

SC::ResultJsonTree SC::JsonTree::setElement(JsonValueRef array, size_t index, JsonValue value, JsonValueRef& valueRef)
{
    JsonValueRef child;
    SC_TRY(at(array, index, child));
    SC_TRY(replaceWithValue(child, value));
    valueRef = child;
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::setElement(JsonValueRef array, size_t index, JsonValue value)
{
    JsonValueRef valueRef;
    return setElement(array, index, value, valueRef);
}

SC::ResultJsonTree SC::JsonTree::remove(JsonValueRef value)
{
    JsonTreeNode* node;
    SC_TRY(validateValue(value, node));
    if (value.index == rootIndex)
        return ResultJsonTree(ResultJsonTree::InvalidOperation);
    SC_TRY(unlinkFromParent(value.index));
    tombstoneSubtree(value.index);
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::remove(JsonValueRef object, StringSpan key)
{
    JsonValueRef value;
    SC_TRY(find(object, key, value));
    return remove(value);
}

SC::ResultJsonTree SC::JsonTree::removeAll(JsonValueRef object, StringSpan key, size_t& removed)
{
    removed = 0;
    SC_TRY(validateLogicalString(key));
    const JsonTreeNode* parent;
    SC_TRY(validateValue(object, parent));
    if (parent->type != JsonValue_Object)
        return ResultJsonTree(ResultJson::WrongTokenType);

    uint32_t child = parent->firstChild;
    while (child != JsonValueRef::InvalidIndex)
    {
        const uint32_t      next      = nodeStorage[child].nextSibling;
        const JsonTreeNode& childNode = nodeStorage[child];
        if (not childNode.isRemoved() and childNode.hasKey() and
            stringEqualsView(stringSlice(childNode.keyStart, childNode.keySize), key))
        {
            JsonValueRef value;
            value = makeValueRef(child);
            SC_TRY(remove(value));
            removed += 1;
        }
        child = next;
    }
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::removeAt(JsonValueRef array, size_t index)
{
    JsonValueRef value;
    SC_TRY(at(array, index, value));
    return remove(value);
}

SC::ResultJsonTree SC::JsonTree::removePath(StringSpan path) { return removePath(path, {}); }

SC::ResultJsonTree SC::JsonTree::removePath(StringSpan path, Span<const int64_t> indexes)
{
    JsonValueRef value;
    SC_TRY(findPath(path, indexes, value));
    return remove(value);
}

SC::ResultJsonTree SC::JsonTree::writeJson(JsonWriter& writer, Span<JsonTreeStack> stack) const
{
    if (rootIndex == JsonValueRef::InvalidIndex)
        return ResultJsonTree(ResultJson::InvalidValue);

    size_t depth     = 0;
    auto   emitStart = [&](uint32_t index, bool& openedContainer) -> ResultJsonTree
    {
        if (index >= nodesUsed)
            return ResultJsonTree(ResultJson::InvalidValue);
        const JsonTreeNode& node = nodeStorage[index];
        if (node.isRemoved())
            return ResultJsonTree(ResultJson::InvalidValue);
        if (node.hasKey())
            SC_TRY(writer.key(stringSlice(node.keyStart, node.keySize)));
        openedContainer = false;
        switch (node.type)
        {
        case JsonValue_Object:
            SC_TRY(writer.beginObject());
            openedContainer = true;
            break;
        case JsonValue_Array:
            SC_TRY(writer.beginArray());
            openedContainer = true;
            break;
        case JsonValue_String: SC_TRY(writer.string(stringSlice(node.valueStart, node.valueSize))); break;
        case JsonValue_Number: SC_TRY(writer.number(stringSlice(node.valueStart, node.valueSize))); break;
        case JsonValue_Bool: SC_TRY(writer.boolean(node.payload != 0)); break;
        case JsonValue_Null: SC_TRY(writer.nullValue()); break;
        default: return ResultJsonTree(ResultJson::InvalidValue);
        }
        return ResultJsonTree(true);
    };

    bool opened = false;
    SC_TRY(emitStart(rootIndex, opened));
    if (opened)
    {
        const JsonTreeNode& rootNode = nodeStorage[rootIndex];
        if (rootNode.firstChild == JsonValueRef::InvalidIndex)
        {
            if (rootNode.type == JsonValue_Object)
            {
                SC_TRY(writer.endObject());
            }
            else
            {
                SC_TRY(writer.endArray());
            }
        }
        else
        {
            if (depth >= stack.sizeInElements())
            {
                ResultJsonTree result(ResultJson::OutOfNestingStorage);
                result.requiredDepth = depth + 1;
                return result;
            }
            stack[depth++] = {rootIndex, 0, rootNode.firstChild, 0};
        }
    }

    while (depth != 0)
    {
        JsonTreeStack& frame = stack[depth - 1];
        if (frame.nextChild == JsonValueRef::InvalidIndex)
        {
            const JsonTreeNode& container = nodeStorage[frame.sourceIndex];
            if (container.type == JsonValue_Object)
            {
                SC_TRY(writer.endObject());
            }
            else if (container.type == JsonValue_Array)
            {
                SC_TRY(writer.endArray());
            }
            else
            {
                return ResultJsonTree(ResultJson::InvalidValue);
            }
            depth -= 1;
            continue;
        }

        const uint32_t childIndex = frame.nextChild;
        if (childIndex >= nodesUsed)
            return ResultJsonTree(ResultJson::InvalidValue);
        const JsonTreeNode& child = nodeStorage[childIndex];
        frame.nextChild           = child.nextSibling;

        bool childOpened = false;
        SC_TRY(emitStart(childIndex, childOpened));
        if (childOpened)
        {
            if (child.firstChild == JsonValueRef::InvalidIndex)
            {
                if (child.type == JsonValue_Object)
                {
                    SC_TRY(writer.endObject());
                }
                else
                {
                    SC_TRY(writer.endArray());
                }
            }
            else
            {
                if (depth >= stack.sizeInElements())
                {
                    ResultJsonTree result(ResultJson::OutOfNestingStorage);
                    result.requiredDepth = depth + 1;
                    return result;
                }
                stack[depth++] = {childIndex, 0, child.firstChild, 0};
            }
        }
    }
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::estimateImportUpperBound(JsonDocument document, JsonTreeRequirements& requirements)
{
    requirements                       = {};
    Span<const JsonToken> sourceTokens = document.tokens();
    requirements.nodes                 = sourceTokens.sizeInElements();
    for (size_t idx = 0; idx < sourceTokens.sizeInElements(); ++idx)
    {
        const JsonToken token = sourceTokens[idx];
        if (token.hasKey())
            requirements.stringBytes += document.rawKey(token).sizeInBytes();
        if (token.type == JsonToken::String)
            requirements.stringBytes += document.rawString(token).sizeInBytes();
        else if (token.type == JsonToken::Number)
            requirements.stringBytes += document.rawNumber(token).sizeInBytes();
    }
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::estimateImportExact(JsonDocument document, JsonTreeRequirements& requirements)
{
    requirements                       = {};
    Span<const JsonToken> sourceTokens = document.tokens();
    requirements.nodes                 = sourceTokens.sizeInElements();
    for (size_t idx = 0; idx < sourceTokens.sizeInElements(); ++idx)
    {
        const JsonToken token = sourceTokens[idx];
        if (token.hasKey())
        {
            size_t keySize = 0;
            SC_TRY(jsonStringStorageSize(document.rawKey(token), token.keyHasEscapes(), keySize));
            requirements.stringBytes += keySize;
        }
        if (token.type == JsonToken::String)
        {
            size_t valueSize = 0;
            SC_TRY(jsonStringStorageSize(document.rawString(token), token.stringHasEscapes(), valueSize));
            requirements.stringBytes += valueSize;
        }
        else if (token.type == JsonToken::Number)
            requirements.stringBytes += document.rawNumber(token).sizeInBytes();
    }
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::import(JsonDocument document, Span<JsonTreeStack> stack)
{
    if (not initialized)
        return ResultJsonTree(ResultJsonTree::InvalidTreeState);

    Span<const JsonToken> sourceTokens = document.tokens();
    if (sourceTokens.empty())
        return ResultJsonTree(ResultJson::InvalidToken);

    JsonTreeRequirements requirements;
    SC_TRY(estimateImportExact(document, requirements));
    if (requirements.nodes > nodeStorage.sizeInElements())
        return makeCapacityError(ResultJsonTree::OutOfNodeStorage, requirements.nodes, 0);
    if (requirements.stringBytes > stringStorage.sizeInElements())
        return makeCapacityError(ResultJsonTree::OutOfStringStorage, 0, requirements.stringBytes);

    size_t requiredDepth = 0;
    if ((sourceTokens[0].type == JsonToken::Object or sourceTokens[0].type == JsonToken::Array) and
        sourceTokens[0].numChildren != 0)
    {
        if (stack.empty())
        {
            ResultJsonTree result(ResultJson::OutOfNestingStorage);
            result.requiredDepth = 1;
            return result;
        }
        stack[requiredDepth++] = {0, 0, sourceTokens[0].firstChild, 0};
    }
    while (requiredDepth != 0)
    {
        JsonTreeStack&  frame       = stack[requiredDepth - 1];
        const JsonToken parentToken = sourceTokens[frame.sourceIndex];
        if (frame.nextChild >= frame.sourceIndex + parentToken.subtreeSize)
        {
            requiredDepth -= 1;
            continue;
        }
        if (frame.nextChild >= sourceTokens.sizeInElements())
            return ResultJsonTree(ResultJson::InvalidToken);
        const uint32_t  childTokenIndex = frame.nextChild;
        const JsonToken childToken      = sourceTokens[childTokenIndex];
        frame.nextChild                 = childTokenIndex + childToken.subtreeSize;
        if ((childToken.type == JsonToken::Object or childToken.type == JsonToken::Array) and
            childToken.numChildren != 0)
        {
            if (requiredDepth >= stack.sizeInElements())
            {
                ResultJsonTree result(ResultJson::OutOfNestingStorage);
                result.requiredDepth = requiredDepth + 1;
                return result;
            }
            stack[requiredDepth++] = {childTokenIndex, 0, childToken.firstChild, 0};
        }
    }

    clear();

    auto createFromToken = [&](uint32_t tokenIndex, uint32_t parent, uint32_t& nodeIndex) -> ResultJsonTree
    {
        if (tokenIndex >= sourceTokens.sizeInElements())
            return ResultJsonTree(ResultJson::InvalidToken);
        const JsonToken token = sourceTokens[tokenIndex];
        JsonValueType   type  = JsonValue_Invalid;
        switch (token.type)
        {
        case JsonToken::Object: type = JsonValue_Object; break;
        case JsonToken::Array: type = JsonValue_Array; break;
        case JsonToken::String: type = JsonValue_String; break;
        case JsonToken::Number: type = JsonValue_Number; break;
        case JsonToken::True:
        case JsonToken::False: type = JsonValue_Bool; break;
        case JsonToken::Null: type = JsonValue_Null; break;
        default: return ResultJsonTree(ResultJson::InvalidToken);
        }

        SC_TRY(allocateNode(type, parent, nodeIndex));
        JsonTreeNode& node = nodeStorage[nodeIndex];
        if (token.hasKey())
        {
            uint32_t keyStart = 0;
            uint32_t keySize  = 0;
            SC_TRY(copyJsonString(document.rawKey(token), token.keyHasEscapes(), keyStart, keySize));
            node.flags |= JsonTreeNode::Flag_HasKey;
            node.keyStart = keyStart;
            node.keySize  = keySize;
        }

        if (parent != JsonValueRef::InvalidIndex)
        {
            SC_TRY(appendChild(parent, nodeIndex));
        }
        else
        {
            rootIndex = nodeIndex;
        }

        if (type == JsonValue_String)
        {
            uint32_t start = 0;
            uint32_t size  = 0;
            SC_TRY(copyJsonString(document.rawString(token), token.stringHasEscapes(), start, size));
            node.valueStart = start;
            node.valueSize  = size;
        }
        else if (type == JsonValue_Number)
        {
            uint32_t start = 0;
            uint32_t size  = 0;
            SC_TRY(copyString(document.rawNumber(token), start, size));
            node.valueStart = start;
            node.valueSize  = size;
        }
        else if (type == JsonValue_Bool)
        {
            node.payload = token.type == JsonToken::True ? 1 : 0;
        }
        return ResultJsonTree(true);
    };

    uint32_t       rootNode    = 0;
    ResultJsonTree createdRoot = createFromToken(0, JsonValueRef::InvalidIndex, rootNode);
    if (not createdRoot)
    {
        clear();
        return createdRoot;
    }

    size_t depth = 0;
    if ((sourceTokens[0].type == JsonToken::Object or sourceTokens[0].type == JsonToken::Array) and
        sourceTokens[0].numChildren != 0)
    {
        if (stack.empty())
        {
            clear();
            ResultJsonTree result(ResultJson::OutOfNestingStorage);
            result.requiredDepth = 1;
            return result;
        }
        stack[depth++] = {0, rootNode, sourceTokens[0].firstChild, 0};
    }

    while (depth != 0)
    {
        JsonTreeStack&  frame       = stack[depth - 1];
        const JsonToken parentToken = sourceTokens[frame.sourceIndex];
        if (frame.nextChild >= frame.sourceIndex + parentToken.subtreeSize)
        {
            depth -= 1;
            continue;
        }

        const uint32_t  childTokenIndex = frame.nextChild;
        const JsonToken childToken      = sourceTokens[childTokenIndex];
        frame.nextChild                 = childTokenIndex + childToken.subtreeSize;

        uint32_t       childNode = 0;
        ResultJsonTree created   = createFromToken(childTokenIndex, frame.targetIndex, childNode);
        if (not created)
        {
            clear();
            return created;
        }
        if ((childToken.type == JsonToken::Object or childToken.type == JsonToken::Array) and
            childToken.numChildren != 0)
        {
            if (depth >= stack.sizeInElements())
            {
                clear();
                ResultJsonTree result(ResultJson::OutOfNestingStorage);
                result.requiredDepth = depth + 1;
                return result;
            }
            stack[depth++] = {childTokenIndex, childNode, childToken.firstChild, 0};
        }
    }
    return ResultJsonTree(true);
}

SC::ResultJsonTree SC::JsonTree::validate() const
{
    if (not initialized)
        return ResultJsonTree(ResultJsonTree::InvalidTreeState);
    if (rootIndex != JsonValueRef::InvalidIndex and rootIndex >= nodesUsed)
        return ResultJsonTree(ResultJson::InvalidValue);
    for (size_t idx = 0; idx < nodesUsed; ++idx)
    {
        const JsonTreeNode& node = nodeStorage[idx];
        if (node.isRemoved())
            continue;
        if (node.valueStart > stringsUsed or node.valueSize > stringsUsed - node.valueStart)
            return ResultJsonTree(ResultJson::InvalidValue);
        if (node.hasKey() and (node.keyStart > stringsUsed or node.keySize > stringsUsed - node.keyStart))
            return ResultJsonTree(ResultJson::InvalidValue);
        if (node.type != JsonValue_Object and node.type != JsonValue_Array)
            continue;

        uint32_t child = node.firstChild;
        uint32_t count = 0;
        uint32_t last  = JsonValueRef::InvalidIndex;
        while (child != JsonValueRef::InvalidIndex)
        {
            if (child >= nodesUsed)
                return ResultJsonTree(ResultJson::InvalidValue);
            const JsonTreeNode& childNode = nodeStorage[child];
            if (childNode.parent != idx or childNode.isRemoved())
                return ResultJsonTree(ResultJson::InvalidValue);
            last  = child;
            child = childNode.nextSibling;
            count += 1;
            if (count > nodesUsed)
                return ResultJsonTree(ResultJson::InvalidValue);
        }
        if (count != node.numChildren or last != node.lastChild)
            return ResultJsonTree(ResultJson::InvalidValue);
    }
    return ResultJsonTree(true);
}
