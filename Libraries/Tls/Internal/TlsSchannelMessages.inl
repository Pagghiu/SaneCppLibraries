// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

// SSPI owns the handshake. Frame its output alongside application data in the same queue.
Result TlsConnectionPrivate::schannel13Error(TlsError error)
{
    internal.get().schannel().clearMessages();
    state = TlsConnectionState::Error;
    return Result::Error(TlsResultCategory, error);
}

// Keep only the fatal alert for the transport to drain. Never append to a partial record.
Result TlsConnectionPrivate::schannel13RecordError(char description)
{
    auto& native = internal.get().schannel();
    if (native.outputSize != native.outputOffset)
        return schannel13Error();
    const char alert[] = {2, description};
    SC_TRY(schannel13Emit(21, alert, sizeof(alert)));
    native.clearMessages(native.outputSize);
    state = TlsConnectionState::Error;
    return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelReceivedInvalidTLSMessage);
}

Result TlsConnectionPrivate::schannel13Emit(char type, const char* data, size_t size)
{
    auto&      native  = internal.get().schannel();
    const bool protect = native.keys.active(true);
    if (not protect and size and type != 21)
    {
        // Only a single Hello or an alert may precede the first write key. Never send an unsplit flight in clear.
        const auto* hello = reinterpret_cast<const unsigned char*>(data);
        if (type != 22 or size < 4 or hello[0] != (native.server ? 2 : 1) or
            size != 4 + (size_t(hello[1]) << 16) + (size_t(hello[2]) << 8) + hello[3])
            return schannel13Error(TlsError::ConnectionSchannelPostHandshakeLayoutUnsupported);
    }
    if (native.outputSize == native.outputOffset)
        native.outputSize = native.outputOffset = 0;
    const bool serverHello = native.server and not protect and type == 22 and size != 0;
    while (size)
    {
        const size_t count   = size < SchannelPlaintextStorageSize ? size : SchannelPlaintextStorageSize;
        const size_t payload = count + (protect ? 17 : 0);
        if (5 + payload > SchannelEncryptedStorageSize - native.outputSize)
            return schannel13Error(TlsError::ConnectionSchannelEncryptedOutputStorageFull);
        char* record = native.outputStorage + native.outputSize;
        record[0]    = protect ? 23 : type;
        record[1]    = 3;
        record[2]    = 3;
        record[3]    = static_cast<char>(payload >> 8);
        record[4]    = static_cast<char>(payload);
        memmove(record + 5, data, count);
        if (protect)
        {
            record[5 + count] = type;
            if (not native.keys.crypt(true, record, record + 5, count + 1))
                return schannel13Error(TlsError::ConnectionSchannelPlaintextInputFailed);
        }
        native.outputSize += 5 + payload;
        size -= count;
        data += count;
    }
    // Send once after the first ServerHello, including a HelloRetryRequest (RFC 9846 E.4).
    if (serverHello and not native.sentCompatibility)
    {
        constexpr char compatibility[] = {20, 3, 3, 0, 1, 1};
        if (sizeof(compatibility) > SchannelEncryptedStorageSize - native.outputSize)
            return schannel13Error(TlsError::ConnectionSchannelEncryptedOutputStorageFull);
        memcpy(native.outputStorage + native.outputSize, compatibility, sizeof(compatibility));
        native.outputSize += sizeof(compatibility);
        native.sentCompatibility = true;
    }
    return Result(true);
}

