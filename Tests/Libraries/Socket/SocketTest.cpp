// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Libraries/Socket/Socket.h"
#include "Libraries/FileSystem/FileSystem.h"
#include "Libraries/Socket/SocketErrorFormatter.h"
#include "Libraries/Strings/StringBuilder.h"
#include "Libraries/Strings/StringView.h"
#include "Libraries/Testing/Testing.h"
#include "Libraries/Threading/Threading.h"

#include <string.h>
#if SC_PLATFORM_LINUX
#include <fcntl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace SC
{
struct SocketTest;
}

struct SC::SocketTest : public SC::TestCase
{
    inline void parseAddress();
    inline void structuredErrorsAndFormatter();
    inline void structuredProducerFailures();
    inline void parseUnixAddress();
    inline void resolveDNS();
    inline void socketCreate();
    inline void socketClientServer(SocketFlags::SocketType socketType, SocketFlags::ProtocolType protocol);
    inline void socketUDPSendToReceiveFrom(StringView address);
    inline void socketUnixStream();
    inline void socketUnixDatagram();
    inline void socketUnixAbstractDatagram();
    inline void socketMulticast();

    inline Result socketServerSnippet();
    inline Result socketClientAcceptSnippet();
    inline Result socketClientConnectSnippet();

    SocketTest(SC::TestReport& report) : TestCase(report, "SocketTest")
    {
        using namespace SC;
        if (test_section("structured errors and formatter"))
        {
            structuredErrorsAndFormatter();
        }
        if (test_section("structured producer failures"))
        {
            structuredProducerFailures();
        }
        if (test_section("parseAddress"))
        {
            parseAddress();
        }
        if (test_section("parse unix address"))
        {
            parseUnixAddress();
        }
        if (test_section("DNS"))
        {
            resolveDNS();
        }
        if (test_section("socket base"))
        {
            socketCreate();
        }
        if (test_section("tcp client server"))
        {
            socketClientServer(SocketFlags::SocketStream, SocketFlags::ProtocolTcp);
        }
        if (test_section("udp client server (connected)"))
        {
            socketClientServer(SocketFlags::SocketDgram, SocketFlags::ProtocolUdp);
        }
        if (test_section("udp unconnected sendTo receiveFrom"))
        {
            socketUDPSendToReceiveFrom("127.0.0.1");
            socketUDPSendToReceiveFrom("::1");
        }
        if (test_section("udp multicast"))
        {
            socketMulticast();
        }
        if (test_section("unix stream client server"))
        {
            socketUnixStream();
        }
        if (test_section("unix datagram sendTo receiveFrom"))
        {
            socketUnixDatagram();
        }
        if (test_section("unix abstract datagram sendTo receiveFrom"))
        {
            socketUnixAbstractDatagram();
        }
    }
};

void SC::SocketTest::structuredErrorsAndFormatter()
{
    static_assert(sizeof(ResultSocket) == 16, "ResultSocket must meet the final 16-byte target");
    static_assert(__is_standard_layout(ResultSocket), "ResultSocket must remain standard-layout");
    static_assert(TypeTraits::IsTriviallyCopyable<ResultSocket>::value, "ResultSocket must remain trivially copyable");

    static_assert(sizeof(SocketErrorContext) == 4, "SocketErrorContext must retain its four-byte payload");

    constexpr ResultSocket nativeErrorContext =
        ResultSocket::withNativeError(SocketError::ReceiveFailed, SocketErrorDetail::ReceiveDatagram, 0xffffffffu);
    static_assert(nativeErrorContext.contextKind == SocketErrorContextKind::NativeError and
                      nativeErrorContext.context.nativeError == 0xffffffffu,
                  "withNativeError must initialize the nativeError member in constant evaluation");
    constexpr ResultSocket resolverErrorContext = ResultSocket::withResolverError(
        SocketError::DNSResolutionFailed, SocketErrorDetail::ResolveHostName, (-2147483647 - 1));
    static_assert(resolverErrorContext.contextKind == SocketErrorContextKind::ResolverError and
                      resolverErrorContext.context.resolverError == (-2147483647 - 1),
                  "withResolverError must initialize the resolverError member in constant evaluation");
    constexpr ResultSocket requiredBytesContext = ResultSocket::withRequiredBytes(
        SocketError::OutputCapacityExceeded, SocketErrorDetail::CopyResolvedAddress, 0xffffffffu);
    static_assert(requiredBytesContext.contextKind == SocketErrorContextKind::RequiredBytes and
                      requiredBytesContext.context.requiredBytes == 0xffffffffu,
                  "withRequiredBytes must initialize the requiredBytes member in constant evaluation");
    constexpr ResultSocket actualBytesContext =
        ResultSocket::withActualBytes(SocketError::ReceiveFailed, SocketErrorDetail::ReceiveDatagram, 7);
    static_assert(actualBytesContext.contextKind == SocketErrorContextKind::ActualBytes and
                      actualBytesContext.context.actualBytes == 7,
                  "withActualBytes must initialize the actualBytes member in constant evaluation");

    const ResultSocket detailed =
        ResultSocket::withNativeError(SocketError::ReceiveFailed, SocketErrorDetail::ReceiveDatagram, 12345);

    const Result plain = detailed;
    SC_TEST_EXPECT(plain.isError(SocketResultCategory, SocketError::ReceiveFailed));
    const ResultSocket fromPlain(plain);
    SC_TEST_EXPECT(fromPlain.detail == SocketErrorDetail::None);
    SC_TEST_EXPECT(fromPlain.contextKind == SocketErrorContextKind::None);
    SC_TEST_EXPECT(fromPlain.context.nativeError == 0);

    const Result       foreignResult = Result::Error(ResultCategory(7), 1);
    const ResultSocket foreign(foreignResult);
    SC_TEST_EXPECT(not foreign);
    SC_TEST_EXPECT(foreign.toResult().isError(ResultCategory(7), 1));
    SC_TEST_EXPECT(foreign.detail == SocketErrorDetail::None);
    SC_TEST_EXPECT(foreign.contextKind == SocketErrorContextKind::None);

    const ResultSocket resolver =
        ResultSocket::withResolverError(SocketError::DNSResolutionFailed, SocketErrorDetail::ResolveHostName, -42);
    SC_TEST_EXPECT(resolver.contextKind == SocketErrorContextKind::ResolverError);
    SC_TEST_EXPECT(resolver.context.resolverError == -42);
    const ResultSocket required = ResultSocket::withRequiredBytes(SocketError::OutputCapacityExceeded,
                                                                  SocketErrorDetail::CopyResolvedAddress, 512);
    SC_TEST_EXPECT(required.contextKind == SocketErrorContextKind::RequiredBytes);
    SC_TEST_EXPECT(required.context.requiredBytes == 512);
    const ResultSocket actual =
        ResultSocket::withActualBytes(SocketError::IncompleteSend, SocketErrorDetail::SendStream, 3);
    SC_TEST_EXPECT(actual.contextKind == SocketErrorContextKind::ActualBytes);
    SC_TEST_EXPECT(actual.context.actualBytes == 3);

    char              message[128];
    ResultErrorFormat formatted = formatSocketError(detailed, message);
    SC_TEST_EXPECT(formatted);
    SC_TEST_EXPECT(formatted.requiredCapacity <= sizeof(message));
    SC_TEST_EXPECT(StringView::fromNullTerminated(message, StringEncoding::Ascii).containsString("12345"));

    char resolverMessage[128];
    formatted = formatSocketError(resolver, resolverMessage);
    SC_TEST_EXPECT(formatted);
    SC_TEST_EXPECT(formatted.requiredCapacity <= sizeof(resolverMessage));
    SC_TEST_EXPECT(StringView::fromNullTerminated(resolverMessage, StringEncoding::Ascii).containsString("-42"));

    formatted = formatSocketError(SocketError::TimedOut, {});
    SC_TEST_EXPECT(formatted.status == ResultErrorFormatStatus::InsufficientCapacity);
    SC_TEST_EXPECT(formatted.requiredCapacity > 1);
    char tooSmall[2] = {'x', 0};
    formatted        = formatSocketError(SocketError::TimedOut, tooSmall);
    SC_TEST_EXPECT(formatted.status == ResultErrorFormatStatus::InsufficientCapacity);
    SC_TEST_EXPECT(tooSmall[0] == 0);
    SC_TEST_EXPECT(formatSocketError(Result(true), message).status == ResultErrorFormatStatus::NotAnError);
    SC_TEST_EXPECT(formatSocketError(Result::Error(ResultCategory(99), 1), message).status ==
                   ResultErrorFormatStatus::ForeignCategory);
    SC_TEST_EXPECT(formatSocketError(Result::Error(SocketResultCategory, 999), message).status ==
                   ResultErrorFormatStatus::UnknownError);
    SC_TEST_EXPECT(
        formatSocketError(ResultSocket(SocketError::ReceiveFailed, static_cast<SocketErrorDetail>(999)), message)
            .status == ResultErrorFormatStatus::UnknownError);
    SC_TEST_EXPECT(formatSocketError(ResultSocket(SocketError::ReceiveFailed, SocketErrorDetail::None,
                                                  static_cast<SocketErrorContextKind>(999), {}),
                                     message)
                       .status == ResultErrorFormatStatus::UnknownError);
}

