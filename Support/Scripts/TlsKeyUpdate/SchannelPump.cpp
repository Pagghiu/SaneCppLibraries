// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include <winsock2.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <windows.h>

#include "../../../Libraries/Tls/Tls.h"
#include "../../../Libraries/Tls/TlsErrorFormatter.h"

namespace
{
bool check(bool success, const char* expression)
{
    if (not success)
        std::fprintf(stderr, "Schannel assertion failed: %s\n", expression);
    return success;
}

bool check(SC::Result result, const char* expression)
{
    if (not result)
    {
        char message[256] = {};
        (void)SC::formatTlsError(static_cast<SC::TlsError>(result.errorValue()), message);
        std::fprintf(stderr, "%s failed (error %u): %s\n", expression, result.errorValue(), message);
    }
    return static_cast<bool>(result);
}

#define REQUIRE(expression)                                                                                            \
    do                                                                                                                 \
    {                                                                                                                  \
        if (not check((expression), #expression))                                                                      \
            return false;                                                                                              \
    } while (false)

bool sendAll(SOCKET socket, const char* bytes, size_t remaining)
{
    while (remaining)
    {
        const int sent = send(socket, bytes, static_cast<int>(remaining), 0);
        if (sent <= 0)
            return false;
        bytes += sent;
        remaining -= static_cast<size_t>(sent);
    }
    return true;
}

bool exchange(SOCKET socket, SC::TlsConnection& tls)
{
    char   input[4096], echo = 0;
    size_t begin = 0, end = 0;
    int    echoes = 0;
    bool   queued = false;

    const ULONGLONG deadline = GetTickCount64() + 15000;
    while (GetTickCount64() < deadline)
    {
        auto state = tls.getState();
        if (state == SC::TlsConnectionState::Connected or state == SC::TlsConnectionState::Closing)
        {
            REQUIRE(tls.getInfo().negotiatedVersion == SC::TlsVersion::TLS13);
            size_t count = 0;
            if (not queued)
            {
                REQUIRE(tls.producePlaintext({&echo, 1}, count));
                queued = count != 0;
                REQUIRE(not queued or (echoes < 3 and echo == 'A' + echoes));
            }
            // Attempt the application write before draining any queued control output.
            if (queued)
            {
                REQUIRE(tls.consumePlaintext({&echo, 1}, count));
                REQUIRE(count <= 1);
                queued = count == 0;
                echoes += static_cast<int>(count);
            }
            if (tls.hasReceivedCloseNotify() and not tls.hasSentCloseNotify())
            {
                bool complete = false;
                REQUIRE(echoes == 3 and not queued);
                REQUIRE(tls.closeSession(complete));
            }
        }

        char   output[37];
        size_t count = 0;
        REQUIRE(tls.produceEncrypted(output, count));
        REQUIRE(count <= sizeof(output));
        if (count)
        {
            REQUIRE(sendAll(socket, output, count));
            continue;
        }
        if (tls.getState() == SC::TlsConnectionState::SessionClosed)
            return check(tls.hasReceivedCloseNotify() and tls.hasSentCloseNotify() and echoes == 3,
                         "authenticated close");
        if (begin == end)
        {
            const int received = recv(socket, input, static_cast<int>(sizeof(input)), 0);
            REQUIRE(received > 0);
            begin = 0;
            end   = static_cast<size_t>(received);
        }
        const size_t supplied = end - begin < 17 ? end - begin : 17;
        REQUIRE(tls.consumeEncrypted({input + begin, supplied}, count));
        REQUIRE(count != 0 and count <= supplied);
        begin += count;
    }
    return check(false, "pump deadline");
}

bool run(SOCKET socket, bool client)
{
    char    leaf[16384];
    wchar_t key[256], path[32768];

    SC::TlsBackend        backend;
    SC::TlsBackendOptions settings;
    settings.backend                   = SC::TlsBackendKind::Schannel;
    settings.requireServer             = not client;
    settings.requireClient             = client;
    settings.minimumVersion            = SC::TlsVersion::TLS13;
    settings.experimentalSchannelTLS13 = true;
    REQUIRE(backend.init(settings));
    SC::TlsConnection tls;
    REQUIRE(tls.init(backend));
    if (client)
    {
        SC::TlsClientOptions options;
        options.minimumVersion = options.maximumVersion = SC::TlsVersion::TLS13;
        options.serverName                              = "localhost";
        options.verifyMode                              = SC::TlsVerifyMode::InsecureNoVerify;
        REQUIRE(tls.startClient(options));
    }
    else
    {
        const DWORD nameSize = GetEnvironmentVariableW(L"SC_TLS_BORROWED_KEY_NAME", key, 256);
        const DWORD pathSize = GetEnvironmentVariableW(L"SC_TLS_BORROWED_LEAF_DER", path, 32768);
        REQUIRE(nameSize > 0 and nameSize < 256 and pathSize > 0 and pathSize < 32768);
        FILE* file = nullptr;
        REQUIRE(_wfopen_s(&file, path, L"rb") == 0);
        const size_t size = std::fread(leaf, 1, sizeof(leaf), file);
        const bool   read = std::fgetc(file) == EOF and not std::ferror(file);
        std::fclose(file);
        REQUIRE(read and size > 0);
        SC::TlsServerOptions options;
        options.minimumVersion = options.maximumVersion = SC::TlsVersion::TLS13;

        options.schannelBorrowedIdentity.leafCertificateDer = {leaf, size};
        options.schannelBorrowedIdentity.keyName = SC::StringSpan::fromNullTerminated(key, SC::StringEncoding::Utf16);
        REQUIRE(tls.startServer(options));
        // Supply the public fixture leaf to the peer's process-local trust store.
        const char length[] = {static_cast<char>(size >> 8), static_cast<char>(size)};
        REQUIRE(sendAll(socket, length, sizeof(length)) and sendAll(socket, leaf, size));
    }
    REQUIRE(exchange(socket, tls));
    REQUIRE(tls.close());
    REQUIRE(backend.close());
    return true;
}
} // namespace

int main(int argc, char** argv)
{
    if (argc != 3 or (std::strcmp(argv[1], "client") != 0 and std::strcmp(argv[1], "server") != 0))
        return 2;
    char*      end  = nullptr;
    const long port = std::strtol(argv[2], &end, 10);
    if (*end or port < 1 or port > 65535)
        return 2;
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
        return 1;
    const SOCKET socket     = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in  address    = {};
    address.sin_family      = AF_INET;
    address.sin_port        = htons(static_cast<u_short>(port));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    const DWORD timeout      = 10000;
    const char* timeoutBytes = reinterpret_cast<const char*>(&timeout);

    const bool ready = socket != INVALID_SOCKET and
                       setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, timeoutBytes, sizeof(timeout)) == 0 and
                       setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, timeoutBytes, sizeof(timeout)) == 0 and
                       connect(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
    if (not ready)
        std::fprintf(stderr, "Loopback connection failed: Winsock %d\n", WSAGetLastError());
    const bool success = ready and run(socket, std::strcmp(argv[1], "client") == 0);
    if (socket != INVALID_SOCKET)
        closesocket(socket);
    WSACleanup();
    if (success)
        std::printf("Schannel %s PASS (TLS 1.3, three echoes, authenticated close)\n", argv[1]);
    return success ? 0 : 1;
}
