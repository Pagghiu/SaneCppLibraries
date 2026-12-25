// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "../../Libraries/Json/JsonWriter.h"

namespace SC
{
template <typename Connection>
Result sendApiServerHello(Connection& connection, StringSpan name)
{
    char            responseStorage[4096];
    JsonWriterStack writerStack[1];
    JsonWriter      writer;
    SC_TRY(writer.init(responseStorage, writerStack));
    SC_TRY(writer.beginObject());
    SC_TRY(writer.key("hello"));

    ResultJson result = writer.string(name);
    if (result)
        result = writer.endObject();
    if (result.error == ResultJson::OutOfOutputStorage)
        return connection.sendTextCopy(414, "name is too long\n");
    if (result.error == ResultJson::InvalidUtf8 or result.error == ResultJson::UnexpectedEnd or
        result.error == ResultJson::UnsupportedEncoding)
        return connection.sendTextCopy(400, "invalid name\n");
    SC_TRY(result);
    return connection.sendJsonCopy(200, writer.written());
}
} // namespace SC
