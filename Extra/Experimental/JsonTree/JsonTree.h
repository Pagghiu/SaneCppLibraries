// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "../../../Libraries/Json/JsonReader.h"
#include "../../../Libraries/Json/JsonWriter.h"

namespace SC
{
struct JsonValue;
enum JsonValueType : uint8_t;
enum JsonPathMissingPolicy : uint8_t;
struct JsonValueRef;
struct ResultJsonTree;
struct JsonTreeNode;
struct JsonTreeStack;
struct JsonTreeRequirements;
struct JsonTreeIterator;
struct JsonTree;
} // namespace SC

struct SC::ResultJsonTree : Result
{
    enum TreeError : uint8_t
    {
        InvalidTreeState = 64,
        OutOfNodeStorage,
        OutOfStringStorage,
        InvalidParent,
        InvalidOperation,
    };

    uint8_t error         = 0;
    size_t  offset        = 0;
    size_t  requiredNodes = 0;
    size_t  requiredBytes = 0;
    size_t  requiredDepth = 0;

    ResultJsonTree(bool success = true) : Result(success) {}
    ResultJsonTree(ResultJson result)
        : Result(result), error(result.error), offset(result.offset), requiredBytes(result.requiredBytes),
          requiredDepth(result.requiredDepth)
    {}
    ResultJsonTree(ResultJson::Error code, size_t position = 0) : ResultJsonTree(ResultJson(code, position)) {}
    ResultJsonTree(TreeError code) : Result(Result::Error(JsonResultCategory, code)), error(code) {}
};

enum SC::JsonValueType : SC::uint8_t
{
    JsonValue_Invalid = 0,
    JsonValue_Object,
    JsonValue_Array,
    JsonValue_String,
    JsonValue_Number,
    JsonValue_Bool,
    JsonValue_Null,
};

struct SC::JsonValue
{
    static JsonValue object();
    static JsonValue array();
    static JsonValue string(StringSpan value);
    static JsonValue int64(int64_t value);
    static JsonValue uint64(uint64_t value);
    static JsonValue doubleValue(double value);
    static JsonValue boolean(bool value);
    static JsonValue nullValue();
    static JsonValue rawNumber(StringSpan value);

    [[nodiscard]] JsonValueType type() const;

  private:
    friend struct JsonTree;

    enum Kind : uint8_t
    {
        Kind_Invalid = 0,
        Kind_Object,
        Kind_Array,
        Kind_String,
        Kind_Int64,
        Kind_UInt64,
        Kind_Double,
        Kind_Bool,
        Kind_Null,
        Kind_RawNumber,
    };

    union Payload
    {
        StringSpan stringValue;
        int64_t    intValue;
        uint64_t   uintValue;
        double     doubleValue;
        bool       boolValue;

        Payload() : uintValue(0) {}
    };

    Payload payload;
    Kind    kind = Kind_Invalid;
};

enum SC::JsonPathMissingPolicy : SC::uint8_t
{
    JsonPath_ExistingOnly,
    JsonPath_CreateLeaf,
};

struct SC::JsonValueRef
{
    static constexpr uint32_t InvalidIndex = ~static_cast<uint32_t>(0);

    uint32_t index      = InvalidIndex;
    uint32_t generation = 0;

    [[nodiscard]] bool isValid() const { return index != InvalidIndex; }
};

struct SC::JsonTreeNode
{
    enum Flags : uint8_t
    {
        Flag_HasKey  = 1 << 0,
        Flag_Removed = 1 << 1,
    };

    JsonValueType type       = JsonValue_Invalid;
    uint8_t       flags      = 0;
    uint16_t      reserved   = 0;
    uint32_t      generation = 0;

    uint32_t parent      = JsonValueRef::InvalidIndex;
    uint32_t firstChild  = JsonValueRef::InvalidIndex;
    uint32_t lastChild   = JsonValueRef::InvalidIndex;
    uint32_t nextSibling = JsonValueRef::InvalidIndex;
    uint32_t numChildren = 0;
    uint32_t keyStart    = 0;
    uint32_t keySize     = 0;
    uint32_t valueStart  = 0;
    uint32_t valueSize   = 0;
    uint64_t payload     = 0;