void SC::SocketTest::structuredProducerFailures()
{
    SocketIPAddress address;
    ResultSocket    result = address.fromAddressPort("not-an-ip-address", 1);
    SC_TEST_EXPECT(result.isError(SocketError::InvalidIPAddress));
    SC_TEST_EXPECT(result.detail == SocketErrorDetail::ParseIPv6Address);
    SC_TEST_EXPECT(result.contextKind == SocketErrorContextKind::None);

    const char nonAscii[] = {'1', static_cast<char>(0xc3), static_cast<char>(0xa9)};
    result = address.fromAddressPort(StringSpan({nonAscii, sizeof(nonAscii)}, false, StringEncoding::Utf8), 1);
    SC_TEST_EXPECT(result.isError(SocketError::UnsupportedTextEncoding));
    SC_TEST_EXPECT(result.detail == SocketErrorDetail::None);
    SC_TEST_EXPECT(result.contextKind == SocketErrorContextKind::None);

    char addressTooLong[64];
    for (size_t idx = 0; idx < sizeof(addressTooLong); ++idx)
        addressTooLong[idx] = '1';
    result =
        address.fromAddressPort(StringSpan({addressTooLong, sizeof(addressTooLong)}, false, StringEncoding::Ascii), 1);
    SC_TEST_EXPECT(result.isError(SocketError::InputCapacityExceeded));
    SC_TEST_EXPECT(result.detail == SocketErrorDetail::ParseIPv4Address);
    SC_TEST_EXPECT(result.contextKind == SocketErrorContextKind::RequiredBytes);
    SC_TEST_EXPECT(result.context.requiredBytes == sizeof(addressTooLong) + 1);

    SocketDescriptor           invalidSocket;
    SocketFlags::AddressFamily family;
    result = invalidSocket.getAddressFamily(family);
    SC_TEST_EXPECT(result.isError(SocketError::DescriptorQueryFailed));
    SC_TEST_EXPECT(result.detail == SocketErrorDetail::GetSocketAddress);
    SC_TEST_EXPECT(result.contextKind == SocketErrorContextKind::NativeError);

    char       dnsBuffer[256] = {};
    Span<char> dnsOutput      = {dnsBuffer};
    result                    = SocketDNS::resolveDNS("[", dnsOutput);
    SC_TEST_EXPECT(result.isError(SocketError::DNSResolutionFailed));
    SC_TEST_EXPECT(result.detail == SocketErrorDetail::ResolveHostName);
    SC_TEST_EXPECT(result.contextKind == SocketErrorContextKind::ResolverError);

    char smallOutput[2] = {};
    dnsOutput           = {smallOutput};
    result              = SocketDNS::resolveDNS("127.0.0.1", dnsOutput);
    SC_TEST_EXPECT(result.isError(SocketError::OutputCapacityExceeded));
    SC_TEST_EXPECT(result.detail == SocketErrorDetail::CopyResolvedAddress);
    SC_TEST_EXPECT(result.contextKind == SocketErrorContextKind::RequiredBytes);
    SC_TEST_EXPECT(result.context.requiredBytes == 9);
    char exactOutput[9] = {};
    dnsOutput           = {exactOutput};
    SC_TEST_EXPECT(SocketDNS::resolveDNS("127.0.0.1", dnsOutput));
    SC_TEST_EXPECT(dnsOutput.sizeInBytes() == 9);

    SocketDescriptor datagram;
    SC_TEST_EXPECT(datagram.create(SocketFlags::AddressFamilyIPV4, SocketFlags::SocketDgram, SocketFlags::ProtocolUdp,
                                   SocketFlags::NonBlocking));
    SC_TEST_EXPECT(datagram.getAddressFamily(family));
    SC_TEST_EXPECT(family == SocketFlags::AddressFamilyIPV4);
    SocketIPAddress wouldBlockAddress;
    SC_TEST_EXPECT(wouldBlockAddress.fromAddressPort("127.0.0.1", report.mapPort(5230)));
    SocketServer wouldBlockServer(datagram);
    SC_TEST_EXPECT(wouldBlockServer.bind(wouldBlockAddress, SocketServer::BindReuseAddress::Disabled));
    char          receiveBuffer[16] = {};
    Span<char>    receivedData;
    SocketAddress sourceAddress;
    result = datagram.receiveFrom(receiveBuffer, receivedData, sourceAddress);
    SC_TEST_EXPECT(result.isError(SocketError::WouldBlock));
    SC_TEST_EXPECT(result.detail == SocketErrorDetail::ReceiveDatagram);
    SC_TEST_EXPECT(result.contextKind == SocketErrorContextKind::None);
    SC_TEST_EXPECT(wouldBlockServer.close());

#if SC_PLATFORM_LINUX
    int       pair[2];
    const int pairResult = ::socketpair(AF_UNIX, SOCK_STREAM, 0, pair);
    SC_TEST_EXPECT(pairResult == 0);
    if (pairResult == 0)
    {
        SocketDescriptor sender;
        SocketDescriptor receiver;
        SC_TEST_EXPECT(sender.assign(pair[0]));
        SC_TEST_EXPECT(receiver.assign(pair[1]));
        SC_TEST_EXPECT(receiver.close());
        SC_TEST_EXPECT(SocketClient(sender).write({"x", 1}).isError(SocketError::SendFailed));
    }
#endif

    SocketDescriptor timeoutSocket;
    SC_TEST_EXPECT(
        timeoutSocket.create(SocketFlags::AddressFamilyIPV4, SocketFlags::SocketDgram, SocketFlags::ProtocolUdp));
    SocketIPAddress timeoutAddress;
    SC_TEST_EXPECT(timeoutAddress.fromAddressPort("127.0.0.1", report.mapPort(5240)));
    SocketServer timeoutServer(timeoutSocket);
    SC_TEST_EXPECT(timeoutServer.bind(timeoutAddress, SocketServer::BindReuseAddress::Disabled));
    SocketClient timeoutClient(timeoutSocket);
    result = timeoutClient.readWithTimeout(receiveBuffer, receivedData, 1);
    SC_TEST_EXPECT(result.isError(SocketError::TimedOut));
    SC_TEST_EXPECT(result.detail == SocketErrorDetail::WaitForRead);
    SC_TEST_EXPECT(result.contextKind == SocketErrorContextKind::None);
    SC_TEST_EXPECT(timeoutServer.close());
#if SC_PLATFORM_LINUX
    int       pairForRead[2];
    const int pairForReadResult = ::socketpair(AF_UNIX, SOCK_STREAM, 0, pairForRead);
    SC_TEST_EXPECT(pairForReadResult == 0);
    if (pairForReadResult == 0)
    {
        SocketDescriptor sender;
        SocketDescriptor receiver;
        SC_TEST_EXPECT(sender.assign(pairForRead[0]));
        const int highFd = ::fcntl(pairForRead[1], F_DUPFD, FD_SETSIZE);
        SC_TEST_EXPECT(::close(pairForRead[1]) == 0);
        if (highFd >= 0)
        {
            SC_TEST_EXPECT(receiver.assign(highFd));
            SocketClient reader(receiver);
            SC_TEST_EXPECT(reader.readWithTimeout(receiveBuffer, receivedData, 0).isError(SocketError::TimedOut));
            SC_TEST_EXPECT(SocketClient(sender).write({"x", 1}));
            SC_TEST_EXPECT(reader.readWithTimeout(receiveBuffer, receivedData, 100));
            SC_TEST_EXPECT(receivedData.sizeInBytes() == 1 and receivedData[0] == 'x');
        }
    }
#endif

    const uint16_t  bindPort = report.mapPort(5250);
    SocketIPAddress bindAddress;
    SC_TEST_EXPECT(bindAddress.fromAddressPort("127.0.0.1", bindPort));
    SocketDescriptor firstSocket;
    SocketDescriptor secondSocket;
    SC_TEST_EXPECT(
        firstSocket.create(SocketFlags::AddressFamilyIPV4, SocketFlags::SocketDgram, SocketFlags::ProtocolUdp));
    SC_TEST_EXPECT(
        secondSocket.create(SocketFlags::AddressFamilyIPV4, SocketFlags::SocketDgram, SocketFlags::ProtocolUdp));
    SocketServer firstServer(firstSocket);
    SocketServer secondServer(secondSocket);
    SC_TEST_EXPECT(firstServer.bind(bindAddress, SocketServer::BindReuseAddress::Disabled));
    SocketServer::BindStatus bindStatus = SocketServer::BindStatus::None;
    result = secondServer.bind(bindAddress, SocketServer::BindReuseAddress::Disabled, &bindStatus);
    SC_TEST_EXPECT(result.isError(SocketError::AddressInUse));
    SC_TEST_EXPECT(result.detail == SocketErrorDetail::BindSocket);
    SC_TEST_EXPECT(result.contextKind == SocketErrorContextKind::NativeError);
    SC_TEST_EXPECT(bindStatus == SocketServer::BindStatus::AddressInUse);
    SC_TEST_EXPECT(secondServer.close());
    SC_TEST_EXPECT(firstServer.close());
}

