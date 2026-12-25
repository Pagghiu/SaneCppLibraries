// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "../Common/CompilerMacrosExport.h"
#include "../Common/PlatformMacrosType.h"
#ifndef SC_EXPORT_LIBRARY_SOCKET
#define SC_EXPORT_LIBRARY_SOCKET 0
#endif
#define SC_SOCKET_EXPORT SC_COMPILER_LIBRARY_EXPORT(SC_EXPORT_LIBRARY_SOCKET)

#include "../Common/AlignedStorage.h"
#include "../Common/Assert.h"
#include "../Common/StringSpan.h"
#include "../Common/UniqueHandle.h"
#include "SocketError.h"

namespace SC
{
SC_DECLARE_ASSERT_PROVIDER(SocketAssert, SC_SOCKET_EXPORT);

#define SC_SOCKET_ASSERT_RELEASE(e)        SC_ASSERT_PROVIDER_RELEASE(SC::SocketAssert, e)
#define SC_SOCKET_ASSERT_DEBUG(e)          SC_ASSERT_PROVIDER_DEBUG(SC::SocketAssert, e)
#define SC_SOCKET_TRUST_RESULT(expression) SC_SOCKET_ASSERT_RELEASE(expression)

//! @addtogroup group_socket
//! @{

namespace detail
{

/// @brief Definition for SocketDescriptor
#if SC_PLATFORM_WINDOWS

struct SC_SOCKET_EXPORT SocketDescriptorDefinition
{
    using Handle = size_t; // SOCKET
    static ResultSocket releaseHandle(Handle& handle);

    static constexpr Handle Invalid = ~static_cast<Handle>(0); // INVALID_SOCKET
};

#else

struct SC_SOCKET_EXPORT SocketDescriptorDefinition
{
    using Handle = int; // fd
    static ResultSocket releaseHandle(Handle& handle);

    static constexpr Handle Invalid = -1; // invalid fd
};

#endif
} // namespace detail

/// @brief Flags for SocketDescriptor (Blocking / Inheritable, IPVx, SocketType)
struct SC_SOCKET_EXPORT SocketFlags
{
    /// @brief Sets the socket as blocking / nonblocking mode
    enum BlockingType
    {
        NonBlocking, ///< SocketDescriptor is in non-blocking mode
        Blocking     ///< SocketDescriptor is in blocking mode
    };

    /// @brief Sets the socket inheritable behaviour for child processes
    enum InheritableType
    {
        NonInheritable, ///< SocketDescriptor will not be inherited by child processes
        Inheritable     ///< SocketDescriptor will be inherited by child processes
    };

    /// @brief Sets the socket address family
    enum AddressFamily
    {
        AddressFamilyIPV4, ///< IP Address is IPV4
        AddressFamilyIPV6, ///< IP Address is IPV6
        AddressFamilyUnix  ///< Local Unix-domain address
    };

    /// @brief Sets the socket type to datagram or stream
    enum SocketType
    {
        SocketStream, ///< Streaming socket (for TCP and Unix-domain streams)
        SocketDgram   ///< Datagram socket (for UDP and Unix-domain datagrams)
    };

    /// @brief Sets the socket protocol type
    enum ProtocolType
    {
        ProtocolTcp,     ///< The protocol is TCP
        ProtocolUdp,     ///< The protocol is UDP
        ProtocolDefault, ///< Use the default protocol for the address family and socket type
    };

    /// @brief Sets the type of shutdown to perform
    enum ShutdownType
    {
        ShutdownBoth ///< Shuts down the socket for both reading and writing
    };

  private:
    friend struct SocketDescriptor;
    friend struct SocketAddress;
    friend struct SocketIPAddressInternal;
    [[nodiscard]] static AddressFamily AddressFamilyFromInt(int value);
    [[nodiscard]] static unsigned char toNative(AddressFamily family);

    [[nodiscard]] static int toNative(SocketType family);
    [[nodiscard]] static int toNative(ProtocolType family);
};

/// @brief Native representation of an IP Address.
///
/// Example:
/// @snippet Tests/Libraries/Socket/SocketTest.cpp socketIpAddressSnippet
struct SC_SOCKET_EXPORT SocketIPAddress
{
    /// @brief Maximum length of the ASCII representation of an IP Address
    static constexpr int MAX_ASCII_STRING_LENGTH = 46;

