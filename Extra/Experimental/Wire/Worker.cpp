// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Libraries/AsyncStreams/AsyncStreams.cpp"
#include "Libraries/Containers/Vector.h"
#include "Libraries/ContainersReflection/ContainersSerialization.h"
#include "Libraries/ContainersReflection/MemorySerialization.h"
#include "Libraries/FileSystem/FileSystem.cpp"
#include "Libraries/Foundation/Foundation.cpp"
#include "Libraries/Json/JsonReader.cpp"
#include "Libraries/Json/JsonWriter.cpp"
#include "Libraries/Memory/Memory.cpp"
#include "Libraries/SerializationBinary/SerializationBinary.h"
#include "Libraries/SerializationText/SerializationJson.cpp"
#include "Libraries/Strings/Strings.cpp"
#include "Snapshot.h"

using namespace SC;

static Result process(StringView action, StringView path)
{
    FileSystem fs;
    SC_TRY(fs.init("."));
    Buffer source;
    SC_TRY(fs.read(path, source));
    Panel panel;
    if (action == "edit")
    {
        SC_TRY(SerializationJson::loadVersioned(panel, StringView(source.toSpanConst(), false, StringEncoding::Utf8)));
    }
    else
    {
        SC_TRY(SerializationBinary::loadVersionedWithSchema(panel, source.toSpanConst()));
    }

    SC_TRY(panel.controls.size() <= 32);
    for (auto& c : panel.controls)
    {
        SC_TRY(valid(c) and c.label.view().sizeInBytes() <= 24);
        SC_TRY(c.kind >= 0 and c.kind <= 4 and c.color >= 0 and c.color <= 4);
    }
    Buffer text;
    SC_TRY(SerializationJson::write(panel, text));
    SC_TRY(text.size() <= 16384);
    if (action == "verify")
        return fs.write("verified.json", text.toSpanConst());

    Control control;
    Buffer  defaults, data;
    SC_TRY(valid(control));
    SC_TRY(SerializationJson::write(control, defaults));
    SC_TRY(SerializationBinary::writeWithSchema(panel, data));
    SC_TRY(data.size() <= 32768);
    SC_TRY(fs.write("defaults.json", defaults.toSpanConst()));
    char       storage[sizeof(ControlSchema) + sizeof(Vec2Schema) + 2];
    StringView schema;
    SC_TRY(StringBuilder::formatTo(storage, schema, "[{},{}]", StringView(ControlSchema), StringView(Vec2Schema)));
    SC_TRY(fs.write("schema.json", schema.toCharSpan()));
    SC_TRY(fs.write("pending.json", text.toSpanConst()));
    return fs.write("pending.bin", data.toSpanConst());
}

int main(int argc, char** argv)
{
    Globals::init(Globals::Global);
    if (argc != 3)
        return 1;
    return process(StringView::fromNullTerminated(argv[1], StringEncoding::Utf8),
                   StringView::fromNullTerminated(argv[2], StringEncoding::Utf8))
               ? 0
               : 1;
}
