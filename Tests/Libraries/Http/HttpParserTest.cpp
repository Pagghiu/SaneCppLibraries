// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Libraries/Http/HttpParser.h"
#include "Libraries/Containers/Vector.h"
#include "Libraries/Memory/Buffer.h"
#include "Libraries/Memory/String.h"
#include "Libraries/Strings/StringBuilder.h"
#include "Libraries/Testing/Testing.h"
#include "Libraries/Time/Time.h"

namespace SC
{
static bool resultHasHttpError(Result result, HttpError expected)
{
    return not result and result.category() == HttpResultCategory and
           result.errorValue() == static_cast<uint32_t>(expected);
}

struct HttpParserTest : public TestCase
{
    HttpParserTest(SC::TestReport& report) : TestCase(report, "HttpParserTest")
    {
        if (test_section("connection tokens"))
        {
            auto check = [&](StringView wire, bool persistent)
            {
                HttpParser parser;
                for (char byte : wire.toCharSpan())
                {
                    Span<const char> parsed;
                    size_t           consumed = 0;
                    SC_TEST_EXPECT(parser.parse({&byte, 1}, consumed, parsed));
                    SC_TEST_EXPECT(consumed == 1);
                }
                SC_TEST_EXPECT(parser.connectionKeepAlive == persistent);
            };
            check("GET / HTTP/1.1\r\nConnection: closer, disclose\r\n\r\n", true);
            check("GET / HTTP/1.1\r\nConnection: upgrade,\tCLOSE , keep-alive\r\n\r\n", false);
            check("GET / HTTP/1.1\r\nConnection: upgrade\r\nconnection: close\r\n\r\n", false);
        }
        if (test_section("request GET"))
        {
            HttpParser parser;
            parser.method = HttpParser::Method::HttpPUT;
            testRequest(parser,
                        "GET /asd HTTP/1.1\r\n"
                        "User-agent: Mozilla/1.1\r\n"
                        "Host:   github.com\r\n"
                        "\r\n",
                        "GET");
            SC_TEST_EXPECT(parser.method == HttpParser::Method::HttpGET);
        }
        if (test_section("request POST"))
        {
            HttpParser parser;
            parser.method = HttpParser::Method::HttpPUT;
            testRequest(parser,
                        "POST /asd HTTP/1.1\r\n"
                        "User-agent: Mozilla/1.1\r\n"
                        "Host:   github.com\r\n"
                        "\r\n",
                        "POST");
            SC_TEST_EXPECT(parser.method == HttpParser::Method::HttpPOST);
        }
        if (test_section("request HEAD"))
        {
            HttpParser parser;
            parser.method = HttpParser::Method::HttpPUT;
            testRequest(parser,
                        "HEAD /asd HTTP/1.1\r\n"
                        "User-agent: Mozilla/1.1\r\n"
                        "Host:   github.com\r\n"
                        "\r\n",
                        "HEAD");
            SC_TEST_EXPECT(parser.method == HttpParser::Method::HttpHEAD);
        }
        if (test_section("request PUT"))
        {
            HttpParser parser;
            parser.method = HttpParser::Method::HttpPOST;
            testRequest(parser,
                        "PUT /asd HTTP/1.1\r\n"
                        "User-agent: Mozilla/1.1\r\n"
                        "Host:   github.com\r\n"
                        "\r\n",
                        "PUT");
            SC_TEST_EXPECT(parser.method == HttpParser::Method::HttpPUT);
        }
        if (test_section("request PATCH"))
        {
            HttpParser parser;
            parser.method = HttpParser::Method::HttpGET;
            testRequest(parser,
                        "PATCH /asd HTTP/1.1\r\n"
                        "User-agent: Mozilla/1.1\r\n"
                        "Host:   github.com\r\n"
                        "\r\n",
                        "PATCH");
            SC_TEST_EXPECT(parser.method == HttpParser::Method::HttpPATCH);
        }
        if (test_section("request DELETE"))
        {
            HttpParser parser;
            parser.method = HttpParser::Method::HttpGET;
            testRequest(parser,
                        "DELETE /asd HTTP/1.1\r\n"
                        "User-agent: Mozilla/1.1\r\n"
                        "Host:   github.com\r\n"
                        "\r\n",
                        "DELETE");
            SC_TEST_EXPECT(parser.method == HttpParser::Method::HttpDELETE);
        }
        if (test_section("request OPTIONS"))
        {
            HttpParser parser;
            parser.method = HttpParser::Method::HttpGET;
            testRequest(parser,
                        "OPTIONS /asd HTTP/1.1\r\n"
                        "User-agent: Mozilla/1.1\r\n"
                        "Host:   github.com\r\n"
                        "\r\n",
                        "OPTIONS");
            SC_TEST_EXPECT(parser.method == HttpParser::Method::HttpOPTIONS);
        }
        if (test_section("response"))
        {
            HttpParser parser;
            parser.type = HttpParser::Type::Response;

            const StringView originalString = "HTTP/1.1   200   OK\r\n"
                                              "Server: nginx/1.2.1\r\n"
                                              "content-type: text/html\r\n"
                                              "content-length: 8\r\n"
                                              "Connection: close\r\n"
                                              "\r\n"
                                              "<html />";

            // Test the streaming parser sending a single character at time
            size_t position  = 0;
            size_t readBytes = 0;

            int numMatches[9] = {0};

            size_t length = 1;
            Buffer currentField;
            while (true)
            {
                length = min(length, originalString.sizeInBytes());

                const StringView sv = {
                    {originalString.bytesWithoutTerminator() + position, length}, false, originalString.getEncoding()};
                Span<const char> parsedData;
                SC_TEST_EXPECT(parser.parse(sv.toCharSpan(), readBytes, parsedData));
                SC_TEST_EXPECT(currentField.append(parsedData));
                position += readBytes;
                if (parser.state == HttpParser::State::Finished)
                    break;
                if (parser.state == HttpParser::State::Result)
                {
                    const StringView parsed(currentField.toSpan(), false, StringEncoding::Ascii);
                    switch (parser.token)
                    {
                    case HttpParser::Token::Method: break;
                    case HttpParser::Token::Url: break;

                    case HttpParser::Token::Version: {
                        SC_TEST_EXPECT(parsed == "HTTP/1.1");
                        break;
                    }
                    case HttpParser::Token::HeaderName: {
                        switch (numMatches[static_cast<int>(HttpParser::Token::HeaderName)])
                        {
                        case 0: SC_TEST_EXPECT(parsed == "Server"); break;
                        case 1: SC_TEST_EXPECT(parsed == "content-type"); break;
                        case 2: SC_TEST_EXPECT(parsed == "content-length"); break;
                        case 3: SC_TEST_EXPECT(parsed == "Connection"); break;
                        }
                        switch (numMatches[static_cast<int>(HttpParser::Token::HeaderName)])
                        {
                        case 1: SC_TEST_EXPECT(parser.matchesHeader(HttpParser::HeaderType::ContentType)); break;
                        case 2: SC_TEST_EXPECT(parser.matchesHeader(HttpParser::HeaderType::ContentLength)); break;
                        case 3: SC_TEST_EXPECT(parser.matchesHeader(HttpParser::HeaderType::Connection)); break;
                        default:
                            SC_TEST_EXPECT(not parser.matchesHeader(HttpParser::HeaderType::ContentType));
                            SC_TEST_EXPECT(not parser.matchesHeader(HttpParser::HeaderType::ContentLength));
                            SC_TEST_EXPECT(not parser.matchesHeader(HttpParser::HeaderType::Connection));
                            break;
                        }
                        break;
                    }
                    case HttpParser::Token::HeaderValue: {
                        switch (numMatches[static_cast<int>(HttpParser::Token::HeaderValue)])
                        {
                        case 0: SC_TEST_EXPECT(parsed == "nginx/1.2.1"); break;
                        case 1: SC_TEST_EXPECT(parsed == "text/html"); break;
                        case 2: SC_TEST_EXPECT(parsed == "8"); break;
                        case 3: SC_TEST_EXPECT(parsed == "close"); break;
                        }
                        break;
                    }
                    case HttpParser::Token::HeadersEnd: break;
                    case HttpParser::Token::StatusCode: {
                        SC_TEST_EXPECT(parsed == "200");
                        break;
                    }
                    case HttpParser::Token::StatusString: {
                        SC_TEST_EXPECT(parsed == "OK");
                        break;
                    }
                    case HttpParser::Token::Body: {
                        SC_TEST_EXPECT(parsed == "<html />");
                        break;
                    }
                    }
                    numMatches[static_cast<int>(parser.token)]++;
                    currentField.clear();
                }
            }
            SC_TEST_EXPECT(parser.state == HttpParser::State::Finished);
            SC_TEST_EXPECT(parser.statusCode == 200);
            SC_TEST_EXPECT(parser.contentLength == 8);
            SC_TEST_EXPECT(parser.connectionKeepAlive == false);

            SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::Method)] == 0);
            SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::Url)] == 0);
            SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::StatusCode)] == 1);
            SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::StatusString)] == 1);
            SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::Version)] == 1);
            SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::HeaderName)] == 4);
            SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::HeaderValue)] == 4);
            SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::HeadersEnd)] == 1);
            SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::Body)] == 1);
        }
        if (test_section("request large Content-Length"))
        {
            constexpr StringView originalString = "POST /asd HTTP/1.1\r\n"
                                                  "Content-Length: 4294967297\r\n"
                                                  "\r\n";

            HttpParser parser;
            parser.type = HttpParser::Type::Request;

            Span<const char> remaining = originalString.toCharSpan();
            size_t           readBytes = 0;
            while (parser.state != HttpParser::State::Finished)
            {
                Span<const char> parsedData;
                SC_TEST_EXPECT(parser.parse(remaining, readBytes, parsedData));
                SC_TEST_EXPECT(readBytes <= remaining.sizeInBytes());
                SC_TEST_EXPECT(remaining.sliceStart(readBytes, remaining));
            }

            SC_TEST_EXPECT(parser.contentLength == 4294967297ULL);
        }
        if (test_section("empty input and malformed syntax"))
        {
            HttpParser       parser;
            size_t           readBytes  = 99;
            Span<const char> parsedData = StringSpan("old").toCharSpan();
            SC_TEST_EXPECT(parser.parse({}, readBytes, parsedData));
            SC_TEST_EXPECT(readBytes == 0);
            SC_TEST_EXPECT(parsedData.empty());
            SC_TEST_EXPECT(parser.state == HttpParser::State::Parsing);

            SC_TEST_EXPECT(resultHasHttpError(parser.parse("X / HTTP/1.1\r\n\r\n", readBytes, parsedData),
                                              HttpError::ParserMethodMalformed));

            HttpParser response;
            response.type = HttpParser::Type::Response;
            SC_TEST_EXPECT(
                resultHasHttpError(response.parse("BAD", readBytes, parsedData), HttpError::ParserVersionMalformed));
        }
        if (test_section("benchmark contiguous request"))
        {
            benchmarkContiguousRequest();
        }
    }

    void benchmarkContiguousRequest();
    void testRequest(HttpParser& parser, const StringView originalString, const StringView expectedMethodView);
};

