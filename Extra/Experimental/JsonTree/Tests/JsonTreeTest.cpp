// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "../JsonTree.h"
#include "Libraries/Memory/Globals.h"
#include "Libraries/Strings/Console.h"
#include "Libraries/Testing/Testing.h"

namespace SC
{
ResultJsonTree snippetForJsonTreeEdit()
{
    // clang-format off
//! [jsonTreeEditSnippet]
const char source[] = "{\"name\":\"Ada\",\"active\":true}";

JsonToken       tokens[8];
JsonParserStack parserStack[4];
JsonDocument    document;
SC_TRY(JsonDocument::parse(source, tokens, parserStack, document));

JsonTreeNode  nodes[8];
char          strings[64];
JsonTreeStack treeStack[4];
JsonTree      tree;
SC_TRY(tree.init(nodes, strings));
SC_TRY(tree.import(document, treeStack));

JsonValueRef root;
SC_TRY(tree.root(root));
SC_TRY(tree.setMember(root, "name", JsonValue::string("Grace")));

char            output[64];
JsonWriterStack writerStack[4];
JsonWriter      writer;
SC_TRY(writer.init(output, writerStack));
SC_TRY(tree.writeJson(writer, treeStack));
//! [jsonTreeEditSnippet]
    // clang-format on
    return writer.written() == "{\"name\":\"Grace\",\"active\":true}" ? ResultJson(true)
                                                                      : ResultJson(ResultJson::InvalidValue);
}

struct JsonTreeTest : TestCase
{
    struct Fixture
    {
        JsonToken       tokens[128];
        JsonParserStack stack[32];
        JsonDocument    document;

        ResultJson parse(StringSpan source) { return JsonDocument::parse(source, tokens, stack, document); }
    };