    /// @brief Buffer for storing the ASCII representation of an IP Address
    using AsciiBuffer = char[MAX_ASCII_STRING_LENGTH];

    /// @brief Constructs an ip address from a given family (IPV4 or IPV6)
    /// @param addressFamily The address family
    SocketIPAddress(SocketFlags::AddressFamily addressFamily = SocketFlags::AddressFamilyIPV4);

    /// @brief Get Address family of this ip address (IPV4 or IPV6)
    /// @return The Ip Address Family of the given SocketDescriptor
    [[nodiscard]] SocketFlags::AddressFamily getAddressFamily() const;

    /// @brief Get port of this ip address
    /// @return The port of the given SocketIPAddress
    [[nodiscard]] uint16_t getPort() const;

    /// @brief Builds this SocketIPAddress parsing given address string and port
    /// @param interfaceAddress A valid IPV4 or IPV6 address expressed as an ASCII string
    /// @param port The port to connect to
    /// @return A valid Result if the address has been parsed successfully
    ResultSocket fromAddressPort(StringSpan interfaceAddress, uint16_t port);

    /// @brief Size of the native IP Address representation
    [[nodiscard]] uint32_t sizeOfHandle() const;

    /// @brief Checks if this is a valid IPV4 or IPV6 address
    [[nodiscard]] bool isValid() const;

    /// @brief Returns the text representation of this SocketIPAddress
    /// @param inputSpan Buffer to store the ASCII representation of the IP Address
    /// @param outputSpan A sub-Span of `inputSpan` that has the length of actually written bytes
    /// @note The buffer must be at least `MAX_ASCII_STRING_LENGTH` bytes long
    [[nodiscard]] bool toString(Span<char> inputSpan, StringSpan& outputSpan) const;

    /// @brief Handle to native OS representation of the IP Address
    AlignedStorage<28> handle = {};

  private:
    friend struct SocketServer;
    friend struct SocketClient;

    struct Internal;
};

/// @brief Family-neutral native socket address.
///
/// Stores IPv4, IPv6, or Unix-domain addresses inline without exposing platform socket headers.
struct SC_SOCKET_EXPORT SocketAddress
{
    enum class UnixNamespace
    {
        Unnamed,
        Pathname,
        Abstract
    };

    SocketAddress() = default;
    SocketAddress(const SocketIPAddress& ipAddress);

    /// @brief Builds a filesystem-named Unix-domain address.
    ResultSocket fromUnixPath(StringSpan path);

    /// @brief Builds a Linux abstract-namespace Unix-domain address.
    /// @note Returns an unsupported result on platforms other than Linux.
    ResultSocket fromUnixAbstractName(Span<const char> name);

    [[nodiscard]] SocketFlags::AddressFamily getAddressFamily() const;
    [[nodiscard]] uint32_t                   sizeOfHandle() const;
    [[nodiscard]] bool                       isValid() const;

    /// @brief Extracts an IP address when this address contains IPv4 or IPv6.
    ResultSocket getIPAddress(SocketIPAddress& output) const;

    /// @brief Returns a view into the inline Unix-domain name storage.
    ResultSocket getUnixName(Span<const char>& output, UnixNamespace& unixNamespace) const;

    /// @brief Handle to native OS representation of the socket address.
    AlignedStorage<128> handle     = {};
    uint32_t            nativeSize = 0;
};

/// @brief Low-level OS socket handle.
/// It also allow querying inheritability and changing it (and blocking mode)
/// @n
/// Example (extracted from unit test):
/// @snippet Tests/Libraries/Socket/SocketTest.cpp socketCreateSnippet
struct SC_SOCKET_EXPORT SocketDescriptor : public UniqueHandle<detail::SocketDescriptorDefinition>
{
    /// @brief Creates a new SocketDescriptor Descriptor of given family, type, protocol
    /// @param addressFamily Address family (IPv4, IPv6, or Unix-domain)
    /// @param socketType SocketDescriptor type (Stream or Dgram)
    /// @param protocol Protocol (TCP, UDP, or the family/type default)
    /// @param blocking If the socket should be created in blocking mode
    /// @param inheritable If the socket should be inheritable by child processes
    /// @return Valid Result if a socket with the requested options has been successfully created
    ResultSocket create(SocketFlags::AddressFamily   addressFamily,
                        SocketFlags::SocketType      socketType  = SocketFlags::SocketStream,
                        SocketFlags::ProtocolType    protocol    = SocketFlags::ProtocolTcp,
                        SocketFlags::BlockingType    blocking    = SocketFlags::Blocking,
                        SocketFlags::InheritableType inheritable = SocketFlags::NonInheritable);