    [[nodiscard]] bool hasKey() const { return (flags & Flag_HasKey) != 0; }
    [[nodiscard]] bool isRemoved() const { return (flags & Flag_Removed) != 0; }
};

struct SC::JsonTreeStack
{
    uint32_t sourceIndex = 0;
    uint32_t targetIndex = 0;
    uint32_t nextChild   = 0;
    uint8_t  phase       = 0;
};

struct SC::JsonTreeRequirements
{
    size_t nodes       = 0;
    size_t stringBytes = 0;
};

struct SC::JsonTreeIterator
{
    const JsonTree* tree      = nullptr;
    uint32_t        nextIndex = JsonValueRef::InvalidIndex;

    [[nodiscard]] bool next(JsonValueRef& value);
};

struct SC::JsonTree
{
    /// Retained, caller-owned JSON tree.
    ///
    /// The tree never allocates. `init()` borrows node and string storage for the
    /// tree's entire use; either storage can later be replaced with a sufficiently
    /// large span through the move-storage functions. `JsonValueRef` values remain
    /// valid across storage moves and string compaction, but become invalid when
    /// their node is removed, replaced by a copy, reused, or the tree is cleared.
    ///
    /// String spans returned by `key()`, `asString()`, and `rawNumber()` point into
    /// the current string storage. They are invalidated by `compactStrings()`,
    /// `moveStringStorage()`, and `moveStorage()`; mutation can also exhaust storage
    /// and require compaction even when the live tree is small.
    ///
    ResultJsonTree init(Span<JsonTreeNode> nodes, Span<char> strings);
    ResultJsonTree moveStorage(Span<JsonTreeNode> nodes, Span<char> strings);
    ResultJsonTree moveNodeStorage(Span<JsonTreeNode> nodes);
    ResultJsonTree moveStringStorage(Span<char> strings);
    void           clear();
    ResultJsonTree compactStrings();

    ResultJsonTree setRoot(JsonValue value);
    ResultJsonTree setRoot(JsonValue value, JsonValueRef& root);

    ResultJsonTree root(JsonValueRef& root) const;
    ResultJsonTree typeOf(JsonValueRef value, JsonValueType& type) const;

    ResultJsonTree find(JsonValueRef object, StringSpan key, JsonValueRef& value) const;
    ResultJsonTree at(JsonValueRef array, size_t index, JsonValueRef& value) const;
    ResultJsonTree children(JsonValueRef parent, JsonTreeIterator& iterator) const;

    ResultJsonTree key(JsonValueRef value, StringSpan& key) const;
    ResultJsonTree asString(JsonValueRef value, StringSpan& valueString) const;
    ResultJsonTree rawNumber(JsonValueRef value, StringSpan& number) const;
    ResultJsonTree asInt64(JsonValueRef value, int64_t& valueInt) const;
    ResultJsonTree asUInt64(JsonValueRef value, uint64_t& valueUInt) const;
    ResultJsonTree asDouble(JsonValueRef value, double& valueDouble) const;
    ResultJsonTree asBool(JsonValueRef value, bool& valueBool) const;
    ResultJsonTree isNull(JsonValueRef value) const;

    ResultJsonTree findPath(StringSpan path, JsonValueRef& value) const;
    ResultJsonTree findPath(JsonValueRef from, StringSpan path, JsonValueRef& value) const;
    ResultJsonTree findPath(StringSpan path, Span<const int64_t> indexes, JsonValueRef& value) const;
    ResultJsonTree findPath(JsonValueRef from, StringSpan path, Span<const int64_t> indexes, JsonValueRef& value) const;

