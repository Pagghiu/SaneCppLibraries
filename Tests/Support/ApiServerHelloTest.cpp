// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Examples/ApiServer/ApiServerHello.h"
#include "Libraries/Testing/Testing.h"

namespace SC
{
namespace
{
struct HelloResponse
{
    int    status   = 0;
    size_t size     = 0;
    bool   complete = false;

    Result sendTextCopy(int code, StringSpan)
    {
        status = code;
        return Result(true);
    }

    Result sendJsonCopy(int code, StringSpan body)
    {
        status   = code;
        size     = body.sizeInBytes();
        complete = size > 0 and body.bytesWithoutTerminator()[size - 1] == '}';
        return Result(true);
    }
};
} // namespace

void runApiServerHelloTest(TestReport& report)
{
    TestCase test(report, "ApiServerHelloTest");
    if (test.test_section("hello response limits"))
    {
        char name[4086];
        for (char& byte : name)
            byte = 'a';
        auto check = [&](size_t length, int expected)
        {
            HelloResponse    response;
            const StringSpan input({name, length}, false, StringEncoding::Utf8);
            return sendApiServerHello(response, input) and response.status == expected and
                   (expected != 200 or (response.complete and response.size == 4096));
        };
        test.recordExpectation("exact fit", check(4084, 200));
        test.recordExpectation("closing brace overflow", check(4085, 414));
        test.recordExpectation("string overflow", check(4086, 414));
        name[0] = '"';
        test.recordExpectation("escaped exact fit", check(4083, 200));
        test.recordExpectation("escaped overflow", check(4084, 414));
        name[0] = static_cast<char>(0xff);
        test.recordExpectation("invalid UTF-8", check(1, 400));
        name[0] = static_cast<char>(0xc2);
        test.recordExpectation("truncated UTF-8", check(1, 400));
    }
}
} // namespace SC
