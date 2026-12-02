// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "TlsTestSchannelStep.h"

#if SC_PLATFORM_WINDOWS && defined(SP_PROT_TLS1_3_CLIENT)
namespace
{
struct SchannelRecordScript
{
    unsigned scenario       = 0;
    unsigned decryptCalls   = 0;
    unsigned encryptCalls   = 0;
    unsigned handshakeCalls = 0;
    unsigned closeCalls     = 0;
    unsigned deleteCalls    = 0;
    unsigned pendingDeletes = 0;

    bool server  = false;
    bool valid   = true;
    bool pending = false;

    static SchannelRecordScript& from(PCtxtHandle context)
    {
        return *reinterpret_cast<SchannelRecordScript*>(context->dwLower);
    }

    static SECURITY_STATUS handshake(PCtxtHandle context, PCtxtHandle next, PSecBufferDesc input, PSecBufferDesc output,
                                     bool server, const char* target)
    {
        auto& script = from(context);
        ++script.handshakeCalls;
        script.valid = script.valid and script.pending and script.server == server and context == next and
                       (server or (target != nullptr and strcmp(target, "localhost") == 0)) and input->cBuffers == 2 and
                       input->pBuffers[0].BufferType == SECBUFFER_TOKEN and
                       input->pBuffers[1].BufferType == SECBUFFER_EMPTY and output->cBuffers == 1;
        if (not script.valid)
            return SEC_E_INVALID_TOKEN;
        const auto  size  = input->pBuffers[0].cbBuffer;
        const auto* bytes = static_cast<const char*>(input->pBuffers[0].pvBuffer);
        if (script.scenario == 2 and size == 1)
            return SEC_E_INCOMPLETE_MESSAGE;
        if (size == 0)
        {
            script.valid = false;
            return SEC_E_INVALID_TOKEN;
        }
        size_t consumed = 1;
        if (script.scenario == 11 and script.handshakeCalls == 2)
        {
            script.valid = size >= 3 and memcmp(bytes, "RSP", 3) == 0;
            consumed     = 3;
        }
        else
            script.valid = bytes[0] == 'K';
        if (not script.valid)
            return SEC_E_INVALID_TOKEN;

        const bool waiting   = (script.scenario == 10 and script.handshakeCalls == 1) or script.scenario == 20;
        const bool continues = script.scenario == 11 and script.handshakeCalls == 1;
        if (waiting)
            consumed = 0;
        output->pBuffers[0].cbBuffer = 0;
        if (script.scenario == 3 or script.scenario == 8 or script.scenario == 19 or continues)
        {
            *static_cast<char*>(output->pBuffers[0].pvBuffer) = 'R';
            output->pBuffers[0].cbBuffer                      = 1;
        }
        if (size > consumed)
        {
            input->pBuffers[1].BufferType = SECBUFFER_EXTRA;
            input->pBuffers[1].cbBuffer   = static_cast<unsigned long>(size - consumed);
            // ISC/ASC EXTRA is a suffix count; native Schannel can leave pvBuffer null.
            input->pBuffers[1].pvBuffer = nullptr;
        }
        script.pending = waiting or continues;
        return script.pending ? SEC_I_CONTINUE_NEEDED : SEC_E_OK;
    }

    static SECURITY_STATUS SEC_ENTRY initialize(PCredHandle, PCtxtHandle context, SEC_CHAR*  target, unsigned long,
                                                unsigned long, unsigned long, PSecBufferDesc input, unsigned long,
                                                PCtxtHandle next, PSecBufferDesc output, unsigned long*, PTimeStamp)
    {
        return handshake(context, next, input, output, false, target);
    }

    static SECURITY_STATUS SEC_ENTRY accept(PCredHandle, PCtxtHandle context, PSecBufferDesc input, unsigned long,
                                            unsigned long, PCtxtHandle next, PSecBufferDesc output, unsigned long*,
                                            PTimeStamp)
    {
        return handshake(context, next, input, output, true, nullptr);
    }

    static SECURITY_STATUS SEC_ENTRY query(PCtxtHandle context, unsigned long attribute, void* output)
    {
        if (attribute == SECPKG_ATTR_CONNECTION_INFO and from(context).scenario == 17)
            return SEC_E_INTERNAL_ERROR;
        if (attribute == SECPKG_ATTR_CONNECTION_INFO and from(context).scenario == 18)
        {
            static_cast<SecPkgContext_ConnectionInfo*>(output)->dwProtocol = 0;
            return SEC_E_OK;
        }
        if (attribute == SECPKG_ATTR_CONNECTION_INFO and from(context).scenario == 16)
        {
            static_cast<SecPkgContext_ConnectionInfo*>(output)->dwProtocol = SP_PROT_TLS1_2_CLIENT;
            return SEC_E_OK;
        }
        return SchannelStepScript::query(context, attribute, output);
    }