void SC::SocketTest::parseAddress()
{
    //! [socketIpAddressSnippet]
    SocketIPAddress address;
    SC_TEST_EXPECT(not address.fromAddressPort("1223.22.44.1", 6666));
    SC_TEST_EXPECT(address.fromAddressPort("127.0.0.1", 123));
    SC_TEST_EXPECT(address.getPort() == 123);
    SC_TEST_EXPECT(address.fromAddressPort("::1", 456));
    SC_TEST_EXPECT(address.getPort() == 456);

    const char utf8IPV4[] = "127.0.0.1";
    SC_TEST_EXPECT(
        address.fromAddressPort(StringSpan({utf8IPV4, sizeof(utf8IPV4) - 1}, true, StringEncoding::Utf8), 789));
    SC_TEST_EXPECT(address.getPort() == 789);

    const char utf8IPV6[] = "::1";
    SC_TEST_EXPECT(
        address.fromAddressPort(StringSpan({utf8IPV6, sizeof(utf8IPV6) - 1}, true, StringEncoding::Utf8), 987));
    SC_TEST_EXPECT(address.getPort() == 987);

    const char nonAsciiAddress[] = {
        '1', '2', '7', '.', '0', '.', '0', '.', '1', static_cast<char>(0xc3), static_cast<char>(0xa9)};
    SC_TEST_EXPECT(not address.fromAddressPort(
        StringSpan({nonAsciiAddress, sizeof(nonAsciiAddress)}, false, StringEncoding::Utf8), 123));

    const char  badMemory[]  = "oh yeah that's a really broken socket ip address";
    const auto& badIPAddress = *reinterpret_cast<const SocketIPAddress*>(&badMemory);
    SC_TEST_EXPECT(not badIPAddress.isValid());
    //! [socketIpAddressSnippet]
}