    JsonTreeTest(TestReport& report) : TestCase(report, "JsonTreeTest")
    {
        if (test_section("tree edit and write"))
        {
            JsonTreeNode  nodes[64];
            char          strings[512];
            JsonTreeStack treeStack[16];
            JsonTree      tree;
            SC_TEST_EXPECT(tree.init(nodes, strings));

            JsonValueRef root;
            SC_TEST_EXPECT(tree.setRoot(JsonValue::object(), root));
            SC_TEST_EXPECT(tree.setMember(root, "name", JsonValue::string("Ada")));
            SC_TEST_EXPECT(tree.appendMember(root, "name", JsonValue::string("Duplicate")));
            SC_TEST_EXPECT(tree.setMember(root, "name", JsonValue::string("Grace")));

            JsonValueRef name;
            SC_TEST_EXPECT(tree.find(root, "name", name));
            StringSpan nameText;
            SC_TEST_EXPECT(tree.asString(name, nameText));
            SC_TEST_EXPECT(nameText == "Grace");
            SC_TEST_EXPECT(tree.remove(root, "name"));
            SC_TEST_EXPECT(tree.find(root, "name", name));
            SC_TEST_EXPECT(tree.asString(name, nameText));
            SC_TEST_EXPECT(nameText == "Duplicate");

            JsonValueRef values;
            SC_TEST_EXPECT(tree.setMember(root, "values", JsonValue::array(), values));
            SC_TEST_EXPECT(tree.appendElement(values, JsonValue::int64(1)));
            SC_TEST_EXPECT(tree.appendElement(values, JsonValue::string("two")));
            SC_TEST_EXPECT(tree.appendElement(values, JsonValue::boolean(true)));
            SC_TEST_EXPECT(tree.setElement(values, 0, JsonValue::uint64(7)));
            SC_TEST_EXPECT(tree.removeAt(values, 1));
            SC_TEST_EXPECT(tree.appendElement(values, JsonValue::doubleValue(1.25)));
            SC_TEST_EXPECT(tree.insertElement(values, 1, JsonValue::doubleValue(-0.5)));
            SC_TEST_EXPECT(tree.setElement(values, 2, JsonValue::doubleValue(2.5)));

            JsonValueRef second;
            SC_TEST_EXPECT(tree.at(values, 1, second));
            double doubleValue = 0.0;
            SC_TEST_EXPECT(tree.asDouble(second, doubleValue));
            SC_TEST_EXPECT(doubleValue == -0.5);

            JsonValueRef third;
            SC_TEST_EXPECT(tree.at(values, 2, third));
            SC_TEST_EXPECT(tree.asDouble(third, doubleValue));
            SC_TEST_EXPECT(doubleValue == 2.5);

            JsonValueRef fourth;
            SC_TEST_EXPECT(tree.at(values, 3, fourth));
            SC_TEST_EXPECT(tree.asDouble(fourth, doubleValue));
            SC_TEST_EXPECT(doubleValue == 1.25);

            JsonValueRef headers;
            SC_TEST_EXPECT(tree.setMember(root, "headers", JsonValue::object(), headers));
            SC_TEST_EXPECT(tree.setMember(headers, "content-type", JsonValue::string("application/json")));
            SC_TEST_EXPECT(tree.setMember(root, "ratio", JsonValue::doubleValue(0.125)));
            SC_TEST_EXPECT(tree.validate());

            char            output[256];
            JsonWriterStack writerStack[16];
            JsonWriter      writer;
            SC_TEST_EXPECT(writer.init(output, writerStack));
            SC_TEST_EXPECT(tree.writeJson(writer, treeStack));
            SC_TEST_EXPECT(writer.written() ==
                           "{\"name\":\"Duplicate\",\"values\":[7,-5.0e-1,2.5e0,1.25e0],\"headers\":{"
                           "\"content-type\":\"application/json\"},\"ratio\":1.25e-1}");

            JsonToken       tokens[64];
            JsonParserStack stack[16];
            JsonDocument    document;
            SC_TEST_EXPECT(JsonDocument::parse(writer.written(), tokens, stack, document));
            uint64_t firstValue = 0;
            SC_TEST_EXPECT(document.asUInt64("values[0]", firstValue));
            SC_TEST_EXPECT(firstValue == 7);
            SC_TEST_EXPECT(document.asDouble("ratio", doubleValue));
            SC_TEST_EXPECT(doubleValue == 0.125);

            JsonValueRef firstTreeValue;
            SC_TEST_EXPECT(tree.at(values, 0, firstTreeValue));
            JsonValueType firstTreeType = JsonValue_Invalid;
            SC_TEST_EXPECT(tree.typeOf(firstTreeValue, firstTreeType));
            SC_TEST_EXPECT(firstTreeType == JsonValue_Number);
            StringSpan rawNumber;
            SC_TEST_EXPECT(tree.rawNumber(firstTreeValue, rawNumber));
            SC_TEST_EXPECT(rawNumber == "7");

            JsonTree     scalarTree;
            JsonTreeNode scalarNodes[2];
            char         scalarStrings[32];
            SC_TEST_EXPECT(scalarTree.init(scalarNodes, scalarStrings));
            JsonValueRef scalarRoot;
            SC_TEST_EXPECT(scalarTree.setRoot(JsonValue::doubleValue(3.5), scalarRoot));
            SC_TEST_EXPECT(scalarTree.asDouble(scalarRoot, doubleValue));
            SC_TEST_EXPECT(doubleValue == 3.5);
        }

        if (test_section("tree import edit write"))
        {
            SC_TEST_EXPECT(snippetForJsonTreeEdit());
        }

        if (test_section("tree import"))
        {
            Fixture fixture;
            SC_TEST_EXPECT(fixture.parse("{\"b\":1.25,\"a\":\"A\\u0064a\",\"dup\":1,\"dup\":2,\"arr\":[true,null,{"
                                         "\"n\":-4}]}"));

            JsonTreeRequirements requirements;
            SC_TEST_EXPECT(JsonTree::estimateImportUpperBound(fixture.document, requirements));
            SC_TEST_EXPECT(requirements.nodes == fixture.document.tokens().sizeInElements());
            SC_TEST_EXPECT(requirements.stringBytes >= 3);

            JsonTreeNode  nodes[64];
            char          strings[512];
            JsonTreeStack treeStack[16];
            JsonTree      tree;
            SC_TEST_EXPECT(tree.init(nodes, strings));
            SC_TEST_EXPECT(tree.import(fixture.document, treeStack));

            JsonValueRef root;
            SC_TEST_EXPECT(tree.root(root));
            JsonValueRef a;
            SC_TEST_EXPECT(tree.find(root, "a", a));
            StringSpan text;
            SC_TEST_EXPECT(tree.asString(a, text));
            SC_TEST_EXPECT(text == "Ada");

            JsonValueRef b;
            SC_TEST_EXPECT(tree.find(root, "b", b));
            StringSpan importedNumber;
            SC_TEST_EXPECT(tree.rawNumber(b, importedNumber));
            SC_TEST_EXPECT(importedNumber == "1.25");

            JsonValueRef dup;
            SC_TEST_EXPECT(tree.find(root, "dup", dup));
            int64_t firstDup = 0;
            SC_TEST_EXPECT(tree.asInt64(dup, firstDup));
            SC_TEST_EXPECT(firstDup == 1);
            SC_TEST_EXPECT(tree.remove(root, "dup"));
            SC_TEST_EXPECT(tree.find(root, "dup", dup));
            SC_TEST_EXPECT(tree.asInt64(dup, firstDup));
            SC_TEST_EXPECT(firstDup == 2);

            char            output[256];
            JsonWriterStack writerStack[16];
            JsonWriter      writer;
            SC_TEST_EXPECT(writer.init(output, writerStack));
            SC_TEST_EXPECT(tree.writeJson(writer, treeStack));
            SC_TEST_EXPECT(writer.written() == "{\"b\":1.25,\"a\":\"Ada\",\"dup\":2,\"arr\":[true,null,{\"n\":-4}]}");

            JsonTreeNode importBoundaryNodes[1];
            char         importBoundaryStrings[64];
            JsonTree     importBoundary;
            SC_TEST_EXPECT(importBoundary.init(importBoundaryNodes, importBoundaryStrings));
            SC_TEST_EXPECT(importBoundary.setRoot(JsonValue::string("old"), root));
            SC_TEST_EXPECT(importBoundary.import(fixture.document, treeStack).error ==
                           ResultJsonTree::OutOfNodeStorage);
            SC_TEST_EXPECT(importBoundary.root(root));
            SC_TEST_EXPECT(importBoundary.asString(root, text));
            SC_TEST_EXPECT(text == "old");

            JsonTreeNode nestingNodes[64];
            char         nestingStrings[512];
            JsonTree     nestingBoundary;
            SC_TEST_EXPECT(nestingBoundary.init(nestingNodes, nestingStrings));
            SC_TEST_EXPECT(nestingBoundary.setRoot(JsonValue::string("stable"), root));
            JsonTreeStack tinyStack[1];
            SC_TEST_EXPECT(nestingBoundary.import(fixture.document, tinyStack).error ==
                           ResultJson::OutOfNestingStorage);
            SC_TEST_EXPECT(nestingBoundary.root(root));
            SC_TEST_EXPECT(nestingBoundary.asString(root, text));
            SC_TEST_EXPECT(text == "stable");
        }

        if (test_section("tree storage"))
        {
            JsonTreeNode oneNode[1];
            char         strings[32];
            JsonTree     tree;
            SC_TEST_EXPECT(tree.init(oneNode, strings));
            JsonValueRef root;
            SC_TEST_EXPECT(tree.setRoot(JsonValue::object(), root));
            ResultJsonTree tooManyNodes = tree.setMember(root, "name", JsonValue::string("Ada"));
            SC_TEST_EXPECT(tooManyNodes.error == ResultJsonTree::OutOfNodeStorage);
            SC_TEST_EXPECT(tooManyNodes.requiredNodes == 2);

            JsonTreeNode nodes[8];
            char         tinyStrings[8];
            JsonTree     tiny;
            SC_TEST_EXPECT(tiny.init(nodes, tinyStrings));
            SC_TEST_EXPECT(tiny.setRoot(JsonValue::object(), root));
            SC_TEST_EXPECT(tiny.setMember(root, "x", JsonValue::string("ok")));
            ResultJsonTree tooSmall = tiny.setMember(root, "x", JsonValue::string("this is too long"));
            SC_TEST_EXPECT(tooSmall.error == ResultJsonTree::OutOfStringStorage);
            JsonValueRef x;
            SC_TEST_EXPECT(tiny.find(root, "x", x));
            StringSpan value;
            SC_TEST_EXPECT(tiny.asString(x, value));
            SC_TEST_EXPECT(value == "ok");
            char            output[128];
            JsonWriterStack writerStack[8];
            JsonWriter      writer;
            JsonTreeStack   treeStack[8];

            JsonTreeNode rollbackNodes[3];
            char         rollbackStrings[12];
            JsonTree     rollback;
            SC_TEST_EXPECT(rollback.init(rollbackNodes, rollbackStrings));
            SC_TEST_EXPECT(rollback.setRoot(JsonValue::object(), root));
            SC_TEST_EXPECT(rollback.setMember(root, "x", JsonValue::string("ok")));
            SC_TEST_EXPECT(rollback.setMember(root, "y", JsonValue::string("this is too long")).error ==
                           ResultJsonTree::OutOfStringStorage);
            SC_TEST_EXPECT(rollback.setMember(root, "y", JsonValue::string("z")));

            JsonTreeNode rootRollbackNodes[4];
            char         rootRollbackStrings[8];
            JsonTree     rootRollback;
            SC_TEST_EXPECT(rootRollback.init(rootRollbackNodes, rootRollbackStrings));
            SC_TEST_EXPECT(rootRollback.setRoot(JsonValue::string("ok"), root));
            SC_TEST_EXPECT(rootRollback.setRoot(JsonValue::string("this is too long")).error ==
                           ResultJsonTree::OutOfStringStorage);
            SC_TEST_EXPECT(rootRollback.asString(root, value));
            SC_TEST_EXPECT(value == "ok");
            SC_TEST_EXPECT(rootRollback.setRoot(JsonValue::string("fit"), root));
            SC_TEST_EXPECT(rootRollback.asString(root, value));
            SC_TEST_EXPECT(value == "fit");

            JsonTreeNode arrayRollbackNodes[8];
            char         arrayRollbackStrings[8];
            JsonTree     arrayRollback;
            SC_TEST_EXPECT(arrayRollback.init(arrayRollbackNodes, arrayRollbackStrings));
            SC_TEST_EXPECT(arrayRollback.setRoot(JsonValue::array(), root));
            SC_TEST_EXPECT(arrayRollback.appendElement(root, JsonValue::int64(1)));
            SC_TEST_EXPECT(arrayRollback.appendElement(root, JsonValue::string("ok")));
            SC_TEST_EXPECT(arrayRollback.appendElement(root, JsonValue::string("this is too long")).error ==
                           ResultJsonTree::OutOfStringStorage);
            SC_TEST_EXPECT(arrayRollback.insertElement(root, 1, JsonValue::string("this is too long")).error ==
                           ResultJsonTree::OutOfStringStorage);
            SC_TEST_EXPECT(arrayRollback.setElement(root, 1, JsonValue::string("this is too long")).error ==
                           ResultJsonTree::OutOfStringStorage);
            JsonValueRef arrayValue;
            SC_TEST_EXPECT(arrayRollback.at(root, 1, arrayValue));
            SC_TEST_EXPECT(arrayRollback.asString(arrayValue, value));
            SC_TEST_EXPECT(value == "ok");
            SC_TEST_EXPECT(arrayRollback.appendElement(root, JsonValue::boolean(true)));
            SC_TEST_EXPECT(writer.init(output, writerStack));
            SC_TEST_EXPECT(arrayRollback.writeJson(writer, treeStack));
            SC_TEST_EXPECT(writer.written() == "[1,\"ok\",true]");

            JsonTreeNode pathRollbackNodes[8];
            char         pathRollbackStrings[16];
            JsonTree     pathRollback;
            SC_TEST_EXPECT(pathRollback.init(pathRollbackNodes, pathRollbackStrings));
            SC_TEST_EXPECT(pathRollback.setRoot(JsonValue::object(), root));
            JsonValueRef childObject;
            SC_TEST_EXPECT(pathRollback.setMember(root, "child", JsonValue::object(), childObject));
            SC_TEST_EXPECT(pathRollback.setMember(childObject, "leaf", JsonValue::string("ok")));
            SC_TEST_EXPECT(
                pathRollback.setPath("child.leaf", JsonValue::string("this is too long"), JsonPath_ExistingOnly)
                    .error == ResultJsonTree::OutOfStringStorage);
            SC_TEST_EXPECT(pathRollback.asString("child.leaf", value));
            SC_TEST_EXPECT(value == "ok");
            SC_TEST_EXPECT(
                pathRollback.setPath("child.new", JsonValue::string("this is too long"), JsonPath_CreateLeaf).error ==
                ResultJsonTree::OutOfStringStorage);
            SC_TEST_EXPECT(pathRollback.findPath("child.new", childObject).error == ResultJson::PathNotFound);
            SC_TEST_EXPECT(pathRollback.setPath("child.new", JsonValue::string("x"), JsonPath_CreateLeaf));

            char     movedStrings[64];
            JsonTree movableStrings;
            SC_TEST_EXPECT(movableStrings.init(nodes, tinyStrings));
            SC_TEST_EXPECT(movableStrings.setRoot(JsonValue::object(), root));
            SC_TEST_EXPECT(movableStrings.setMember(root, "x", JsonValue::string("ok")));
            SC_TEST_EXPECT(movableStrings.setMember(root, "long-name", JsonValue::string("long-value")).error ==
                           ResultJsonTree::OutOfStringStorage);
            SC_TEST_EXPECT(movableStrings.moveStringStorage(movedStrings));
            SC_TEST_EXPECT(movableStrings.setMember(root, "long-name", JsonValue::string("long-value")));

            JsonTreeNode compactNodes[8];
            char         compactStrings[20];
            JsonTree     compact;
            SC_TEST_EXPECT(compact.init(compactNodes, compactStrings));
            SC_TEST_EXPECT(compact.setRoot(JsonValue::object(), root));
            SC_TEST_EXPECT(compact.setMember(root, "name", JsonValue::string("long-value")));
            SC_TEST_EXPECT(compact.setMember(root, "name", JsonValue::string("ok")));
            SC_TEST_EXPECT(compact.setMember(root, "other", JsonValue::string("1234")).error ==
                           ResultJsonTree::OutOfStringStorage);
            SC_TEST_EXPECT(compact.compactStrings());
            SC_TEST_EXPECT(compact.setMember(root, "other", JsonValue::string("1234")));

            SC_TEST_EXPECT(writer.init(output, writerStack));
            SC_TEST_EXPECT(compact.writeJson(writer, treeStack));
            SC_TEST_EXPECT(writer.written() == "{\"name\":\"ok\",\"other\":\"1234\"}");
        }

        if (test_section("tree node reuse"))
        {
            JsonTreeNode nodes[3];
            char         strings[128];
            JsonTree     tree;
            SC_TEST_EXPECT(tree.init(nodes, strings));

            JsonValueRef root;
            SC_TEST_EXPECT(tree.setRoot(JsonValue::object(), root));
            JsonValueRef stable;
            SC_TEST_EXPECT(tree.setMember(root, "stable", JsonValue::object(), stable));
            JsonValueRef removed;
            SC_TEST_EXPECT(tree.setMember(root, "removed", JsonValue::object(), removed));
            SC_TEST_EXPECT(tree.remove(removed));

            JsonValueRef reused;
            SC_TEST_EXPECT(tree.setMember(root, "reused", JsonValue::object(), reused));
            SC_TEST_EXPECT(reused.index == removed.index);
            SC_TEST_EXPECT(reused.generation != removed.generation);

            JsonValueType type = JsonValue_Invalid;
            SC_TEST_EXPECT(tree.typeOf(removed, type).error == ResultJson::InvalidValue);
            SC_TEST_EXPECT(tree.typeOf(stable, type));
            SC_TEST_EXPECT(type == JsonValue_Object);
            SC_TEST_EXPECT(tree.typeOf(reused, type));
            SC_TEST_EXPECT(type == JsonValue_Object);

            JsonTreeIterator iterator;
            SC_TEST_EXPECT(tree.children(root, iterator));
            JsonValueRef iterated;
            SC_TEST_EXPECT(iterator.next(iterated));
            SC_TEST_EXPECT(tree.typeOf(iterated, type));
            SC_TEST_EXPECT(iterator.next(iterated));
            SC_TEST_EXPECT(tree.typeOf(iterated, type));
            SC_TEST_EXPECT(not iterator.next(iterated));

            JsonValueRef oldRoot = root;
            tree.clear();
            SC_TEST_EXPECT(tree.setRoot(JsonValue::array(), root));
            SC_TEST_EXPECT(root.index == oldRoot.index);
            SC_TEST_EXPECT(root.generation != oldRoot.generation);
            SC_TEST_EXPECT(tree.typeOf(oldRoot, type).error == ResultJson::InvalidValue);
        }

        if (test_section("tree movable storage"))
        {
            JsonTreeNode initialNodes[4];
            JsonTreeNode grownNodes[32];
            char         strings[256];
            JsonTree     tree;
            SC_TEST_EXPECT(tree.init(initialNodes, strings));

            JsonValueRef root;
            SC_TEST_EXPECT(tree.setRoot(JsonValue::object(), root));
            JsonValueRef values;
            SC_TEST_EXPECT(tree.setMember(root, "values", JsonValue::array(), values));
            SC_TEST_EXPECT(tree.appendElement(values, JsonValue::int64(1)));
            JsonValueRef nested;
            SC_TEST_EXPECT(tree.appendElement(values, JsonValue::object(), nested));

            SC_TEST_EXPECT(tree.appendElement(values, JsonValue::int64(2)).error == ResultJsonTree::OutOfNodeStorage);
            SC_TEST_EXPECT(tree.moveNodeStorage(grownNodes));
            SC_TEST_EXPECT(tree.appendElement(values, JsonValue::int64(2)));
            SC_TEST_EXPECT(tree.validate());

            char            output[128];
            JsonWriterStack writerStack[8];
            JsonWriter      writer;
            SC_TEST_EXPECT(writer.init(output, writerStack));
            JsonTreeStack stack[8];
            SC_TEST_EXPECT(tree.writeJson(writer, stack));
            SC_TEST_EXPECT(writer.written() == "{\"values\":[1,{},2]}");

            tree.clear();
            SC_TEST_EXPECT(tree.setRoot(JsonValue::nullValue(), root));

            JsonTreeNode smallNodes[2];
            JsonTreeNode largerNodes[4];
            char         smallStrings[8];
            char         largerStrings[32];
            JsonTree     movedBoth;
            SC_TEST_EXPECT(movedBoth.init(smallNodes, smallStrings));
            SC_TEST_EXPECT(movedBoth.setRoot(JsonValue::string("value"), root));
            SC_TEST_EXPECT(movedBoth.moveStorage(largerNodes, largerStrings));
            StringSpan value;
            SC_TEST_EXPECT(movedBoth.asString(root, value));
            SC_TEST_EXPECT(value == "value");
        }

        if (test_section("tree insert removeAll and exact sizing"))
        {
            JsonTreeNode  nodes[32];
            char          strings[256];
            JsonTreeStack treeStack[16];
            JsonTree      tree;
            SC_TEST_EXPECT(tree.init(nodes, strings));

            JsonValueRef root;
            SC_TEST_EXPECT(tree.setRoot(JsonValue::array(), root));
            SC_TEST_EXPECT(tree.appendElement(root, JsonValue::int64(1)));
            SC_TEST_EXPECT(tree.appendElement(root, JsonValue::int64(3)));
            SC_TEST_EXPECT(tree.insertElement(root, 1, JsonValue::int64(2)));
            SC_TEST_EXPECT(tree.insertElement(root, 0, JsonValue::string("zero")));
            SC_TEST_EXPECT(tree.insertElement(root, 4, JsonValue::boolean(false)));
            SC_TEST_EXPECT(tree.insertElement(root, 6, JsonValue::nullValue()).error == ResultJson::PathNotFound);

            char            output[256];
            JsonWriterStack writerStack[16];
            JsonWriter      writer;
            SC_TEST_EXPECT(writer.init(output, writerStack));
            SC_TEST_EXPECT(tree.writeJson(writer, treeStack));
            SC_TEST_EXPECT(writer.written() == "[\"zero\",1,2,3,false]");

            SC_TEST_EXPECT(tree.setRoot(JsonValue::object(), root));
            SC_TEST_EXPECT(tree.appendMember(root, "dup", JsonValue::int64(1)));
            SC_TEST_EXPECT(tree.appendMember(root, "other", JsonValue::boolean(true)));
            SC_TEST_EXPECT(tree.appendMember(root, "dup", JsonValue::int64(2)));
            size_t removed = 0;
            SC_TEST_EXPECT(tree.removeAll(root, "dup", removed));
            SC_TEST_EXPECT(removed == 2);
            SC_TEST_EXPECT(tree.removeAll(root, "missing", removed));
            SC_TEST_EXPECT(removed == 0);

            SC_TEST_EXPECT(writer.init(output, writerStack));
            SC_TEST_EXPECT(tree.writeJson(writer, treeStack));
            SC_TEST_EXPECT(writer.written() == "{\"other\":true}");

            Fixture fixture;
            SC_TEST_EXPECT(fixture.parse("{\"k\\u0065y\":\"A\\u0064a\",\"emoji\":\"\\uD834\\uDD1E\",\"n\":1.25}"));
            JsonTreeRequirements upper;
            JsonTreeRequirements exact;
            SC_TEST_EXPECT(JsonTree::estimateImportUpperBound(fixture.document, upper));
            SC_TEST_EXPECT(JsonTree::estimateImportExact(fixture.document, exact));
            SC_TEST_EXPECT(exact.nodes == upper.nodes);
            SC_TEST_EXPECT(exact.stringBytes == 20);
            SC_TEST_EXPECT(upper.stringBytes > exact.stringBytes);
        }

        if (test_section("tree path mutation"))
        {
            JsonTreeNode  nodes[96];
            char          strings[512];
            JsonTreeStack treeStack[16];
            JsonTree      tree;
            SC_TEST_EXPECT(tree.init(nodes, strings));

            JsonValueRef root;
            SC_TEST_EXPECT(tree.setRoot(JsonValue::object(), root));
            JsonValueRef users;
            SC_TEST_EXPECT(tree.setMember(root, "users", JsonValue::array(), users));
            JsonValueRef user0;
            JsonValueRef user1;
            SC_TEST_EXPECT(tree.appendElement(users, JsonValue::object(), user0));
            SC_TEST_EXPECT(tree.appendElement(users, JsonValue::object(), user1));
            SC_TEST_EXPECT(tree.setMember(user0, "name", JsonValue::string("Ada")));
            SC_TEST_EXPECT(tree.setMember(user1, "name", JsonValue::string("Grace")));
            SC_TEST_EXPECT(tree.setMember(user1, "active", JsonValue::boolean(true)));

            int64_t    userIndex[] = {1};
            StringSpan name;
            SC_TEST_EXPECT(tree.asString("users[{0}].name", Span<const int64_t>(userIndex), name));
            SC_TEST_EXPECT(name == "Grace");

            JsonValueType type = JsonValue_Invalid;
            SC_TEST_EXPECT(tree.typeOf("users[{0}].active", Span<const int64_t>(userIndex), type));
            SC_TEST_EXPECT(type == JsonValue_Bool);

            SC_TEST_EXPECT(tree.setPath("users[{0}].name", Span<const int64_t>(userIndex),
                                        JsonValue::string("Margaret"), JsonPath_ExistingOnly));
            SC_TEST_EXPECT(tree.setPath("users[{0}].age", Span<const int64_t>(userIndex), JsonValue::int64(37),
                                        JsonPath_CreateLeaf));
            SC_TEST_EXPECT(tree.setPath("users[{0}].score", Span<const int64_t>(userIndex),
                                        JsonValue::doubleValue(6.25), JsonPath_CreateLeaf));
            SC_TEST_EXPECT(tree.setPath("users[{0}][\"display.name\"]", Span<const int64_t>(userIndex),
                                        JsonValue::string("Rear Admiral"), JsonPath_CreateLeaf));
            SC_TEST_EXPECT(tree.asString("users[{0}][\"display.name\"]", Span<const int64_t>(userIndex), name));
            SC_TEST_EXPECT(name == "Rear Admiral");
            SC_TEST_EXPECT(tree.setPath("[\"root.key\"]", JsonValue::boolean(true), JsonPath_CreateLeaf));
            double score = 0.0;
            SC_TEST_EXPECT(tree.asDouble("users[{0}].score", Span<const int64_t>(userIndex), score));
            SC_TEST_EXPECT(score == 6.25);
            SC_TEST_EXPECT(tree.setPath("users[{0}].missing.deep", Span<const int64_t>(userIndex),
                                        JsonValue::string("x"), JsonPath_CreateLeaf)
                               .error == ResultJson::PathNotFound);
            SC_TEST_EXPECT(tree.setPath("users[{0}].tags[0]", Span<const int64_t>(userIndex), JsonValue::string("x"),
                                        JsonPath_CreateLeaf)
                               .error == ResultJson::PathNotFound);

            JsonValueRef roles;
            SC_TEST_EXPECT(tree.setPath("users[{0}].roles", Span<const int64_t>(userIndex), JsonValue::array(),
                                        JsonPath_CreateLeaf, roles));
            SC_TEST_EXPECT(tree.appendElement(roles, JsonValue::string("admin")));

            JsonValueRef profile;
            SC_TEST_EXPECT(tree.setPath("users[{0}].profile", Span<const int64_t>(userIndex), JsonValue::object(),
                                        JsonPath_CreateLeaf, profile));
            SC_TEST_EXPECT(tree.setMember(profile, "team", JsonValue::string("compiler")));
            SC_TEST_EXPECT(tree.removePath("users[{0}].active", Span<const int64_t>(userIndex)));
            SC_TEST_EXPECT(tree.findPath("users[{1}].name", Span<const int64_t>(userIndex), profile).error ==
                           ResultJson::InvalidPathIndex);
            SC_TEST_EXPECT(tree.findPath("users.{0}.name", Span<const int64_t>(userIndex), profile).error ==
                           ResultJson::InvalidPath);

            char            output[512];
            JsonWriterStack writerStack[16];
            JsonWriter      writer;
            SC_TEST_EXPECT(writer.init(output, writerStack));
            SC_TEST_EXPECT(tree.writeJson(writer, treeStack));
            SC_TEST_EXPECT(writer.written() ==
                           "{\"users\":[{\"name\":\"Ada\"},{\"name\":\"Margaret\",\"age\":37,\"score\":6.25e0,"
                           "\"display.name\":\"Rear Admiral\",\"roles\":[\"admin\"],\"profile\":{\"team\":"
                           "\"compiler\"}}],\"root.key\":true}");
        }

        if (test_section("tree application edit workload"))
        {
            Fixture fixture;
            SC_TEST_EXPECT(fixture.parse("{\"revision\":1,\"services\":[{\"id\":\"auth\",\"url\":\"http://auth\","
                                         "\"enabled\":true},{\"id\":\"cache\",\"url\":\"http://cache\","
                                         "\"enabled\":true}],\"labels\":{\"env\":\"dev\",\"owner\":\"core\"}}"));

            JsonTreeNode  nodes[48];
            char          strings[320];
            JsonTreeStack treeStack[12];
            JsonTree      tree;
            SC_TEST_EXPECT(tree.init(nodes, strings));
            SC_TEST_EXPECT(tree.import(fixture.document, treeStack));

            JsonValueRef services;
            JsonValueRef labels;
            SC_TEST_EXPECT(tree.findPath("services", services));
            SC_TEST_EXPECT(tree.findPath("labels", labels));

            JsonValueRef removedService;
            SC_TEST_EXPECT(tree.at(services, 1, removedService));

            JsonValueRef environment;
            SC_TEST_EXPECT(tree.find(labels, "env", environment));

            SC_TEST_EXPECT(tree.setMember(labels, "env", JsonValue::string("production")));
            SC_TEST_EXPECT(tree.find(labels, "env", environment));
            StringSpan text;
            SC_TEST_EXPECT(tree.asString(environment, text));
            SC_TEST_EXPECT(text == "production");

            SC_TEST_EXPECT(tree.setMember(labels, "region", JsonValue::string("eu-west")));

            int64_t firstService[] = {0};
            SC_TEST_EXPECT(tree.setPath("services[{0}].url", Span<const int64_t>(firstService),
                                        JsonValue::string("https://auth.internal"), JsonPath_ExistingOnly));
            SC_TEST_EXPECT(tree.setPath("services[{0}].retries", Span<const int64_t>(firstService), JsonValue::int64(3),
                                        JsonPath_CreateLeaf));
            SC_TEST_EXPECT(tree.removeAt(services, 1));
            JsonValueType removedType = JsonValue_Invalid;
            SC_TEST_EXPECT(tree.typeOf(removedService, removedType).error == ResultJson::InvalidValue);

            JsonValueRef metrics;
            SC_TEST_EXPECT(tree.appendElement(services, JsonValue::object(), metrics));
            SC_TEST_EXPECT(tree.setMember(metrics, "id", JsonValue::string("metrics")));
            SC_TEST_EXPECT(tree.setMember(metrics, "url", JsonValue::string("https://metrics.internal")));
            SC_TEST_EXPECT(tree.setMember(metrics, "enabled", JsonValue::boolean(false)));

            // Repeated application updates leave old strings behind until the caller
            // chooses to compact. A failed update is transactional and can be retried.
            bool compacted = false;
            for (size_t idx = 0; idx < 40; ++idx)
            {
                const StringSpan next = (idx % 2) == 0 ? StringSpan("canary") : StringSpan("production");
                ResultJsonTree   set  = tree.setMember(labels, "env", JsonValue::string(next));
                if (set.error == ResultJsonTree::OutOfStringStorage)
                {
                    SC_TEST_EXPECT(tree.compactStrings());
                    compacted = true;
                    SC_TEST_EXPECT(tree.setMember(labels, "env", JsonValue::string(next)));
                }
                SC_TEST_EXPECT(tree.validate());
            }
            SC_TEST_EXPECT(compacted);

            char            output[512];
            JsonWriterStack writerStack[12];
            JsonWriter      writer;
            SC_TEST_EXPECT(writer.init(output, writerStack));
            SC_TEST_EXPECT(tree.writeJson(writer, treeStack));
            SC_TEST_EXPECT(writer.isComplete());

            JsonToken       tokens[32];
            JsonParserStack parserStack[12];
            JsonDocument    edited;
            SC_TEST_EXPECT(JsonDocument::parse(writer.written(), tokens, parserStack, edited));
            int64_t revision = 0;
            int64_t retries  = 0;
            bool    enabled  = true;
            SC_TEST_EXPECT(edited.asInt64("revision", revision));
            SC_TEST_EXPECT(revision == 1);
            SC_TEST_EXPECT(edited.rawString("services[0].url", text));
            SC_TEST_EXPECT(text == "https://auth.internal");
            SC_TEST_EXPECT(edited.asInt64("services[0].retries", retries));
            SC_TEST_EXPECT(retries == 3);
            SC_TEST_EXPECT(edited.rawString("services[1].id", text));
            SC_TEST_EXPECT(text == "metrics");
            SC_TEST_EXPECT(edited.asBool("services[1].enabled", enabled));
            SC_TEST_EXPECT(not enabled);
            SC_TEST_EXPECT(edited.rawString("labels.env", text));
            SC_TEST_EXPECT(text == "production");
        }
    }
};
} // namespace SC

int main(int argc, const char* argv[])
{
    using namespace SC;
    Globals::init(Globals::Global, {1024 * 1024});
    Console                     console;
    TestReport::Output<Console> output = {console};
    TestReport                  report(output, argc, argv);
    if (not report.hasStartupFailure())
        JsonTreeTest test(report);
    return report.getTestReturnCode();
}