Result TlsConnectionPrivate::schannel13Step()
{
    auto& native      = internal.get().schannel();
    auto& runtime     = backend->internal.get();
    auto* credentials = reinterpret_cast<CredHandle*>(native.credentialsStorage);
    auto* context     = reinterpret_cast<CtxtHandle*>(native.contextStorage);
    auto* previous    = native.contextInitialized ? context : nullptr;
    auto* target =
        native.clientTarget.isEmpty() ? nullptr : const_cast<char*>(native.clientTarget.bytesIncludingTerminator());
    SEC_FLAGS request = {static_cast<ULONGLONG>(native.server ? ASC_REQ_MESSAGES : ISC_REQ_MESSAGES)}, returned = {};
    SecBuffer inputs[]  = {{static_cast<ULONG>(native.messageSize), SECBUFFER_TOKEN, native.plaintextStorage},
                           {0, SECBUFFER_EMPTY, nullptr},
                           {sizeof(request), SECBUFFER_FLAGS, &request}};
    SecBufferDesc input = {SECBUFFER_VERSION, native.messageSize ? 3UL : 1UL, inputs + (native.messageSize ? 0 : 2)};
    // Reserve enough space to add record headers and tags in place at SSPI key boundaries.
    constexpr ULONG reserve    = 128;
    constexpr ULONG capacity   = SchannelEncryptedStorageSize - reserve;
    char*           token      = native.outputStorage + reserve;
    unsigned char   alert[256] = {};

    constexpr size_t secretOffset = offsetof(SEC_TRAFFIC_SECRETS, TrafficSecret);
    struct alignas(SEC_TRAFFIC_SECRETS) SecretBuffer
    {
        UCHAR bytes[sizeof(SEC_TRAFFIC_SECRETS) + 64];
    } secrets[4]         = {};
    const auto wipe      = MakeDeferred([&] { SecureZeroMemory(secrets, sizeof(secrets)); });
    SecBuffer  outputs[] = {{capacity, SECBUFFER_TOKEN, token},
                            {sizeof(alert), SECBUFFER_ALERT, alert},
                            {sizeof(returned), SECBUFFER_FLAGS, &returned},
                            {},
                            {},
                            {},
                            {}};
    for (size_t i = 0; i < 4; i++)
        outputs[3 + i] = {sizeof(secrets[i].bytes), SECBUFFER_TRAFFIC_SECRETS, secrets[i].bytes};
    SecBufferDesc   output      = {SECBUFFER_VERSION, 7, outputs};
    ULONG           attributes  = 0;
    TimeStamp       expiry      = {};
    constexpr ULONG clientFlags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY |
                                  ISC_REQ_EXTENDED_ERROR | ISC_REQ_STREAM;
    constexpr ULONG serverFlags = ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT | ASC_REQ_CONFIDENTIALITY |
                                  ASC_REQ_EXTENDED_ERROR | ASC_REQ_STREAM;
    const auto status = native.server
                            ? tlsFunction<decltype(&::AcceptSecurityContext)>(runtime.pSchannelAcceptContext)(
                                  credentials, previous, &input, serverFlags, SECURITY_NATIVE_DREP, context, &output,
                                  &attributes, &expiry)
                            : tlsFunction<decltype(&::InitializeSecurityContextA)>(runtime.pSchannelInitializeContext)(
                                  credentials, previous, target, clientFlags, 0, SECURITY_NATIVE_DREP, &input, 0,
                                  context, &output, &attributes, &expiry);
    if (status != SEC_E_OK and status != SEC_I_CONTINUE_NEEDED and status != SEC_I_CONTINUE_NEEDED_MESSAGE_OK)
        return schannel13Error(schannelHandshakeError(status, TlsError::ConnectionSchannelHandshakeFailed));
    native.contextInitialized = true;
    const size_t total        = outputs[0].cbBuffer;
    if ((returned.Flags & request.Flags) == 0 or outputs[0].BufferType != SECBUFFER_TOKEN or total > capacity or
        outputs[0].pvBuffer != token or inputs[1].BufferType == SECBUFFER_EXTRA)
        return schannel13Error(TlsError::ConnectionSchannelPostHandshakeLayoutUnsupported);
    size_t position = 0;
    for (size_t i = 0; i < 4; i++)
    {
        const auto&         buffer = outputs[i + 3];
        const auto&         bytes  = secrets[i].bytes;
        SEC_TRAFFIC_SECRETS secret = {};
        // The SDK declares a one-byte tail. Read only the header into the SDK struct.
        memcpy(&secret, bytes, secretOffset);
        if (secret.TrafficSecretSize == 0)
            continue;
        if (buffer.BufferType != SECBUFFER_TRAFFIC_SECRETS or buffer.pvBuffer != bytes or
            buffer.cbBuffer > sizeof(bytes) or buffer.cbBuffer < secretOffset + secret.TrafficSecretSize or
            (secret.TrafficSecretType != SecTrafficSecret_Client and
             secret.TrafficSecretType != SecTrafficSecret_Server))
            return schannel13Error();
        const Span<const UCHAR> material = {bytes + secretOffset, secret.TrafficSecretSize};

        const bool sending =
            secret.TrafficSecretType == (native.server ? SecTrafficSecret_Server : SecTrafficSecret_Client);
        const auto transition = native.keys.classify(sending, secret, material);
        if (transition == TlsSchannelKeys::Transition::Invalid)
            return schannel13Error(TlsError::ConnectionSchannelHandshakeAlgorithmMismatch);
        // The supported SSPI layout describes either a suffix of this token or the next flight.
        // Check duplicate reports too, before skipping a key we already installed.
        if (secret.MsgSequenceEnd == 0
                ? secret.MsgSequenceStart != 0
                : not sending or secret.MsgSequenceEnd != total or secret.MsgSequenceStart >= total or
                      (transition == TlsSchannelKeys::Transition::Repeated and secret.MsgSequenceStart != position))
            return schannel13Error(TlsError::ConnectionSchannelPostHandshakeLayoutUnsupported);
        if (transition == TlsSchannelKeys::Transition::Repeated)
            continue;
        if (sending)
        {
            const size_t split = secret.MsgSequenceEnd ? secret.MsgSequenceStart : total;
            if (split < position)
                return schannel13Error();
            SC_TRY(schannel13Emit(22, token + position, split - position));
            position = split;
        }
        if (not native.keys.install(sending, material))
            return schannel13Error(TlsError::ConnectionSchannelHandshakeAlgorithmMismatch);
    }
    SC_TRY(schannel13Emit(22, token + position, total - position));
    if (status == SEC_E_OK)
    {
        SecPkgContext_ConnectionInfo negotiated = {};
        if (not native.keys.ready() or
            tlsFunction<decltype(&::QueryContextAttributesA)>(runtime.pSchannelQueryContext)(
                context, SECPKG_ATTR_CONNECTION_INFO, &negotiated) != SEC_E_OK or
            negotiated.dwProtocol != static_cast<DWORD>(native.server ? SP_PROT_TLS1_3_SERVER : SP_PROT_TLS1_3_CLIENT))
            return schannel13Error(TlsError::ConnectionSchannelControlVersionUnavailable);
        SC_TRY(verifySchannelPeer());
        info.negotiatedVersion  = TlsVersion::TLS13;
        info.negotiatedProtocol = "TLSv1.3";
        state                   = TlsConnectionState::Connected;
    }
    return Result(true);
}