    /// @brief Check if socket is inheritable by child processes
    /// @param[out] value if set to `true` indicates that this socket is inheritable by child processes
    /// @return Valid Result if the inheritable status for this socket has been queried successfully
    ResultSocket isInheritable(bool& value) const;

    /// @brief Changes the inheritable flag for this socket
    /// @param value `true` if this socket should be made inheritable, `false` for non-inheritable
    /// @return Valid Result if it has been possible changing the inheritable status of this socket
    ResultSocket setInheritable(bool value);

    /// @brief Changes the blocking flag for this socket (if IO reads / writes should be blocking or not)
    /// @param value `true` if this socket should be made blocking, `false` for non-blocking
    /// @return Valid Result if it has been possible changing the blocking status of this socket
    ResultSocket setBlocking(bool value);

    /// @brief Get the address family of this socket
    /// @details On Windows, this also supports a newly created unbound socket.
    /// @param[out] addressFamily The address family of this socket (if Result is valid)
    /// @return Valid Result the address family for this socket has been queried successfully
    ResultSocket getAddressFamily(SocketFlags::AddressFamily& addressFamily) const;

    /// @brief Shuts down the socket for reading, writing, or both
    /// @param shutdownType The type of shutdown to perform
    /// @return Valid Result if the socket has been successfully shut down
    ResultSocket shutdown(SocketFlags::ShutdownType shutdownType);

    /// @brief Disables Nagle's algorithm for low-latency communication
    /// @param tcpNoDelay `true` to disable Nagle's algorithm (set TCP_NODELAY), `false` to enable it
    /// @return Valid Result if the TCP_NODELAY option has been set successfully
    ResultSocket setTcpNoDelay(bool tcpNoDelay);

    /// @brief Queries whether Nagle's algorithm is disabled on this TCP socket
    /// @param[out] tcpNoDelay Receives true when the TCP_NODELAY option is enabled
    /// @return Valid Result if the option was queried successfully
    ResultSocket getTcpNoDelay(bool& tcpNoDelay) const;

    /// @brief Enables or disables broadcast on this socket (for UDP)
    /// @param enableBroadcast `true` to enable broadcast (set SO_BROADCAST), `false` to disable
    /// @return Valid Result if the SO_BROADCAST option has been set successfully
    ResultSocket setBroadcast(bool enableBroadcast);

    /// @brief Joins an IPv4 or IPv6 multicast group on a specific interface
    /// @param multicastAddress The multicast group address to join
    /// @param interfaceAddress The local interface address to join on
    /// @return Valid Result if the socket has successfully joined the multicast group
    ResultSocket joinMulticastGroup(const SocketIPAddress& multicastAddress, const SocketIPAddress& interfaceAddress);

    /// @brief Leaves a previously joined IPv4 or IPv6 multicast group on a specific interface
    /// @param multicastAddress The multicast group address to leave
    /// @param interfaceAddress The local interface address to leave from
    /// @return Valid Result if the socket has successfully left the multicast group
    ResultSocket leaveMulticastGroup(const SocketIPAddress& multicastAddress, const SocketIPAddress& interfaceAddress);

    /// @brief Controls whether multicast traffic is sent back to the local host
    /// @param addressFamily Address family of the socket
    /// @param enableLoopback `true` to enable multicast loopback, `false` to disable
    /// @return Valid Result if the multicast loopback option has been set successfully
    ResultSocket setMulticastLoopback(SocketFlags::AddressFamily addressFamily, bool enableLoopback);