void SC::SocketTest::parseUnixAddress()
{
    SocketAddress address;
#if !SC_PLATFORM_WINDOWS && !SC_PLATFORM_EMSCRIPTEN
    SC_TEST_EXPECT(address.fromUnixPath("/tmp/sc-socket-test.sock"));
    SC_TEST_EXPECT(address.isValid());
    SC_TEST_EXPECT(address.getAddressFamily() == SocketFlags::AddressFamilyUnix);

    Span<const char>             unixName;
    SocketAddress::UnixNamespace unixNamespace = SocketAddress::UnixNamespace::Unnamed;
    SC_TEST_EXPECT(address.getUnixName(unixName, unixNamespace));
    SC_TEST_EXPECT(unixNamespace == SocketAddress::UnixNamespace::Pathname);
    SC_TEST_EXPECT(StringView(unixName, false, StringEncoding::Ascii) == "/tmp/sc-socket-test.sock");

    SC_TEST_EXPECT(not address.fromUnixPath(""));
    char overlongPath[128];
    for (size_t idx = 0; idx < sizeof(overlongPath); ++idx)
    {
        overlongPath[idx] = 'a';
    }
    SC_TEST_EXPECT(
        not address.fromUnixPath(StringSpan({overlongPath, sizeof(overlongPath)}, false, StringEncoding::Ascii)));

    const char pathWithNull[] = {'/', 't', 'm', 'p', '/', 'a', '\0', 'b'};
    SC_TEST_EXPECT(
        not address.fromUnixPath(StringSpan({pathWithNull, sizeof(pathWithNull)}, false, StringEncoding::Ascii)));
#if SC_PLATFORM_LINUX
    const char abstractName[] = {'s', 'c', '\0', 'x'};
    SC_TEST_EXPECT(address.fromUnixAbstractName(abstractName));
    SC_TEST_EXPECT(address.getUnixName(unixName, unixNamespace));
    SC_TEST_EXPECT(unixNamespace == SocketAddress::UnixNamespace::Abstract);
    SC_TEST_EXPECT(unixName.sizeInBytes() == sizeof(abstractName));
    for (size_t idx = 0; idx < sizeof(abstractName); ++idx)
    {
        SC_TEST_EXPECT(unixName[idx] == abstractName[idx]);
    }
#endif
#else
    SC_TEST_EXPECT(not address.fromUnixPath("/tmp/sc-socket-test.sock"));
    SocketDescriptor socket;
    SC_TEST_EXPECT(
        not socket.create(SocketFlags::AddressFamilyUnix, SocketFlags::SocketStream, SocketFlags::ProtocolDefault));
#endif
}

void SC::SocketTest::resolveDNS()
{
    //! [resolveDNSSnippet]
    char       buffer[256] = {0};
    Span<char> ipAddress   = {buffer};
    SC_TEST_EXPECT(SocketDNS::resolveDNS("localhost", ipAddress));
    StringView ipString = StringView(ipAddress, true, StringEncoding::Ascii);
    SC_TEST_EXPECT(ipString == "127.0.0.1" or ipString == "::1");

    const char utf8Localhost[] = "localhost";
    ipAddress                  = {buffer};
    SC_TEST_EXPECT(SocketDNS::resolveDNS(
        StringSpan({utf8Localhost, sizeof(utf8Localhost) - 1}, true, StringEncoding::Utf8), ipAddress));

    const char nonAsciiHost[] = {
        'l', 'o', 'c', 'a', 'l', 'h', 'o', 's', 't', static_cast<char>(0xc3), static_cast<char>(0xa9)};
    ipAddress = {buffer};
    SC_TEST_EXPECT(not SocketDNS::resolveDNS(
        StringSpan({nonAsciiHost, sizeof(nonAsciiHost)}, false, StringEncoding::Utf8), ipAddress));
    //! [resolveDNSSnippet]
}

void SC::SocketTest::socketCreate()
{
    //! [socketCreateSnippet]
    bool isInheritable;

    // We are testing only the inheritable because on windows there is no reliable
    // way of checking if a non-connected socket is in non-blocking mode
    SocketDescriptor socket;
    SC_TEST_EXPECT(socket.create(SocketFlags::AddressFamilyIPV4, SocketFlags::SocketStream, SocketFlags::ProtocolTcp,
                                 SocketFlags::NonBlocking, SocketFlags::NonInheritable));
    SC_TEST_EXPECT(socket.isValid());
    isInheritable = false;
    SC_TEST_EXPECT(socket.isInheritable(isInheritable));
    SC_TEST_EXPECT(not isInheritable);
    SC_TEST_EXPECT(socket.close());

    SC_TEST_EXPECT(socket.create(SocketFlags::AddressFamilyIPV4, SocketFlags::SocketStream, SocketFlags::ProtocolTcp,
                                 SocketFlags::Blocking, SocketFlags::NonInheritable));
    SC_TEST_EXPECT(socket.isValid());
    isInheritable = false;
    SC_TEST_EXPECT(socket.isInheritable(isInheritable));
    SC_TEST_EXPECT(not isInheritable);
    SC_TEST_EXPECT(socket.close());

    SC_TEST_EXPECT(socket.create(SocketFlags::AddressFamilyIPV4, SocketFlags::SocketStream, SocketFlags::ProtocolTcp,
                                 SocketFlags::Blocking, SocketFlags::Inheritable));
    SC_TEST_EXPECT(socket.isValid());
    isInheritable = false;
    SC_TEST_EXPECT(socket.isInheritable(isInheritable));
    SC_TEST_EXPECT(isInheritable);

    // Test TCP_NODELAY
    bool tcpNoDelay = false;
    SC_TEST_EXPECT(socket.setTcpNoDelay(true));
    SC_TEST_EXPECT(socket.getTcpNoDelay(tcpNoDelay));
    SC_TEST_EXPECT(tcpNoDelay);
    SC_TEST_EXPECT(socket.setTcpNoDelay(false));
    SC_TEST_EXPECT(socket.getTcpNoDelay(tcpNoDelay));
    SC_TEST_EXPECT(not tcpNoDelay);

    SC_TEST_EXPECT(socket.close());
    tcpNoDelay = true;

    const ResultSocket queryClosedSocket = socket.getTcpNoDelay(tcpNoDelay);
    SC_TEST_EXPECT(queryClosedSocket.isError(SocketError::DescriptorQueryFailed));
    SC_TEST_EXPECT(queryClosedSocket.detail == SocketErrorDetail::GetTcpNoDelay);
    SC_TEST_EXPECT(queryClosedSocket.contextKind == SocketErrorContextKind::NativeError);
    SC_TEST_EXPECT(tcpNoDelay);
    //! [socketCreateSnippet]
}

