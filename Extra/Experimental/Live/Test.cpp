// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "../../../Libraries/Http/HttpParser.cpp"
#include "../../../Libraries/Http/HttpWebSocket.cpp"
#include "../../../Libraries/Socket/Socket.cpp"
#include "../../../Libraries/Strings/Strings.cpp"
#include "Protocol.h"
#include "Request.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned    port;
static char        response[sizeof(Frame) + 1024];
static Frame       result, previous;
static PackedFrame packed;

static bool sendRequest(SC::SocketDescriptor& socket, SC::SocketClient& client, SC::StringView path,
                        SC::StringView body, SC::StringView extra = {})
{
    if (not socket.create(SC::SocketFlags::AddressFamilyIPV4, SC::SocketFlags::SocketStream,
                          SC::SocketFlags::ProtocolTcp) or
        not client.connect("127.0.0.1", static_cast<SC::uint16_t>(port)))
        return false;
    char           headers[1024];
    SC::StringView message;
    if (not SC::StringBuilder::formatTo(headers, message,
                                        "{} {} HTTP/1.1\r\nHost: 127.0.0.1:{}\r\nOrigin: "
                                        "http://127.0.0.1:{}\r\nX-SC-Live: 1\r\n{}Content-Length: {}\r\n\r\n",
                                        body.isEmpty() ? "GET" : "POST", path, port, port, extra, body.sizeInBytes()) or
        not client.write(message.toCharSpan()) or (not body.isEmpty() and not client.write(body.toCharSpan())))
        return false;
    return true;
}

static bool receiveResponse(SC::SocketClient& client, SC::StringView path, unsigned expected)
{
    SC::HttpParser parser;
    parser.type   = SC::HttpParser::Type::Response;
    size_t offset = 0, received = 0;
    for (;;)
    {
        SC::Span<char> got;
        if (received == sizeof(response) or
            not client.readWithTimeout({response + received, sizeof(response) - received}, got, 10000) or got.empty())
            return false;
        received += got.sizeInBytes();
        while (offset < received and
               not(parser.state == SC::HttpParser::State::Result and parser.token == SC::HttpParser::Token::HeadersEnd))
        {
            size_t               used = 0;
            SC::Span<const char> token;
            if (not parser.parse({response + offset, received - offset}, used, token) or not used)
                return false;
            offset += used;
        }
        if (parser.state == SC::HttpParser::State::Result and parser.token == SC::HttpParser::Token::HeadersEnd and
            received - offset >= parser.contentLength)
            break;
    }
    if (parser.statusCode != expected)
        return false;
    if (expected != 200 or not path.startsWith("/frame?"))
        return true;
    unsigned count;
    float    dt;
    int      mode;
    if (not frameRequest(path.sliceStart(7), count, dt, mode))
        return false;
    if (mode == 8)
    {
        if (count != result.header.count or parser.contentLength != frameSize(count, DensityA))
            return false;
        static unsigned bins[gridSize];
        memset(bins, 0, sizeof(bins));
        for (unsigned i = 0; i < count; ++i)
        {
            const auto& p = result.xy[i];
            if (p.x >= -2 and p.x < 2 and p.y >= -2 and p.y < 2)
            {
                unsigned x = unsigned((2 + p.x) * gridSide / 4);
                unsigned y = unsigned((2 + p.y) * gridSide / 4);
                if (x < gridSide and y < gridSide)
                    ++bins[y * gridSide + x];
            }
        }
        for (unsigned i = 0; i < gridSize; ++i)
            if (static_cast<unsigned char>(response[offset + 8 + i]) != (bins[i] > 255 ? 255 : bins[i]))
                return false;
        return true;
    }
    const bool small = mode == 3 or mode == 4 or mode == 7;
    if (count > capacity or parser.contentLength != frameSize(count, small ? SamplePacked : Sample))
        return false;
    if (small)
    {
        memcpy(&packed, response + offset, parser.contentLength);
        return packed.header.count == count and packed.header.ms >= 0;
    }
    memcpy(&result, response + offset, parser.contentLength);
    return result.header.count == count and result.header.ms >= 0;
}