    ResultJsonTree typeOf(StringSpan path, JsonValueType& type) const;
    ResultJsonTree typeOf(StringSpan path, Span<const int64_t> indexes, JsonValueType& type) const;
    ResultJsonTree asString(StringSpan path, StringSpan& valueString) const;
    ResultJsonTree asString(StringSpan path, Span<const int64_t> indexes, StringSpan& valueString) const;
    ResultJsonTree asInt64(StringSpan path, int64_t& valueInt) const;
    ResultJsonTree asInt64(StringSpan path, Span<const int64_t> indexes, int64_t& valueInt) const;
    ResultJsonTree asUInt64(StringSpan path, uint64_t& valueUInt) const;
    ResultJsonTree asUInt64(StringSpan path, Span<const int64_t> indexes, uint64_t& valueUInt) const;
    ResultJsonTree asDouble(StringSpan path, double& valueDouble) const;
    ResultJsonTree asDouble(StringSpan path, Span<const int64_t> indexes, double& valueDouble) const;
    ResultJsonTree asBool(StringSpan path, bool& valueBool) const;
    ResultJsonTree asBool(StringSpan path, Span<const int64_t> indexes, bool& valueBool) const;
    ResultJsonTree isNull(StringSpan path) const;
    ResultJsonTree isNull(StringSpan path, Span<const int64_t> indexes) const;

    ResultJsonTree setMember(JsonValueRef object, StringSpan key, JsonValue value);
    ResultJsonTree setMember(JsonValueRef object, StringSpan key, JsonValue value, JsonValueRef& valueRef);

    ResultJsonTree setPath(StringSpan path, JsonValue value, JsonPathMissingPolicy missingPolicy);
    ResultJsonTree setPath(StringSpan path, Span<const int64_t> indexes, JsonValue value,
                           JsonPathMissingPolicy missingPolicy);
    ResultJsonTree setPath(StringSpan path, JsonValue value, JsonPathMissingPolicy missingPolicy,
                           JsonValueRef& valueRef);
    ResultJsonTree setPath(StringSpan path, Span<const int64_t> indexes, JsonValue value,
                           JsonPathMissingPolicy missingPolicy, JsonValueRef& valueRef);

    ResultJsonTree appendMember(JsonValueRef object, StringSpan key, JsonValue value);
    ResultJsonTree appendMember(JsonValueRef object, StringSpan key, JsonValue value, JsonValueRef& valueRef);

    ResultJsonTree appendElement(JsonValueRef array, JsonValue value);
    ResultJsonTree appendElement(JsonValueRef array, JsonValue value, JsonValueRef& valueRef);

    ResultJsonTree insertElement(JsonValueRef array, size_t index, JsonValue value);
    ResultJsonTree insertElement(JsonValueRef array, size_t index, JsonValue value, JsonValueRef& valueRef);

    ResultJsonTree setElement(JsonValueRef array, size_t index, JsonValue value);
    ResultJsonTree setElement(JsonValueRef array, size_t index, JsonValue value, JsonValueRef& valueRef);

    ResultJsonTree remove(JsonValueRef value);
    ResultJsonTree remove(JsonValueRef object, StringSpan key);
    ResultJsonTree removeAll(JsonValueRef object, StringSpan key, size_t& removed);
    ResultJsonTree removeAt(JsonValueRef array, size_t index);
    ResultJsonTree removePath(StringSpan path);
    ResultJsonTree removePath(StringSpan path, Span<const int64_t> indexes);

    /// @brief Replaces the tree from a parsed document after preflighting all caller-owned storage.
    /// @details Capacity failure leaves the existing tree and its references unchanged.
    ResultJsonTree import(JsonDocument document, Span<JsonTreeStack> stack);
    ResultJsonTree writeJson(JsonWriter& writer, Span<JsonTreeStack> stack) const;
    ResultJsonTree validate() const;

    static ResultJsonTree estimateImportUpperBound(JsonDocument document, JsonTreeRequirements& requirements);
    static ResultJsonTree estimateImportExact(JsonDocument document, JsonTreeRequirements& requirements);