    static SECURITY_STATUS SEC_ENTRY decrypt(PCtxtHandle context, PSecBufferDesc message, unsigned long, unsigned long*)
    {
        auto& script = from(context);
        ++script.decryptCalls;
        script.valid = script.valid and not script.pending and message->cBuffers == 4 and
                       message->pBuffers[0].BufferType == SECBUFFER_DATA;
        if (not script.valid)
            return SEC_E_INVALID_TOKEN;
        auto*      bytes = static_cast<char*>(message->pBuffers[0].pvBuffer);
        const auto size  = message->pBuffers[0].cbBuffer;
        if (script.scenario == 15)
            return SEC_E_INCOMPLETE_MESSAGE;
        for (size_t idx = 0; idx < 4; ++idx)
            message->pBuffers[idx] = {};
        if (script.scenario == 9)
        {
            message->pBuffers[1] = {1, SECBUFFER_DATA, bytes + size};
            return SEC_E_OK;
        }
        if (script.scenario == 14 and bytes[0] == 'E')
        {
            message->pBuffers[3] = {size - 1, SECBUFFER_EXTRA, bytes + 1};
            return SEC_E_OK;
        }
        const bool dataAndControl = (script.scenario == 7 or script.scenario == 12) and bytes[0] == 'A';
        if (bytes[0] == 'K' or dataAndControl)
        {
            if (dataAndControl)
                message->pBuffers[1] = {1, SECBUFFER_DATA, bytes};
            if (script.scenario != 4 and script.scenario != 12)
            {
                const unsigned long offset = dataAndControl ? 1 : 0;
                message->pBuffers[3]       = {size - offset, SECBUFFER_EXTRA, bytes + offset};
                if (script.scenario == 5)
                    message->pBuffers[3] = {1, SECBUFFER_EXTRA, bytes + size};
            }
            script.pending = true;
            return SEC_I_RENEGOTIATE;
        }
        message->pBuffers[1] = {size, SECBUFFER_DATA, bytes};
        return SEC_E_OK;
    }

    static SECURITY_STATUS SEC_ENTRY encrypt(PCtxtHandle context, unsigned long, PSecBufferDesc message, unsigned long)
    {
        auto& script = from(context);
        ++script.encryptCalls;
        script.valid = script.valid and not script.pending and message->cBuffers == 4;
        if (not script.valid)
            return SEC_E_CONTEXT_EXPIRED;
        memset(message->pBuffers[0].pvBuffer, 'H', message->pBuffers[0].cbBuffer);
        memset(message->pBuffers[2].pvBuffer, 'T', message->pBuffers[2].cbBuffer);
        return SEC_E_OK;
    }

    static SECURITY_STATUS SEC_ENTRY apply(PCtxtHandle context, PSecBufferDesc)
    {
        ++from(context).closeCalls;
        return SEC_E_INVALID_HANDLE;
    }