void SC::SocketTest::socketClientServer(SocketFlags::SocketType socketType, SocketFlags::ProtocolType protocol)
{
    SocketDescriptor           serverSocket;
    SocketServer               server(serverSocket);
    SocketFlags::AddressFamily invalidFamily;
    SC_TEST_EXPECT(not serverSocket.getAddressFamily(invalidFamily));
    // Look for an available port
    const uint16_t              tcpPort       = report.mapPort(5050);
    static constexpr StringView serverAddress = "::1"; //"127.0.0.1"

    SocketIPAddress nativeAddress;
    SC_TEST_EXPECT(nativeAddress.fromAddressPort(serverAddress, tcpPort));
    SC_TEST_EXPECT(serverSocket.create(nativeAddress.getAddressFamily(), socketType, protocol));
    SC_TEST_EXPECT(server.bind(nativeAddress));
    if (protocol == SocketFlags::ProtocolTcp)
    {
        SC_TEST_EXPECT(server.listen(0));
    }
    static constexpr char testValue = 123;
    struct Params
    {
        Result      connectRes = Result(false);
        Result      writeRes   = Result(false);
        Result      closeRes   = Result(false);
        EventObject eventObject;
        uint16_t    port           = 0;
        bool        expectShutdown = false;
        bool        peerSawEof     = true;
    } params;
    params.port           = tcpPort;
    params.expectShutdown = protocol == SocketFlags::ProtocolTcp;
    SocketDescriptor clientSocket;
    SC_TEST_EXPECT(clientSocket.create(nativeAddress.getAddressFamily(), socketType, protocol));
    auto func = [&clientSocket, &params](Thread& thread)
    {
        thread.setThreadName(SC_NATIVE_STR("func"));
        SocketClient client(clientSocket);
        params.connectRes = client.connect(serverAddress, params.port);
        char buf[1]       = {testValue};
        params.writeRes   = client.write({buf, sizeof(buf)});
        params.eventObject.wait();
        buf[0]++;
        params.writeRes = client.write({buf, sizeof(buf)});
        params.eventObject.wait();
        if (params.expectShutdown)
        {
            Span<char> received;
            params.peerSawEof = client.readWithTimeout(buf, received, 2000) and received.empty();
        }
        params.closeRes = clientSocket.close();
    };
    Thread thread;
    SC_TEST_EXPECT(thread.start(func));
    SocketFlags::AddressFamily family;
    SC_TEST_EXPECT(serverSocket.getAddressFamily(family));
    SocketDescriptor acceptedClientSocket;
    if (protocol == SocketFlags::ProtocolTcp)
    {
        SC_TEST_EXPECT(server.accept(family, acceptedClientSocket));
        SC_TEST_EXPECT(acceptedClientSocket.isValid());
    }

    SocketDescriptor& socket = protocol == SocketFlags::ProtocolTcp ? acceptedClientSocket : serverSocket;
    SocketClient      acceptedClient(socket);
    Span<char>        readData;
    char              buf[1] = {0};
    SC_TEST_EXPECT(acceptedClient.read({buf, sizeof(buf)}, readData));
    SC_TEST_EXPECT(buf[0] == testValue and testValue != 0);
    SC_TEST_EXPECT(not acceptedClient.readWithTimeout({buf, sizeof(buf)}, readData, 10));
    params.eventObject.signal();
    SC_TEST_EXPECT(acceptedClient.readWithTimeout({buf, sizeof(buf)}, readData, 10 * 1000));
    SC_TEST_EXPECT(buf[0] == testValue + 1);
    if (socketType == SocketFlags::SocketStream)
    {
        // This only makes sense on TCP sockets, it will fail on unconnected UDP sockets
        SC_TEST_EXPECT(socket.shutdown(SocketFlags::ShutdownBoth));
    }
    // Wait for the peer to observe EOF while this socket is still open.
    params.eventObject.signal();
    SC_TEST_EXPECT(thread.join());
    SC_TEST_EXPECT(params.peerSawEof);
    SC_TEST_EXPECT(socket.close());
    SC_TEST_EXPECT(server.close());
    SC_TEST_EXPECT(params.connectRes and params.writeRes and params.closeRes);
}