    /// @brief Specifies the default TTL or hop limit for outgoing multicast datagrams
    /// @param addressFamily Address family of the socket
    /// @param hops The hop limit (0-255)
    /// @return Valid Result if the multicast hop limit has been set successfully
    ResultSocket setMulticastHops(SocketFlags::AddressFamily addressFamily, int hops);

    /// @brief Specifies the default local network interface for outgoing multicast datagrams
    /// @param interfaceAddress The local interface address
    /// @return Valid Result if the multicast outgoing interface has been set successfully
    ResultSocket setMulticastOutboundInterface(const SocketIPAddress& interfaceAddress);

    /// @brief Sends a datagram to the given destination address
    /// @param data Bytes to send as a single datagram; the whole span must be sent for success
    /// @param destination The destination address of the datagram
    /// @return Valid Result if the whole datagram has been sent successfully
    /// @note On non-blocking sockets, an unsuccessful Result is also returned when the operation would block
    ResultSocket sendTo(Span<const char> data, const SocketAddress& destination);

    /// @brief IP-address compatibility overload for sendTo.
    ResultSocket sendTo(Span<const char> data, const SocketIPAddress& destination);

    /// @brief Receives a datagram, reporting its source address
    /// @param[in,out] buffer Span of memory that will receive the datagram and may be modified on truncation
    /// @param[out] receivedData A sub-Span of `buffer` containing the received bytes; unchanged on failure
    /// @param[out] sourceAddress The source address; unchanged on failure
    /// @return Valid Result if a complete datagram has been received successfully
    /// @note On non-blocking sockets, an unsuccessful Result is also returned when no datagram is immediately available
    /// @note An oversized datagram is consumed and returns an unsuccessful Result. `buffer` may contain a truncated
    /// prefix
    ResultSocket receiveFrom(Span<char> buffer, Span<char>& receivedData, SocketAddress& sourceAddress);

    /// @brief IP-address compatibility overload for receiveFrom.
    ResultSocket receiveFrom(Span<char> buffer, Span<char>& receivedData, SocketIPAddress& sourceAddress);
};

/// @brief Use a SocketDescriptor as a Server (example TCP or UDP Socket Server).
///
/// Example:
/// @snippet Tests/Libraries/Socket/SocketTest.cpp socketServerSnippet
struct SC_SOCKET_EXPORT SocketServer
{
    enum class BindReuseAddress : uint8_t
    {
        Disabled,
        Enabled,
    };

    enum class BindStatus : uint8_t
    {
        None,
        AddressInUse,
    };

    /// @brief Build a SocketServer from a SocketDescriptor (already created with SocketDescriptor::create)
    /// @param socket A socket descriptor created with SocketDescriptor::create to be used as server
    SocketServer(SocketDescriptor& socket) : socket(socket) {}

    /// @brief Calls SocketDescriptor::close
    /// @return The Result of SocketDescriptor::close
    ResultSocket close();

    /// @brief Binds this socket to an address
    /// @param nativeAddress The local address to bind
    /// @param reuseAddress Whether SO_REUSEADDR should be set before binding
    /// @param outStatus Optional detailed status for bind failures
    /// @return Valid Result if this socket has successfully been bound
    ResultSocket bind(const SocketAddress& nativeAddress, BindReuseAddress reuseAddress = BindReuseAddress::Enabled,
                      BindStatus* outStatus = nullptr);

    /// @brief IP-address compatibility overload for bind.
    ResultSocket bind(SocketIPAddress nativeAddress, BindReuseAddress reuseAddress = BindReuseAddress::Enabled,
                      BindStatus* outStatus = nullptr);

    /// @brief Start listening for incoming connections at a specific address / port combination (after bind)
    /// @param numberOfWaitingConnections How many connections can be queued before `accept`
    /// @return Valid Result if this socket has successfully been put in listening mode
    /// @note Datagram sockets cannot be listened. Stream sockets need a successful bind before listen
    ResultSocket listen(uint32_t numberOfWaitingConnections);

    /// @brief Accepts a new client, blocking while waiting for it
    /// @param[in] addressFamily Compatibility parameter; the accepted descriptor family is inherited from the listener
    /// @param[out] newClient The SocketDescriptor that will be accepted
    /// @return Valid Result if the socket has been successfully accepted
    ResultSocket accept(SocketFlags::AddressFamily addressFamily, SocketDescriptor& newClient);