static bool request(SC::StringView path, SC::StringView body = {}, unsigned expected = 200)
{
    SC::SocketDescriptor socket;
    SC::SocketClient     client(socket);
    return sendRequest(socket, client, path, body) and receiveResponse(client, path, expected);
}

// Exercise four outstanding requests on one connection. Compare all responses
// with frozen HTTP coordinates, excluding the timing fields.
static bool checkStream(bool disconnectEarly)
{
    SC::SocketDescriptor socket;
    SC::SocketClient     client(socket);
    if (not socket.create(SC::SocketFlags::AddressFamilyIPV4, SC::SocketFlags::SocketStream,
                          SC::SocketFlags::ProtocolTcp) or
        not client.connect("127.0.0.1", static_cast<SC::uint16_t>(port)))
        return false;
    char           headers[512];
    SC::StringView message;
    if (not SC::StringBuilder::formatTo(
            headers, message,
            "GET /stream HTTP/1.1\r\nHost: 127.0.0.1:{}\r\nOrigin: http://127.0.0.1:{}\r\nConnection: "
            "Upgrade\r\nUpgrade: "
            "websocket\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n",
            port, port) or
        not client.write(message.toCharSpan()))
        return false;
    size_t n = 0;
    do
    {
        SC::Span<char> got;
        if (n >= sizeof(headers) - 1 or not client.readWithTimeout({headers + n, sizeof(headers) - 1 - n}, got, 2000) or
            got.empty())
            return false;
        n += got.sizeInBytes();
        message = SC::StringView({headers, n}, false, SC::StringEncoding::Ascii);
    } while (not message.containsString("\r\n\r\n"));
    if (not message.startsWith("HTTP/1.1 101 ") or
        not message.containsString("Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n"))
        return false;

    SC::HttpWebSocketEndpoint endpoint;
    endpoint.reset(SC::HttpWebSocketEndpointRole::Client);
    char                 storage[128];
    SC::Span<const char> encoded;
    const SC::StringView queries[] = {"3000000,0,7", "3000000,0,7", "3000000,0,7", "3000000,0,0"};
    for (unsigned i = 0; i < 4; ++i)
    {
        const SC::uint8_t mask[] = {31, 45, 87, static_cast<SC::uint8_t>(i)};
        if (not endpoint.sendData(SC::HttpWebSocketOpcode::Text, queries[i].toCharSpan(), true, mask, storage,
                                  encoded) or
            not client.write(encoded))
            return false;
    }
    // A separate HTTP request must complete while the stream has outstanding frames.
    if (not request("/info"))
        return false;
    if (disconnectEarly)
    {
        char           first[128];
        SC::Span<char> part;
        return client.readWithTimeout(first, part, 5000) and not part.empty();
    }
    unsigned index              = 0;
    size_t   offset             = 0;
    endpoint.onDataFramePayload = [&](SC::HttpWebSocketOpcode opcode, SC::Span<char> part, bool last)
    {
        if (index >= 4 or opcode != SC::HttpWebSocketOpcode::Binary or part.sizeInBytes() > sizeof(response) - offset)
            return SC::Result(false);
        memcpy(response + offset, part.data(), part.sizeInBytes());
        offset += part.sizeInBytes();
        if (last)
        {
            const size_t size      = frameSize(3000000, index < 3 ? LivePacked : Advance);
            const void*  reference = index < 3 ? (const void*)&packed : (const void*)&result;
            if (offset != 4 + size or memcmp(response + 8, (const char*)reference + 4, size - 4) != 0)
                return SC::Result(false);
            ++index;
            offset = 0;
        }
        return SC::Result(true);
    };
    while (index < 4)
    {
        char           input[16384];
        SC::Span<char> got;
        size_t         used = 0;
        if (not client.readWithTimeout(input, got, 5000) or got.empty() or not endpoint.receive(got, used) or
            used != got.sizeInBytes())
            return false;
    }
    return true;
}