void SC::SocketTest::socketUDPSendToReceiveFrom(StringView address)
{
    const uint16_t receiverPort = report.mapPort(5052);
    const uint16_t senderPort   = report.mapPort(5053);

    SocketIPAddress receiverAddress;
    SC_TEST_EXPECT(receiverAddress.fromAddressPort(address, receiverPort));
    SocketIPAddress senderAddress;
    SC_TEST_EXPECT(senderAddress.fromAddressPort(address, senderPort));

    SocketDescriptor receiverSocket;
    SC_TEST_EXPECT(
        receiverSocket.create(receiverAddress.getAddressFamily(), SocketFlags::SocketDgram, SocketFlags::ProtocolUdp));
    SocketServer receiverServer(receiverSocket);
    SC_TEST_EXPECT(receiverServer.bind(receiverAddress));

    SocketDescriptor senderSocket;
    SC_TEST_EXPECT(
        senderSocket.create(senderAddress.getAddressFamily(), SocketFlags::SocketDgram, SocketFlags::ProtocolUdp));
    SocketServer senderServer(senderSocket);
    SC_TEST_EXPECT(senderServer.bind(senderAddress));

    SocketDescriptor invalidSocket;
    const char       invalidValue = 0;
    SC_TEST_EXPECT(not invalidSocket.sendTo({&invalidValue, 1}, receiverAddress));

    // Non-blocking receiveFrom without any pending datagram must fail softly
    char       receiveBuffer[64] = {0};
    Span<char> receivedData      = {receiveBuffer + 1, 1};

    SocketIPAddress sourceAddress;
    SC_TEST_EXPECT(sourceAddress.fromAddressPort("192.0.2.1", 1234));
    char       sourceAddressString[SocketIPAddress::MAX_ASCII_STRING_LENGTH];
    StringSpan sourceAddressSpan;

    SC_TEST_EXPECT(receiverSocket.setBlocking(false));
    SC_TEST_EXPECT(not receiverSocket.receiveFrom({receiveBuffer, sizeof(receiveBuffer)}, receivedData, sourceAddress));
    SC_TEST_EXPECT(receivedData.data() == receiveBuffer + 1 and receivedData.sizeInBytes() == 1);
    SC_TEST_EXPECT(sourceAddress.toString(sourceAddressString, sourceAddressSpan));
    SC_TEST_EXPECT(StringView(sourceAddressSpan) == StringView("192.0.2.1") and sourceAddress.getPort() == 1234);
    SC_TEST_EXPECT(receiverSocket.setBlocking(true));

    // Send a datagram from the sender to the unconnected receiver
    const char testValue = 42;
    SC_TEST_EXPECT(senderSocket.sendTo({&testValue, 1}, receiverAddress));

    SC_TEST_EXPECT(receiverSocket.receiveFrom({receiveBuffer, sizeof(receiveBuffer)}, receivedData, sourceAddress));
    SC_TEST_EXPECT(receivedData.sizeInBytes() == 1 and receiveBuffer[0] == testValue);
    SC_TEST_EXPECT(sourceAddress.toString(sourceAddressString, sourceAddressSpan));
    SC_TEST_EXPECT(StringView(sourceAddressSpan) == address);
    SC_TEST_EXPECT(sourceAddress.getPort() == senderPort);

    // And back: reply from receiver to sender, still unconnected
    const char replyValue = testValue + 1;
    SC_TEST_EXPECT(receiverSocket.sendTo({&replyValue, 1}, sourceAddress));

    SC_TEST_EXPECT(senderSocket.receiveFrom({receiveBuffer, sizeof(receiveBuffer)}, receivedData, sourceAddress));
    SC_TEST_EXPECT(receivedData.sizeInBytes() == 1 and receiveBuffer[0] == replyValue);
    SC_TEST_EXPECT(sourceAddress.getPort() == receiverPort);

    // A zero-length datagram is a successful receive, not a would-block result
    Span<const char> emptyDatagram = {receiveBuffer, 0};
    SC_TEST_EXPECT(senderSocket.sendTo(emptyDatagram, receiverAddress));
    SC_TEST_EXPECT(receiverSocket.receiveFrom({receiveBuffer, sizeof(receiveBuffer)}, receivedData, sourceAddress));
    SC_TEST_EXPECT(receivedData.sizeInBytes() == 0 and sourceAddress.getPort() == senderPort);

    // An oversized datagram is consumed but reported as an error without publishing partial outputs
    char oversizedDatagram[sizeof(receiveBuffer) + 1] = {0};
    SC_TEST_EXPECT(senderSocket.sendTo({oversizedDatagram, sizeof(oversizedDatagram)}, receiverAddress));

    Span<char> unchangedReceivedData = {receiveBuffer + 1, 1};
    receivedData                     = unchangedReceivedData;
    SC_TEST_EXPECT(sourceAddress.fromAddressPort("192.0.2.1", 1234));
    SC_TEST_EXPECT(not receiverSocket.receiveFrom({receiveBuffer, sizeof(receiveBuffer)}, receivedData, sourceAddress));
    SC_TEST_EXPECT(receivedData.data() == unchangedReceivedData.data() and
                   receivedData.sizeInBytes() == unchangedReceivedData.sizeInBytes());
    SC_TEST_EXPECT(sourceAddress.toString(sourceAddressString, sourceAddressSpan));
    SC_TEST_EXPECT(StringView(sourceAddressSpan) == StringView("192.0.2.1") and sourceAddress.getPort() == 1234);

    SC_TEST_EXPECT(senderSocket.close());
    SC_TEST_EXPECT(receiverSocket.close());
}

void SC::SocketTest::socketUnixStream()
{
#if !SC_PLATFORM_WINDOWS && !SC_PLATFORM_EMSCRIPTEN
    StringPath socketPath;
    SC_TEST_EXPECT(StringBuilder::format(socketPath, "/tmp/sc-socket-stream-{0}.sock", report.mapPort(5060)));

    FileSystem fileSystem;
    if (fileSystem.exists(socketPath.view()))
    {
        SC_TEST_EXPECT(fileSystem.removeFile(socketPath.view()));
    }

    SocketAddress endpoint;
    SC_TEST_EXPECT(endpoint.fromUnixPath(socketPath.view()));

    SocketDescriptor serverSocket;
    SC_TEST_EXPECT(
        serverSocket.create(SocketFlags::AddressFamilyUnix, SocketFlags::SocketStream, SocketFlags::ProtocolDefault));
    SocketServer server(serverSocket);
    SC_TEST_EXPECT(server.bind(endpoint));
    SC_TEST_EXPECT(server.listen(1));

    struct ClientState
    {
        SocketAddress endpoint;
        Result        result = Result(false);
    } clientState;
    clientState.endpoint = endpoint;

    Thread clientThread;
    SC_TEST_EXPECT(clientThread.start(
        [&clientState](Thread&)
        {
            clientState.result = [&]() -> Result
            {
                SocketDescriptor clientSocket;
                SC_TRY(clientSocket.create(SocketFlags::AddressFamilyUnix, SocketFlags::SocketStream,
                                           SocketFlags::ProtocolDefault));
                SocketClient client(clientSocket);
                SC_TRY(client.connect(clientState.endpoint));
                const char request = 42;
                SC_TRY(client.write({&request, 1}));

                char       reply = 0;
                Span<char> readData;
                SC_TRY(client.read({&reply, 1}, readData));
                SC_TRY(readData.sizeInBytes() == 1 and reply == 43);
                return clientSocket.close();
            }();
        }));

    SocketDescriptor acceptedSocket;
    SocketAddress    peerAddress;
    SC_TEST_EXPECT(server.accept(acceptedSocket, &peerAddress));
    SC_TEST_EXPECT(acceptedSocket.isValid());

    SocketClient acceptedClient(acceptedSocket);
    char         request = 0;
    Span<char>   readData;
    SC_TEST_EXPECT(acceptedClient.read({&request, 1}, readData));
    SC_TEST_EXPECT(readData.sizeInBytes() == 1 and request == 42);
    const char reply = 43;
    SC_TEST_EXPECT(acceptedClient.write({&reply, 1}));

    SC_TEST_EXPECT(acceptedSocket.close());
    SC_TEST_EXPECT(serverSocket.close());
    SC_TEST_EXPECT(clientThread.join());
    SC_TEST_EXPECT(clientState.result);
    SC_TEST_EXPECT(fileSystem.removeFile(socketPath.view()));
#endif
}