void HttpParserTest::benchmarkContiguousRequest()
{
    constexpr StringView request = "GET /search/groups_6.js HTTP/1.1\r\n"
                                   "User-Agent: wrk-parser\r\n"
                                   "Accept: */*\r\n"
                                   "Accept-Language: en-US,en;q=0.9\r\n"
                                   "Accept-Encoding: gzip, deflate\r\n"
                                   "Cache-Control: no-cache\r\n"
                                   "Pragma: no-cache\r\n"
                                   "DNT: 1\r\n"
                                   "Upgrade-Insecure-Requests: 1\r\n"
                                   "X-Test-A: 1234567890\r\n"
                                   "X-Test-B: abcdefghijklmnopqrstuvwxyz\r\n"
                                   "\r\n";
#if SC_CONFIGURATION_DEBUG
    constexpr int64_t iterations = 20000;
#else
    constexpr int64_t iterations = 100000;
#endif

    Time::Monotonic start = Time::Monotonic::now();
    for (int64_t idx = 0; idx < iterations; ++idx)
    {
        HttpParser parser;
        parser.type = HttpParser::Type::Request;

        Span<const char> remaining = request.toCharSpan();
        size_t           readBytes = 0;
        while (parser.state != HttpParser::State::Finished)
        {
            Span<const char> parsedData;
            if (not parser.parse(remaining, readBytes, parsedData))
            {
                SC_TEST_EXPECT(false);
                return;
            }
            if (readBytes > 0)
            {
                if (readBytes > remaining.sizeInBytes())
                {
                    SC_TEST_EXPECT(false);
                    return;
                }
                if (not remaining.sliceStart(readBytes, remaining))
                {
                    SC_TEST_EXPECT(false);
                    return;
                }
            }
            else
            {
                if (parser.state != HttpParser::State::Finished)
                {
                    SC_TEST_EXPECT(false);
                    return;
                }
                break;
            }
        }
        if (parser.method != HttpParser::Method::HttpGET)
        {
            SC_TEST_EXPECT(false);
            return;
        }
    }
    const Time::Milliseconds elapsed = Time::Monotonic::now().subtractExact(start);

    const int64_t requestsPerSecond =
        elapsed.ms > 0 ? static_cast<int64_t>(iterations * 1000 / elapsed.ms) : static_cast<int64_t>(iterations);
    String reportString;
    SC_ASSERT_RELEASE(StringBuilder::create(reportString)
                          .append("HttpParser benchmark contiguous request: iterations={} elapsed={}ms req/s={}\n",
                                  iterations, elapsed.ms, requestsPerSecond));
    report.console.print(reportString.view());
    SC_TEST_EXPECT(true);
}