  private:
    friend struct JsonTreeIterator;

    Span<JsonTreeNode> nodeStorage;
    Span<char>         stringStorage;
    size_t             nodesUsed      = 0;
    size_t             stringsUsed    = 0;
    uint32_t           rootIndex      = JsonValueRef::InvalidIndex;
    uint32_t           lastGeneration = 0;
    bool               initialized    = false;

    JsonValueRef   makeValueRef(uint32_t index) const;
    ResultJsonTree validateValue(JsonValueRef value, JsonTreeNode*& node);
    ResultJsonTree validateValue(JsonValueRef value, const JsonTreeNode*& node) const;
    ResultJsonTree allocateNode(JsonValueType type, uint32_t parent, uint32_t& index);
    ResultJsonTree copyString(StringSpan value, uint32_t& start, uint32_t& size);
    ResultJsonTree copyInt64(int64_t value, uint32_t& start, uint32_t& size);
    ResultJsonTree copyUInt64(uint64_t value, uint32_t& start, uint32_t& size);
    ResultJsonTree copyDouble(double value, uint32_t& start, uint32_t& size);
    ResultJsonTree copyRawNumber(StringSpan value, uint32_t& start, uint32_t& size);
    ResultJsonTree copyJsonString(StringSpan raw, bool hasEscapes, uint32_t& start, uint32_t& size);
    ResultJsonTree appendChild(uint32_t parent, uint32_t child);
    ResultJsonTree insertChildAt(uint32_t parent, uint32_t child, size_t index);
    ResultJsonTree replaceChild(uint32_t parent, uint32_t oldChild, uint32_t newChild);
    ResultJsonTree unlinkFromParent(uint32_t index);
    ResultJsonTree bumpStructureVersion(JsonTreeNode& node);
    void           tombstoneSubtree(uint32_t index);
    ResultJsonTree replaceValue(uint32_t index, JsonValueType type);
    ResultJsonTree replaceWithString(uint32_t index, JsonValueType type, uint32_t start, uint32_t size);
    ResultJsonTree replaceWithValue(JsonValueRef valueRef, JsonValue value);
    ResultJsonTree allocateDetachedValue(JsonValue value, StringSpan key, bool hasKey, JsonValueRef& valueRef,
                                         bool keyHasEscapes = false);
    void           discardDetachedValue(JsonValueRef valueRef, size_t nodeCheckpoint, size_t stringCheckpoint);
    ResultJsonTree upsert(JsonValueRef object, StringSpan key, JsonValueRef& value, JsonValueType type);
    ResultJsonTree appendMember(JsonValueRef object, StringSpan key, JsonValueRef& value, JsonValueType type);
    ResultJsonTree appendElement(JsonValueRef array, JsonValueRef& value, JsonValueType type);
    ResultJsonTree insertElement(JsonValueRef array, size_t index, JsonValueRef& value, JsonValueType type);
    ResultJsonTree setAt(JsonValueRef array, size_t index, JsonValueRef& value, JsonValueType type);
    ResultJsonTree setPayload(JsonValueRef object, StringSpan key, JsonValueType type, uint64_t payload);
    ResultJsonTree appendMemberPayload(JsonValueRef object, StringSpan key, JsonValueType type, uint64_t payload);
    ResultJsonTree appendPayload(JsonValueRef array, JsonValueType type, uint64_t payload);
    ResultJsonTree insertPayload(JsonValueRef array, size_t index, JsonValueType type, uint64_t payload);
    ResultJsonTree setAtPayload(JsonValueRef array, size_t index, JsonValueType type, uint64_t payload);
    ResultJsonTree pathTargetForMutation(StringSpan path, Span<const int64_t> indexes,
                                         JsonPathMissingPolicy missingPolicy, JsonValueRef& target,
                                         JsonValueRef& parent, StringSpan& key, bool& keyHasEscapes, bool& createLeaf);
    StringSpan     stringSlice(uint32_t start, uint32_t size) const;
};