// Only assemble the four-byte TLS handshake envelope. Schannel interprets the body.
// The plaintext queue is idle until the handshake (or a fragmented control) finishes.
Result TlsConnectionPrivate::schannel13Messages(const char* data, size_t size)
{
    auto& native  = internal.get().schannel();
    auto* message = reinterpret_cast<unsigned char*>(native.plaintextStorage);
    while (size)
    {
        while (native.messageSize < 4 and size)
        {
            message[native.messageSize++] = static_cast<unsigned char>(*data++);
            --size;
        }
        if (native.messageSize < 4)
            break;
        const size_t length = 4 + (size_t(message[1]) << 16) + (size_t(message[2]) << 8) + message[3];
        if (length > sizeof(native.plaintextStorage))
            return schannel13Error(TlsError::ConnectionSchannelPlaintextStorageTooSmall);
        const size_t remaining = length - native.messageSize;
        const size_t count     = size < remaining ? size : remaining;
        memcpy(message + native.messageSize, data, count);
        native.messageSize += count;
        data += count;
        size -= count;
        if (native.messageSize != length)
            break;
        if (state == TlsConnectionState::Handshaking)
        {
            // Handshake messages immediately preceding a key change must end the record.
            if (size and (message[0] == 1 or message[0] == 2 or message[0] == 20))
                return schannel13RecordError(10);
            SC_TRY(schannel13Step());
            if (size and native.outputSize != native.outputOffset)
                return schannel13Error();
        }
        else if (message[0] == 24)
        {
            if (length != 5)
                return schannel13RecordError(50); // decode_error
            if (size)
                return schannel13RecordError(10); // unexpected_message
            if (message[4] > 1)
                return schannel13RecordError(47); // illegal_parameter
            if (not native.keys.advance(false))
                return schannel13Error();
            if (message[4] == 1 and not sentCloseNotify and native.keys.canUpdateWrite())
            {
                // Send the response under the old write key before any new application data.
                const char response[] = {24, 0, 0, 1, 0};
                SC_TRY(schannel13Emit(22, response, sizeof(response)));
                if (not native.keys.advance(true))
                    return schannel13Error();
            }
        }
        else if (message[0] != 4 or native.server)
        {
            return schannel13RecordError(10); // unexpected_message
        }
        // NewSessionTicket is optional. No resumption cache is maintained.
        native.messageSize = 0;
    }
    native.controlPending = state != TlsConnectionState::Handshaking and native.messageSize != 0;
    return Result(true);
}