void HttpParserTest::testRequest(HttpParser& parser, const StringView originalString,
                                 const StringView expectedMethodView)
{
    parser.type = HttpParser::Type::Request;
    // Test the streaming parser sending a single character at time
    size_t position  = 0;
    size_t readBytes = 0;

    int numMatches[9] = {0};

    size_t length = 1;
    Buffer currentField;
    while (true)
    {
        length = min(length, originalString.sizeInBytes());

        const StringView sv = {
            {originalString.bytesWithoutTerminator() + position, length}, false, originalString.getEncoding()};
        Span<const char> parsedData;
        SC_TEST_EXPECT(parser.parse(sv.toCharSpan(), readBytes, parsedData));
        position += readBytes;
        if (parser.state == HttpParser::State::Finished)
            break;
        SC_TEST_EXPECT(currentField.append(parsedData));
        if (parser.state == HttpParser::State::Result)
        {
            const StringView parsed(currentField.toSpan(), false, StringEncoding::Ascii);
            switch (parser.token)
            {
            case HttpParser::Token::Method: {
                SC_TEST_EXPECT(parsed == expectedMethodView);
                break;
            }
            case HttpParser::Token::Url: {
                SC_TEST_EXPECT(parsed == "/asd");
                break;
            }
            case HttpParser::Token::Version: {
                SC_TEST_EXPECT(parsed == "HTTP/1.1");
                break;
            }
            case HttpParser::Token::HeaderName: {
                switch (numMatches[static_cast<int>(HttpParser::Token::HeaderName)])
                {
                case 0: SC_TEST_EXPECT(parsed == "User-agent"); break;
                case 1: SC_TEST_EXPECT(parsed == "Host"); break;
                }
                break;
            }
            case HttpParser::Token::HeaderValue: {
                switch (numMatches[static_cast<int>(HttpParser::Token::HeaderValue)])
                {
                case 0: SC_TEST_EXPECT(parsed == "Mozilla/1.1"); break;
                case 1: SC_TEST_EXPECT(parsed == "github.com"); break;
                }
                break;
            }
            case HttpParser::Token::HeadersEnd: break;
            case HttpParser::Token::StatusCode: break;
            case HttpParser::Token::StatusString: break;
            case HttpParser::Token::Body: break;
            }
            numMatches[static_cast<int>(parser.token)]++;
            currentField.clear();
        }
    }
    SC_TEST_EXPECT(parser.state == HttpParser::State::Finished);

    SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::Method)] == 1);
    SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::Url)] == 1);
    SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::Version)] == 1);
    SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::HeaderName)] == 2);
    SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::HeaderValue)] == 2);
    SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::HeadersEnd)] == 1);
    SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::StatusCode)] == 0);
    SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::StatusString)] == 0);
    SC_TEST_EXPECT(numMatches[static_cast<int>(HttpParser::Token::Body)] == 0);

    readBytes                = 99;
    Span<const char> ignored = StringSpan("old").toCharSpan();
    SC_TEST_EXPECT(parser.parse("ignored", readBytes, ignored));
    SC_TEST_EXPECT(readBytes == 0);
    SC_TEST_EXPECT(ignored.empty());
    SC_TEST_EXPECT(parser.state == HttpParser::State::Finished);
}

void runHttpParserTest(SC::TestReport& report) { HttpParserTest test(report); }
} // namespace SC