    static SECURITY_STATUS SEC_ENTRY deleteContext(PCtxtHandle context)
    {
        auto& script = from(context);
        ++script.deleteCalls;
        if (script.pending)
            ++script.pendingDeletes;
        return SEC_E_OK;
    }
};

static SC::Result configureSchannelRecordCalls(SC::TlsConnection& connection)
{
    return SC::Result::Explicit(SC::TlsTestHooks::configureSchannelRecords(
        connection, schannelStepFunction(&SchannelRecordScript::decrypt),
        schannelStepFunction(&SchannelRecordScript::encrypt), schannelStepFunction(&SchannelRecordScript::apply),
        schannelStepFunction(&SchannelRecordScript::deleteContext)));
}

static __declspec(noinline) SC::Result runSchannelRecordTest(bool server, unsigned scenario)
{
    using namespace SC;
    TlsBackend backend;
    SC_TRY(backend.init(TlsBackendOptions{TlsBackendKind::Schannel}));
    TlsConnection connection;
    SC_TRY(connection.init(backend));
    SchannelRecordScript script;
    script.server                  = server;
    script.scenario                = scenario;
    const TlsVersion       version = scenario == 6 ? TlsVersion::TLS12 : TlsVersion::TLS13;
    const Span<const char> queued  = scenario == 8 or scenario == 19 ? Span<const char>{"OLD", 3} : Span<const char>{};
    SC_TRY(configureSchannelStep(connection, script, version, queued));
    const auto clear = MakeDeferred([&] { TlsTestHooks::clearSchannelStep(connection); });
    SC_TRY(configureSchannelRecordCalls(connection));

    Span<const char> frame    = {"KTAIL", 5};
    const char*      expected = "TAIL";
    char             large[32 * 1024];
    if (scenario == 1)
        frame = {"KKTAIL", 6};
    else if (scenario == 2)
        frame = {"K", 1};
    else if (scenario == 7 or scenario == 12)
    {
        frame    = {"AKTAIL", 6};
        expected = "ATAIL";
    }
    else if (scenario == 10)
        expected = "TAILX";
    else if (scenario == 11)
    {
        frame    = {"KRSPDATA", 8};
        expected = "DATA";
    }
    else if (scenario == 13 or scenario == 15 or scenario == 20)
    {
        memset(large, 'F', sizeof(large));
        frame = {large, scenario == 13 ? 16385u : sizeof(large)};
        if (scenario == 20)
            large[0] = 'K';
    }
    else if (scenario == 14)
        frame = {"ETAIL", 5};
    size_t consumed = 0;
    SC_TRY(connection.consumeEncrypted(frame, consumed));
    SC_TRY(Result::Explicit(consumed == frame.sizeInBytes() and script.decryptCalls == 0));

    char       output[32];
    size_t     produced = 0;
    const auto first    = connection.producePlaintext({output, 2}, produced);
    const bool rejected = scenario == 4 or scenario == 5 or scenario == 6 or scenario == 9 or scenario == 12 or
                          scenario == 13 or scenario == 15 or scenario == 16 or scenario == 17 or scenario == 18 or
                          scenario == 20;
    if (rejected)
    {
        SC_TRY(Result::Explicit(not first and produced == 0 and connection.getState() == TlsConnectionState::Error));
        const TlsError error =
            scenario == 4 or scenario == 12    ? TlsError::ConnectionSchannelPostHandshakeLayoutUnsupported
            : scenario == 6                    ? TlsError::ConnectionSchannelRenegotiationNotImplementedYet
            : scenario == 13                   ? TlsError::ConnectionSchannelPlaintextStorageTooSmall
            : scenario == 15 or scenario == 20 ? TlsError::ConnectionSchannelEncryptedInputStorageFull
            : scenario == 16                   ? TlsError::ConnectionSchannelControlVersionChanged
            : scenario == 17 or scenario == 18 ? TlsError::ConnectionSchannelControlVersionUnavailable
                                               : TlsError::ConnectionSchannelReportedInvalidRecordBuffer;
        SC_TRY(Result::Explicit(first.isError(TlsResultCategory, error)));
        if (scenario == 16 or scenario == 17 or scenario == 18)
        {
            SC_TRY(Result::Explicit(connection.getInfo().negotiatedVersion == TlsVersion::Unknown));
        }
        const unsigned calls = script.decryptCalls;
        SC_TRY(Result::Explicit(not connection.producePlaintext(output, produced)));
        SC_TRY(Result::Explicit(not connection.consumePlaintext({"W", 1}, consumed)));
        SC_TRY(Result::Explicit(script.decryptCalls == calls and script.encryptCalls == 0 and script.valid));
        return Result(true);
    }
    SC_TRY(first);
    if (scenario == 14)
    {
        SC_TRY(Result::Explicit(produced == 2));
    }
    char   received[16] = {};
    size_t receivedSize = produced;
    memcpy(received, output, produced);
    const bool waits = scenario == 2 or scenario == 8 or scenario == 10 or scenario == 11 or scenario == 19;
    if (waits)
    {
        SC_TRY(Result::Explicit(produced == 0 and TlsTestHooks::schannelControlPending(connection)));
        SC_TRY(connection.consumePlaintext({"W", 1}, consumed));
        SC_TRY(Result::Explicit(consumed == 0 and script.encryptCalls == 0));
        const auto handshakes = script.handshakeCalls;
        const auto decrypts   = script.decryptCalls;
        SC_TRY(connection.producePlaintext(output, produced));
        SC_TRY(Result::Explicit(produced == 0 and script.handshakeCalls == handshakes and
                                script.decryptCalls == decrypts));
        bool       complete = true;
        const auto close    = connection.closeSession(complete);
        SC_TRY(Result::Explicit(close.isError(TlsResultCategory, TlsError::ConnectionSchannelControlPending)));
        SC_TRY(Result::Explicit(not complete and script.closeCalls == 0 and
                                connection.getState() == TlsConnectionState::Connected));
        if (scenario == 2 or scenario == 10)
        {
            const Span<const char> extra = scenario == 2 ? Span<const char>{"TAIL", 4} : Span<const char>{"X", 1};
            SC_TRY(connection.consumeEncrypted(extra, consumed));
            SC_TRY(Result::Explicit(consumed == extra.sizeInBytes()));
        }
        else
        {
            char   ciphertext[8];
            size_t ciphertextSize = 0;
            if (scenario == 19)
            {
                SC_TRY(connection.produceEncrypted(ciphertext, ciphertextSize));
                SC_TRY(Result::Explicit(ciphertextSize == 4 and memcmp(ciphertext, "OLDR", 4) == 0));
            }
            else
            {
                for (unsigned idx = 0; idx < 8; ++idx)
                {
                    SC_TRY(connection.produceEncrypted({ciphertext + ciphertextSize, 1}, produced));
                    ciphertextSize += produced;
                    if (produced == 0)
                        break;
                }
                SC_TRY(Result::Explicit(ciphertextSize == (scenario == 8 ? 4u : 1u)));
                SC_TRY(Result::Explicit(memcmp(ciphertext, scenario == 8 ? "OLDR" : "R", ciphertextSize) == 0));
            }
        }
    }
    for (unsigned reads = 0; reads < 16; ++reads)
    {
        SC_TRY(connection.producePlaintext({output, 2}, produced));
        if (produced == 0)
            break;
        SC_TRY(Result::Explicit(produced <= sizeof(received) - receivedSize));
        memcpy(received + receivedSize, output, produced);
        receivedSize += produced;
    }
    SC_TRY(Result::Explicit(receivedSize == strlen(expected) and memcmp(received, expected, receivedSize) == 0));
    SC_TRY(Result::Explicit(not TlsTestHooks::schannelControlPending(connection) and
                            connection.getState() == TlsConnectionState::Connected));
    SC_TRY(connection.consumePlaintext({"W", 1}, consumed));
    SC_TRY(Result::Explicit(consumed == 1 and script.encryptCalls == 1 and script.valid and not script.pending));
    SC_TRY(connection.produceEncrypted(output, produced));
    const size_t prefix = scenario == 3 ? 1 : 0;
    SC_TRY(Result::Explicit(produced == prefix + 22));
    SC_TRY(Result::Explicit(prefix == 0 or output[0] == 'R'));
    SC_TRY(Result::Explicit(memcmp(output + prefix, "HHHHHW", 6) == 0));
    for (size_t idx = prefix + 6; idx < produced; ++idx)
    {
        SC_TRY(Result::Explicit(output[idx] == 'T'));
    }
    TlsTestHooks::clearSchannelStep(connection);
    SC_TRY(connection.close());
    SC_TRY(connection.init(backend));
    SC_TRY(Result::Explicit(not TlsTestHooks::schannelControlPending(connection) and
                            connection.getState() == TlsConnectionState::Idle));
    return connection.close();
}
static __declspec(noinline) SC::Result runSchannelPendingAbortTest(bool server, bool queuedOutput)
{
    using namespace SC;
    TlsBackend backend;
    SC_TRY(backend.init(TlsBackendOptions{TlsBackendKind::Schannel}));
    TlsConnection connection;
    SC_TRY(connection.init(backend));
    SchannelRecordScript script;
    script.server        = server;
    script.scenario      = queuedOutput ? 8 : 2;
    const auto configure = [&]() -> Result
    {
        const Span<const char> queued = script.scenario == 8 ? Span<const char>{"OLD", 3} : Span<const char>{};
        SC_TRY(configureSchannelStep(connection, script, TlsVersion::TLS13, queued));
        return configureSchannelRecordCalls(connection);
    };
    SC_TRY(configure());
    const auto clear    = MakeDeferred([&] { TlsTestHooks::clearSchannelStep(connection); });
    size_t     consumed = 0;
    SC_TRY(connection.consumeEncrypted({"K", 1}, consumed));
    char   output[8];
    size_t produced = 0;
    SC_TRY(connection.producePlaintext(output, produced));
    SC_TRY(Result::Explicit(produced == 0 and TlsTestHooks::schannelControlPending(connection)));
    SC_TRY(Result::Explicit(not backend.close()));
    SC_TRY(connection.close());
    SC_TRY(connection.close());
    SC_TRY(Result::Explicit(script.deleteCalls == 1 and script.pendingDeletes == 1));
    SC_TRY(Result::Explicit(not TlsTestHooks::schannelControlPending(connection)));
    SC_TRY(connection.init(backend));
    script.scenario = 0;
    script.pending  = false;
    SC_TRY(configure());
    SC_TRY(connection.consumeEncrypted({"KTAIL", 5}, consumed));
    SC_TRY(connection.producePlaintext(output, produced));
    SC_TRY(Result::Explicit(produced == 4 and memcmp(output, "TAIL", 4) == 0 and script.valid));
    SC_TRY(connection.close());
    SC_TRY(Result::Explicit(script.deleteCalls == 2 and script.pendingDeletes == 1));
    return backend.close();
}
} // namespace
#endif