Result TlsConnectionPrivate::schannel13Read()
{
    auto& native = internal.get().schannel();
    if (state == TlsConnectionState::Error)
        return Result::Error(TlsResultCategory, TlsError::ConnectionSchannelReceivedInvalidTLSMessage);
    if (state == TlsConnectionState::SessionClosed or state == TlsConnectionState::ClosingSession)
        return Result(true);
    if (native.outputSize == native.outputOffset)
        native.outputSize = native.outputOffset = 0;
    constexpr char unexpectedMessage = 10, badRecordMac = 20, recordOverflow = 22;
    size_t         used = 0;
    while (native.inputSize - used >= 5 and not native.plaintextSize and not receivedCloseNotify)
    {
        char*        header          = native.inputStorage + used;
        const auto*  bytes           = reinterpret_cast<const unsigned char*>(header);
        const size_t length          = (size_t(bytes[3]) << 8) + bytes[4];
        const bool   protectedRecord = native.keys.active(false);
        const bool   compatibility   = bytes[0] == 20;
        if (native.outputSize != native.outputOffset)
            break;
        // The entire inner plaintext, including type and padding, is bounded before decryption.
        const size_t limit =
            protectedRecord ? TlsSchannelKeys::MaxInnerSize + TlsSchannelKeys::TagSize : SchannelPlaintextStorageSize;
        if (length > limit)
            return schannel13RecordError(recordOverflow);
        if (length == 0 or (compatibility and length != 1))
            return schannel13RecordError(unexpectedMessage);
        if (native.inputSize - used < 5 + length)
            break;
        used += 5 + length;
        char* data = header + 5;
        if (compatibility)
        {
            if (data[0] != 1 or state != TlsConnectionState::Handshaking or not native.contextInitialized)
                return schannel13RecordError(unexpectedMessage);
            continue;
        }
        size_t size = length;
        char   type = header[0];
        if (protectedRecord)
        {
            if (type != 23)
                return schannel13RecordError(unexpectedMessage);
            if (size <= TlsSchannelKeys::TagSize or
                not native.keys.crypt(false, header, data, size - TlsSchannelKeys::TagSize))
                return schannel13RecordError(badRecordMac);
            size -= TlsSchannelKeys::TagSize;
            while (size and data[size - 1] == 0)
                --size;
            if (not size)
                return schannel13RecordError(unexpectedMessage);
            type = data[--size];
        }
        else if (type != 22 and type != 21)
            return schannel13RecordError(unexpectedMessage);
        if (type == 21 and size == 2 and data[1] == 90 and not native.messageSize)
            continue; // user_canceled may precede close_notify.
        if (type == 21 and size == 2 and data[1] != 0)
        {
            // A peer can refuse the handshake with a valid alert. Never echo it.
            if (state == TlsConnectionState::Handshaking)
                return schannel13Error(TlsError::ConnectionSchannelHandshakeFailed);
            return schannel13Error();
        }
        if (type == 22 and size)
        {
            SC_TRY(schannel13Messages(data, size));
        }
        else if (native.messageSize or state == TlsConnectionState::Handshaking)
        {
            return schannel13RecordError(unexpectedMessage);
        }
        else if (type == 23)
        {
            memcpy(native.plaintextStorage, data, size);
            native.plaintextOffset = 0;
            native.plaintextSize   = size;
        }
        else if (type == 21 and size == 2)
        {
            receivedCloseNotify = true;
            state               = sentCloseNotify ? TlsConnectionState::Closed : TlsConnectionState::Closing;
            used                = native.inputSize;
        }
        else
            return schannel13RecordError(unexpectedMessage);
    }
    if (used)
    {
        native.inputSize -= used;
        memmove(native.inputStorage, native.inputStorage + used, native.inputSize);
    }
    return Result(true);
}