void SC::SocketTest::socketUnixDatagram()
{
#if !SC_PLATFORM_WINDOWS && !SC_PLATFORM_EMSCRIPTEN
    StringPath receiverPath;
    StringPath senderPath;
    SC_TEST_EXPECT(StringBuilder::format(receiverPath, "/tmp/sc-socket-dgram-r-{0}.sock", report.mapPort(5061)));
    SC_TEST_EXPECT(StringBuilder::format(senderPath, "/tmp/sc-socket-dgram-s-{0}.sock", report.mapPort(5062)));

    FileSystem fileSystem;
    if (fileSystem.exists(receiverPath.view()))
    {
        SC_TEST_EXPECT(fileSystem.removeFile(receiverPath.view()));
    }
    if (fileSystem.exists(senderPath.view()))
    {
        SC_TEST_EXPECT(fileSystem.removeFile(senderPath.view()));
    }

    SocketAddress receiverAddress;
    SocketAddress senderAddress;
    SC_TEST_EXPECT(receiverAddress.fromUnixPath(receiverPath.view()));
    SC_TEST_EXPECT(senderAddress.fromUnixPath(senderPath.view()));

    SocketDescriptor receiverSocket;
    SocketDescriptor senderSocket;
    SC_TEST_EXPECT(
        receiverSocket.create(SocketFlags::AddressFamilyUnix, SocketFlags::SocketDgram, SocketFlags::ProtocolDefault));
    SC_TEST_EXPECT(
        senderSocket.create(SocketFlags::AddressFamilyUnix, SocketFlags::SocketDgram, SocketFlags::ProtocolDefault));
    SC_TEST_EXPECT(SocketServer(receiverSocket).bind(receiverAddress));
    SC_TEST_EXPECT(SocketServer(senderSocket).bind(senderAddress));

    const char payload = 73;
    SC_TEST_EXPECT(senderSocket.sendTo({&payload, 1}, receiverAddress));

    char          receiveBuffer[8] = {0};
    Span<char>    receivedData;
    SocketAddress sourceAddress;
    SC_TEST_EXPECT(receiverSocket.receiveFrom(receiveBuffer, receivedData, sourceAddress));
    SC_TEST_EXPECT(receivedData.sizeInBytes() == 1 and receivedData[0] == payload);

    Span<const char>             sourceName;
    SocketAddress::UnixNamespace sourceNamespace = SocketAddress::UnixNamespace::Unnamed;
    SC_TEST_EXPECT(sourceAddress.getUnixName(sourceName, sourceNamespace));
    SC_TEST_EXPECT(sourceNamespace == SocketAddress::UnixNamespace::Pathname);
    SC_TEST_EXPECT(StringView(sourceName, false, StringEncoding::Native) == senderPath.view());

    SC_TEST_EXPECT(senderSocket.close());
    SC_TEST_EXPECT(receiverSocket.close());
    SC_TEST_EXPECT(fileSystem.removeFile(senderPath.view()));
    SC_TEST_EXPECT(fileSystem.removeFile(receiverPath.view()));
#endif
}

void SC::SocketTest::socketUnixAbstractDatagram()
{
#if SC_PLATFORM_LINUX
    StringPath receiverName;
    StringPath senderName;
    SC_TEST_EXPECT(StringBuilder::format(receiverName, "sc-socket-abstract-r-{0}", report.mapPort(5069)));
    SC_TEST_EXPECT(StringBuilder::format(senderName, "sc-socket-abstract-s-{0}", report.mapPort(5070)));

    SocketAddress receiverAddress;
    SocketAddress senderAddress;
    SC_TEST_EXPECT(receiverAddress.fromUnixAbstractName(receiverName.view().toCharSpan()));
    SC_TEST_EXPECT(senderAddress.fromUnixAbstractName(senderName.view().toCharSpan()));

    SocketDescriptor receiverSocket;
    SocketDescriptor senderSocket;
    SC_TEST_EXPECT(
        receiverSocket.create(SocketFlags::AddressFamilyUnix, SocketFlags::SocketDgram, SocketFlags::ProtocolDefault));
    SC_TEST_EXPECT(
        senderSocket.create(SocketFlags::AddressFamilyUnix, SocketFlags::SocketDgram, SocketFlags::ProtocolDefault));
    SC_TEST_EXPECT(SocketServer(receiverSocket).bind(receiverAddress));
    SC_TEST_EXPECT(SocketServer(senderSocket).bind(senderAddress));

    const char payload = 74;
    SC_TEST_EXPECT(senderSocket.sendTo({&payload, 1}, receiverAddress));

    char          receiveBuffer[8] = {0};
    Span<char>    receivedData;
    SocketAddress sourceAddress;
    SC_TEST_EXPECT(receiverSocket.receiveFrom(receiveBuffer, receivedData, sourceAddress));
    SC_TEST_EXPECT(receivedData.sizeInBytes() == 1 and receivedData[0] == payload);

    Span<const char>             sourceName;
    SocketAddress::UnixNamespace sourceNamespace = SocketAddress::UnixNamespace::Unnamed;
    SC_TEST_EXPECT(sourceAddress.getUnixName(sourceName, sourceNamespace));
    SC_TEST_EXPECT(sourceNamespace == SocketAddress::UnixNamespace::Abstract);
    SC_TEST_EXPECT(sourceName.sizeInBytes() == senderName.view().sizeInBytes());
    SC_TEST_EXPECT(StringView(sourceName, false, StringEncoding::Native) == senderName.view());

    SC_TEST_EXPECT(senderSocket.close());
    SC_TEST_EXPECT(receiverSocket.close());
#endif
}