static bool unchanged()
{
    return previous.header.count == result.header.count and
           memcmp(previous.xy, result.xy, result.positions(result.header.count).sizeInBytes()) == 0;
}
#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (not(expr))                                                                                                 \
        {                                                                                                              \
            fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #expr);                                               \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (false)

int main()
{
    CHECK(livePort(port));
    CHECK(request("/"));
    {
        // The HTTP parser closes the connection before routing a request with duplicate lengths.
        SC::SocketDescriptor socket;
        SC::SocketClient     client(socket);
        CHECK(sendRequest(socket, client, "/info", {}, "cOnTeNt-LeNgTh: 0\r\n"));
        SC::Span<char> received;
        CHECK(client.readWithTimeout(response, received, 2000));
        CHECK(received.empty());
    }
    CHECK(request("/frame?invalid", {}, 400));
    CHECK(request("/info"));
    // Growing through a partial batch must produce the same seed order as a fresh worker.
    CHECK(request("/frame?75001,0,1"));
    CHECK(request("/frame?100000,0,1"));
    previous = result;
    CHECK(request("/frame?65536,0,1"));
    CHECK(request("/build", "r\ns + t * 0.22 + 0.4 * sin(t + 3 * r)"));
    CHECK(request("/frame?100000,0,1") and unchanged());
    CHECK(request("/frame?1000000,0,1"));
    CHECK(request("/frame?1000000,0.02,5"));
    previous = result;
    CHECK(request("/frame?1000000,0,1"));
    CHECK(request("/frame?1000000,0.02,0") and unchanged());
    const SC::StringView invalid[] = {"r\ncos(", "r\nunknown", "r;\nt",    "r\ns\n",
                                      "r\n.",    "r\n1e100",   "r\ns\0+1", "r\n1234567890123"};
    for (auto rule : invalid)
        CHECK(request("/build", rule, 400));
    const SC::StringView rules[] = {"0.62 + 0.17 * sin(7 * a + t) * r\na + 0.12 * t",
                                    "0.8 * cos(3 * a + t * 0.4) + 0.24 * r\na + 0.23 * t",
                                    "r\ns + t * 0.22 + 0.4 * sin(t + 3 * r)"};
    for (auto rule : rules)
    {
        CHECK(request("/frame?1000000,0,4"));
        CHECK(request("/build", rule));
        CHECK(request("/frame?1000000,0,0") and unchanged());
        CHECK(request("/frame?1000000,0.02,0"));
        previous = result;
    }
    CHECK(request("/frame?2000000,0.016,2"));
    CHECK(request("/frame?2000000,0,3"));
    for (unsigned i = 0; i < result.header.count; i++)
    {
        CHECK(fabsf(result.xy[i].x - packed.coordinates[i * 2] / 4095.f) < 0.000245f);
        CHECK(fabsf(result.xy[i].y - packed.coordinates[i * 2 + 1] / 4095.f) < 0.000245f);
    }
    CHECK(request("/frame?1000000,0,0") and unchanged());
    CHECK(request("/frame?3000000,0.02,0"));
    previous = result;
    CHECK(request("/frame?3000000,0,4"));
    CHECK(checkStream(true));
    CHECK(checkStream(false));
    CHECK(request("/frame?3000000,0,7"));
    CHECK(request("/frame?3000000,0,8"));
    // A larger sample prepares seeds without changing the live count. A second
    // edit can arrive before the first replacement has advanced a single frame.
    CHECK(request("/frame?3000001,0.016,2"));
    CHECK(request("/build", rules[0]));
    CHECK(request("/build", rules[1]));
    CHECK(request("/frame?3000000,0,0") and unchanged());
    // Grow beyond the last prepared batch and compare the new positions
    // with a reset using the same orbit after another swap.
    CHECK(request("/frame?3050000,0,1"));
    previous = result;
    CHECK(request("/build", rules[1]));
    CHECK(request("/frame?3050000,0,1") and unchanged());
    // Grow the seed table and advance while the edit is outstanding. The
    // replacement must preserve the latest positions regardless of scheduling.
    SC::SocketDescriptor socket;
    SC::SocketClient     client(socket);
    CHECK(sendRequest(socket, client, "/build", rules[2]));
    CHECK(request("/frame?3100000,0.016,0"));
    previous = result;
    CHECK(receiveResponse(client, "/build", 200));
    CHECK(request("/frame?3100000,0,0") and unchanged());
    puts("PASS - Sane HTTP, WebSocket, shared frames, density grid, parallel updates, worker swaps, packed frames and "
         "benchmark isolation");
}