    /// @brief Accepts a new client and optionally reports its peer address.
    ResultSocket accept(SocketDescriptor& newClient, SocketAddress* peerAddress = nullptr);

  private:
    SocketDescriptor& socket;
};

/// @brief Use a SocketDescriptor as a client (example a TCP or UDP socket client).
///
/// The socket client can be obtained via SC::SocketServer::accept or connected to an endpoint
/// through SC::SocketClient::connect.
///
/// Example (accepted client from server, doing a synchronous read):
/// @snippet Tests/Libraries/Socket/SocketTest.cpp socketClientAcceptSnippet
///
/// Example (connecting client to server, doing two synchronous writes):
/// @snippet Tests/Libraries/Socket/SocketTest.cpp socketClientConnectSnippet
struct SC_SOCKET_EXPORT SocketClient
{
    /// @brief Constructs this SocketClient from a SocketDescriptor (already created with SocketDescriptor::create)
    /// @param socket A socket descriptor created with SocketDescriptor::create to be used as client
    SocketClient(const SocketDescriptor& socket) : socket(socket) {}

    /// @brief Connect to a given address and port combination
    /// @param address Address as ASCII encoded string
    /// @param port Port to start listening to
    /// @return Valid Result if this client successfully connected to the specified address and port
    /// @note Socket descriptor MUST have already been created with SocketDescriptor::create
    ResultSocket connect(StringSpan address, uint16_t port);

    /// @brief Connect to a given address and port combination
    /// @param ipAddress Address and port to connect to
    /// @return Valid Result if this client successfully connected to the specified address and port
    ResultSocket connect(SocketIPAddress ipAddress);

    /// @brief Connect to a family-neutral socket address.
    ResultSocket connect(const SocketAddress& address);

    /// @brief Writes bytes to this socket
    /// @param data Bytes to write to this socket
    /// @return Valid Result if bytes have been written successfully
    ResultSocket write(Span<const char> data);

    /// @brief Read bytes from this socket blocking until they're actually received
    /// @param[in] data Span of memory pointing at a buffer that will receive the read data
    /// @param[out] readData A sub-Span of `data` that has the length of actually read bytes
    /// @return Valid Result if bytes have been read successfully
    ResultSocket read(Span<char> data, Span<char>& readData);

    /// @brief Read bytes from this socket blocking until they're actually received or timeout occurs
    /// @param[in] data Span of memory pointing at a buffer that will receive the read data
    /// @param[out] readData A sub-Span of `data` that has the length of actually read bytes
    /// @param[in] timeout For how many milliseconds the read should wait before timing out
    /// @return Valid Result if bytes have been read successfully and timeout didn't occur
    ResultSocket readWithTimeout(Span<char> data, Span<char>& readData, int64_t timeout);

  private:
    const SocketDescriptor& socket;
};

/// @brief Synchronous DNS Resolution
///
/// Example:
/// @snippet Tests/Libraries/Socket/SocketTest.cpp resolveDNSSnippet
struct SC_SOCKET_EXPORT SocketDNS
{
    /// @brief Resolve an host string to an ip address (blocking until DNS response arrives)
    /// @param[in] host The ASCII encoded host string (example.com)
    /// @param[out] ipAddress Host ip address (ASCII encoded and null-terminated)
    /// @return Valid Result if ip address for the passed host has been successfully resolved
    ///
    /// Example:
    /// @snippet Tests/Libraries/Socket/SocketTest.cpp resolveDNSSnippet
    [[nodiscard]] static ResultSocket resolveDNS(StringSpan host, Span<char>& ipAddress);
};

/// @brief Networking globals initialization (Winsock2 WSAStartup)
struct SC_SOCKET_EXPORT SocketNetworking
{
    /// @brief Initializes Winsock2 on Windows (WSAStartup)
    static void initNetworking();

    /// @brief Shutdowns Winsock2 on Windows (WSAStartup)
    static void shutdownNetworking();

    /// @brief Check if initNetworking has been previously called
    /// @return `true` if initNetworking has been previously called
    [[nodiscard]] static bool isNetworkingInited();

  private:
    struct Internal;
};

//! @}
} // namespace SC