void SC::SocketTest::socketMulticast()
{
    const uint16_t multicastPort = report.mapPort(5051);

    SocketIPAddress defaultInterfaceAddress;
#if SC_PLATFORM_WINDOWS
    static constexpr StringView interfaceAddressString = "0.0.0.0";
#else
    static constexpr StringView interfaceAddressString = "127.0.0.1";
#endif
    SC_TEST_EXPECT(defaultInterfaceAddress.fromAddressPort(interfaceAddressString, 0));

    SocketIPAddress anyAddress;
    SC_TEST_EXPECT(anyAddress.fromAddressPort("0.0.0.0", multicastPort));

    SocketIPAddress multicastAddress;
    SC_TEST_EXPECT(multicastAddress.fromAddressPort("239.255.0.1", multicastPort));

    SocketIPAddress mismatchedInterfaceAddress;
    SC_TEST_EXPECT(mismatchedInterfaceAddress.fromAddressPort("::1", 0));

    SocketDescriptor receiverSocket;
    SC_TEST_EXPECT(
        receiverSocket.create(SocketFlags::AddressFamilyIPV4, SocketFlags::SocketDgram, SocketFlags::ProtocolUdp));
    SocketServer receiverServer(receiverSocket);
    SC_TEST_EXPECT(receiverServer.bind(anyAddress, SocketServer::BindReuseAddress::Enabled));

    SocketDescriptor senderSocket;
    SC_TEST_EXPECT(
        senderSocket.create(SocketFlags::AddressFamilyIPV4, SocketFlags::SocketDgram, SocketFlags::ProtocolUdp));

    SC_TEST_EXPECT(senderSocket.setBroadcast(true));
    SC_TEST_EXPECT(senderSocket.setBroadcast(false));
    SC_TEST_EXPECT(senderSocket.setMulticastLoopback(SocketFlags::AddressFamilyIPV4, true));
    SC_TEST_EXPECT(senderSocket.setMulticastHops(SocketFlags::AddressFamilyIPV4, 2));
    SC_TEST_EXPECT(senderSocket.setMulticastOutboundInterface(defaultInterfaceAddress));

    SocketClient senderClient(senderSocket);
    SC_TEST_EXPECT(senderClient.connect(multicastAddress));

    SocketClient receiverClient(receiverSocket);
    Span<char>   readData;
    char         readBuffer[1] = {0};

    // Before joining the multicast group, no datagram should be received.
    char preJoinValue = 11;
    SC_TEST_EXPECT(senderClient.write({&preJoinValue, 1}));
    SC_TEST_EXPECT(not receiverClient.readWithTimeout({readBuffer, sizeof(readBuffer)}, readData, 200));

    SC_TEST_EXPECT(not receiverSocket.joinMulticastGroup(multicastAddress, mismatchedInterfaceAddress));
    SC_TEST_EXPECT(not receiverSocket.leaveMulticastGroup(multicastAddress, mismatchedInterfaceAddress));

    SC_TEST_EXPECT(receiverSocket.joinMulticastGroup(multicastAddress, defaultInterfaceAddress));

    // After joining the multicast group, the receiver should obtain datagrams.
    const char joinedValue = 22;
    SC_TEST_EXPECT(senderClient.write({&joinedValue, 1}));
    SC_TEST_EXPECT(receiverClient.readWithTimeout({readBuffer, sizeof(readBuffer)}, readData, 2000));
    SC_TEST_EXPECT(readData.sizeInBytes() == 1 and readBuffer[0] == joinedValue);

    SC_TEST_EXPECT(receiverSocket.leaveMulticastGroup(multicastAddress, defaultInterfaceAddress));

    SC_TEST_EXPECT(senderSocket.close());
    SC_TEST_EXPECT(receiverSocket.close());
}

SC::Result SC::SocketTest::socketServerSnippet()
{
    //! [socketServerSnippet]
    SocketDescriptor serverSocket;
    SocketServer     server(serverSocket);

    // Look for an available port
    constexpr int    tcpPort       = 5050;
    const StringView serverAddress = "::1"; // or "127.0.0.1"
    SocketIPAddress  nativeAddress;
    SC_TRY(nativeAddress.fromAddressPort(serverAddress, tcpPort));
    SocketFlags::AddressFamily family = nativeAddress.getAddressFamily();

    // Create socket and start listening
    SC_TRY(serverSocket.create(family)); // By default creates a TCP Server

    // [Alternatively] Create an UDP socket instead
    // SC_TRY(serverSocket.create(family, SocketFlags::SocketDgram, SocketFlags::ProtocolUdp));

    SC_TRY(server.bind(nativeAddress)); // Bind the socket to the given address
    SC_TRY(server.listen(1));           // Start listening (skip this for UDP sockets)

    // Accept a client
    SocketDescriptor acceptedClientSocket;
    SC_TRY(server.accept(family, acceptedClientSocket));
    SC_TRY(acceptedClientSocket.isValid());

    // ... Do something with acceptedClientSocket
    //! [socketServerSnippet]
    return Result(true);
}

SC::Result SC::SocketTest::socketClientAcceptSnippet()
{
    SocketDescriptor serverSocket;
    SocketServer     server(serverSocket);

    // Look for an available port
    constexpr int    tcpPort       = 5050;
    const StringView serverAddress = "::1"; // or "127.0.0.1"
    SocketIPAddress  nativeAddress;
    SC_TRY(nativeAddress.fromAddressPort(serverAddress, tcpPort));

    // Create (TCP) socket and start listening
    SC_TRY(serverSocket.create(nativeAddress.getAddressFamily()));
    SC_TRY(server.bind(nativeAddress));
    SC_TRY(server.listen(1)); // Start listening (skip this for UDP sockets)

    SocketFlags::AddressFamily family;
    SC_TEST_EXPECT(serverSocket.getAddressFamily(family));

    //! [socketClientAcceptSnippet]
    SocketDescriptor acceptedClientSocket;
    // ... assuming to obtain a TCP socket using SocketServer::accept
    SC_TRY(server.accept(family, acceptedClientSocket));
    SC_TRY(acceptedClientSocket.isValid());

    // Read some data blocking until it's available
    char buf[256];

    SocketClient acceptedClient(acceptedClientSocket);
    Span<char>   readData;
    SC_TRY(acceptedClient.read({buf, sizeof(buf)}, readData));

    // ... later on

    // Read again blocking but with a timeout of 10 seconds
    SC_TRY(acceptedClient.readWithTimeout({buf, sizeof(buf)}, readData, 10 * 1000));

    // Close the client
    SC_TRY(acceptedClientSocket.close());
    //! [socketClientAcceptSnippet]
    return Result(true);
}

SC::Result SC::SocketTest::socketClientConnectSnippet()
{
    SocketDescriptor serverSocket;
    SocketServer     server(serverSocket);

    // Look for an available port
    constexpr int    tcpPort       = 5050;
    const StringView serverAddress = "::1"; // or "127.0.0.1"
    SocketIPAddress  nativeAddress;
    SC_TRY(nativeAddress.fromAddressPort(serverAddress, tcpPort));

    // Create a (TCP) socket and start listening
    SocketFlags::AddressFamily family = nativeAddress.getAddressFamily();
    SC_TRY(serverSocket.create(family));
    SC_TRY(server.bind(nativeAddress));
    SC_TRY(server.listen(1)); // Start listening (skip this for UDP sockets)

    //! [socketClientConnectSnippet]

    // ...assuming there is a socket listening at given serverAddress and tcpPort
    SocketDescriptor clientSocket;
    SocketClient     client(clientSocket);

    // Create a (TCP) socket
    SC_TRY(clientSocket.create(family));

    // [Alternatively] Create an UDP socket instead
    // SC_TRY(clientSocket.create(family, SocketFlags::SocketDgram, SocketFlags::ProtocolUdp));

    // Connect to the server
    SC_TRY(client.connect(serverAddress, tcpPort));

    // Write some data to the socket
    const int testValue = 1;
    char      buf[1]    = {testValue};
    SC_TRY(client.write({buf, sizeof(buf)}));
    buf[0]++; // change the value and write again
    SC_TRY(client.write({buf, sizeof(buf)}));

    // Close the socket
    SC_TRY(clientSocket.close());
    //! [socketClientConnectSnippet]
    return Result(true);
}

namespace SC
{
void runSocketTest(SC::TestReport& report) { SocketTest test(report); }
} // namespace SC
