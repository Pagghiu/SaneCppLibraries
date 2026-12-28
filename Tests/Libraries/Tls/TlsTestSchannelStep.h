// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Libraries/Tls/Internal/TlsTestHooks.h"
#pragma once

#if SC_PLATFORM_WINDOWS && defined(SP_PROT_TLS1_3_CLIENT)
#ifndef SECURITY_WIN32
#define SECURITY_WIN32 1
#endif
#include <security.h>

namespace
{
struct SchannelStepScript
{
    SECURITY_STATUS status = SEC_E_OK;

    unsigned long extra = 0;

    bool server            = false;
    bool oversizedOutput   = false;
    bool failQuery         = false;
    bool failureToken      = false;
    bool expectNullContext = false;
    bool valid             = true;

    size_t calls        = 0;
    size_t expectedSize = 6;
    size_t prefixSize   = 6;

    const char* prefix = "ABTAIL";

    static SECURITY_STATUS step(PCtxtHandle oldContext, PCtxtHandle context, PSecBufferDesc input,
                                PSecBufferDesc output, bool server, unsigned long flags)
    {
        auto& script = *reinterpret_cast<SchannelStepScript*>(context->dwLower);
        ++script.calls;
        const unsigned long required = server ? ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT |
                                                    ASC_REQ_CONFIDENTIALITY | ASC_REQ_EXTENDED_ERROR | ASC_REQ_STREAM
                                              : ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT |
                                                    ISC_REQ_CONFIDENTIALITY | ISC_REQ_EXTENDED_ERROR | ISC_REQ_STREAM;

        script.valid = script.valid and script.server == server and flags == required and
                       (oldContext == nullptr) == script.expectNullContext and
                       (oldContext == nullptr or oldContext == context) and input->cBuffers == 2 and
                       input->pBuffers[0].BufferType == SECBUFFER_TOKEN and
                       input->pBuffers[0].cbBuffer == script.expectedSize and
                       memcmp(input->pBuffers[0].pvBuffer, script.prefix, script.prefixSize) == 0 and
                       input->pBuffers[1].BufferType == SECBUFFER_EMPTY and output->cBuffers == 1 and
                       output->pBuffers[0].BufferType == SECBUFFER_TOKEN;
        if (not script.valid)
            return SEC_E_INVALID_TOKEN;
        if (script.failureToken or (script.status != SEC_E_INCOMPLETE_MESSAGE and script.status >= 0))
        {
            if (script.oversizedOutput)
            {
                ++output->pBuffers[0].cbBuffer;
                return script.status;
            }
            if (output->pBuffers[0].cbBuffer < 5)
                return SEC_E_BUFFER_TOO_SMALL;
            memcpy(output->pBuffers[0].pvBuffer, "TOKEN", 5);
            output->pBuffers[0].cbBuffer = 5;
            if (script.extra > 0)
            {
                input->pBuffers[1].BufferType = SECBUFFER_EXTRA;
                input->pBuffers[1].cbBuffer   = script.extra;
            }
        }
        return script.status;
    }

    static SECURITY_STATUS SEC_ENTRY initialize(PCredHandle, PCtxtHandle context, SEC_CHAR*, unsigned long flags,
                                                unsigned long, unsigned long, PSecBufferDesc input, unsigned long,
                                                PCtxtHandle newContext, PSecBufferDesc output, unsigned long*,
                                                PTimeStamp)
    {
        return step(context, newContext, input, output, false, flags);
    }

    static SECURITY_STATUS SEC_ENTRY accept(PCredHandle, PCtxtHandle context, PSecBufferDesc input, unsigned long flags,
                                            unsigned long, PCtxtHandle newContext, PSecBufferDesc output,
                                            unsigned long*, PTimeStamp)
    {
        return step(context, newContext, input, output, true, flags);
    }

    static SECURITY_STATUS SEC_ENTRY query(PCtxtHandle context, unsigned long attribute, void* output)
    {
        if (reinterpret_cast<SchannelStepScript*>(context->dwLower)->failQuery)
            return SEC_E_INTERNAL_ERROR;
        return querySuccess(attribute, output);
    }

    static SECURITY_STATUS querySuccess(unsigned long attribute, void* output)
    {
        if (attribute == SECPKG_ATTR_STREAM_SIZES)
        {
            auto& sizes            = *static_cast<SecPkgContext_StreamSizes*>(output);
            sizes.cbHeader         = 5;
            sizes.cbTrailer        = 16;
            sizes.cbMaximumMessage = 16384;
            return SEC_E_OK;
        }
        if (attribute == SECPKG_ATTR_CONNECTION_INFO)
        {
            auto& info = *static_cast<SecPkgContext_ConnectionInfo*>(output);
#ifdef SP_PROT_TLS1_3_CLIENT
            info.dwProtocol = SP_PROT_TLS1_3_CLIENT;
#else
            info.dwProtocol = SP_PROT_TLS1_2_CLIENT;
#endif
            return SEC_E_OK;
        }
        return SEC_E_UNSUPPORTED_FUNCTION;
    }
};

template <typename Function>
static void* schannelStepFunction(Function function)
{
    void* symbol = nullptr;
    static_assert(sizeof(symbol) == sizeof(function), "Schannel test function pointer size");
    memcpy(&symbol, &function, sizeof(symbol));
    return symbol;
}

template <typename Script>
SC::Result configureSchannelStep(SC::TlsConnection& connection, Script& script, SC::TlsVersion version,
                                 SC::Span<const char> queuedOutput = {})
{
    return SC::Result::Explicit(SC::TlsTestHooks::configureSchannelStep(
        connection, script.server, version, &script, schannelStepFunction(&Script::initialize),
        schannelStepFunction(&Script::accept), schannelStepFunction(&Script::query), queuedOutput));
}

static __declspec(noinline) SC::Result runSchannelStepTest(bool server, unsigned scenario)
{
    using namespace SC;
    TlsBackend backend;
    SC_TRY(backend.init(TlsBackendOptions{TlsBackendKind::Schannel}));
    TlsConnection connection;
    SC_TRY(connection.init(backend));
    SchannelStepScript script;
    script.server = server;
    script.extra  = 4;
    if (scenario == 1)
        script.status = SEC_I_CONTINUE_NEEDED;
    else if (scenario == 2)
        script.status = SEC_E_INCOMPLETE_MESSAGE;
    else if (scenario == 3)
        script.status = SEC_E_INVALID_TOKEN;
    else if (scenario == 4)
        script.oversizedOutput = true;
    else if (scenario == 6)
        script.extra = 7;
    else if (scenario == 7)
    {
        script.status       = SEC_E_INVALID_TOKEN;
        script.failureToken = true;
    }

    const TlsVersion version = scenario == 5 ? TlsVersion::TLS12 : TlsVersion::TLS13;
    SC_TRY(configureSchannelStep(connection, script, version, {"BEFORE", 6}));
    const auto clear    = MakeDeferred([&] { TlsTestHooks::clearSchannelStep(connection); });
    size_t     consumed = 0;
    SC_TRY(connection.consumeEncrypted({"ABTAIL", 6}, consumed));
    SC_TRY(Result::Explicit(consumed == 6));
    char   output[32];
    size_t produced = 0;
    SC_TRY(connection.produceEncrypted({output, 2}, produced));
    SC_TRY(Result::Explicit(produced == 2 and memcmp(output, "BE", 2) == 0));
    bool         complete = false;
    const Result step     = TlsTestHooks::advanceSchannelHandshake(connection, true, complete);
    SC_TRY(Result::Explicit(script.valid));
    SC_TRY(Result::Explicit(script.calls == (scenario == 5 ? 0u : 1u)));
    SC_TRY(Result::Explicit(complete == (scenario == 0)));
    SC_TRY(Result::Explicit(static_cast<bool>(step) == (scenario <= 2)));
    if (scenario <= 2 or scenario == 5)
    {
        SC_TRY(Result::Explicit(connection.getState() == TlsConnectionState::Connected));
    }
    else
    {
        SC_TRY(Result::Explicit(connection.getState() == TlsConnectionState::Error));
    }
    if (scenario == 4)
        SC_TRY(
            Result::Explicit(step.isError(TlsResultCategory, TlsError::ConnectionSchannelEncryptedOutputStorageFull)));
    if (scenario == 6)
        SC_TRY(Result::Explicit(
            step.isError(TlsResultCategory, TlsError::ConnectionSchannelReportedInvalidExtraHandshakeInput)));
    const auto input    = TlsTestHooks::schannelInput(connection);
    const bool retained = scenario <= 1;
    SC_TRY(Result::Explicit(input.sizeInBytes() == (retained ? 4u : 6u)));
    SC_TRY(Result::Explicit(memcmp(input.data(), retained ? "TAIL" : "ABTAIL", input.sizeInBytes()) == 0));
    SC_TRY(connection.produceEncrypted(output, produced));
    if (connection.getState() == TlsConnectionState::Error)
        return Result::Explicit(produced == 0);
    const bool token = scenario <= 1;
    SC_TRY(Result::Explicit(produced == (token ? 9u : 4u)));
    SC_TRY(Result::Explicit(memcmp(output, token ? "FORETOKEN" : "FORE", produced) == 0));
    return Result(true);
}

static __declspec(noinline) SC::Result runSchannelInitialStepTest(bool server, bool continues, bool failQuery = false)
{
    using namespace SC;
    TlsBackend backend;
    SC_TRY(backend.init(TlsBackendOptions{TlsBackendKind::Schannel}));
    TlsConnection connection;
    SC_TRY(connection.init(backend));
    SchannelStepScript script;
    script.server            = server;
    script.expectNullContext = server;
    script.status            = continues ? SEC_I_CONTINUE_NEEDED : SEC_E_OK;
    script.failQuery         = failQuery;
    script.extra             = continues ? 4 : 0;
    SC_TRY(configureSchannelStep(connection, script, TlsVersion::Unknown));
    const auto clear = MakeDeferred([&] { TlsTestHooks::clearSchannelStep(connection); });
    TlsTestHooks::startSchannelInitialStep(connection);
    size_t     consumed = 0;
    const auto initial  = connection.consumeEncrypted({"ABTAIL", 6}, consumed);
    if (script.failQuery)
    {
        SC_TRY(Result::Explicit(initial.isError(TlsResultCategory, TlsError::ConnectionSchannelStreamSizeQueryFailed)));
        SC_TRY(Result::Explicit(connection.getState() == TlsConnectionState::Error));
        char   rejected[16];
        size_t count = 0;
        SC_TRY(connection.produceEncrypted(rejected, count));
        return Result::Explicit(script.valid and script.calls == 1 and count == 0);
    }
    SC_TRY(initial);
    SC_TRY(Result::Explicit(consumed == 6 and script.valid and script.calls == 1));
    if (continues)
    {
        SC_TRY(Result::Explicit(connection.getState() == TlsConnectionState::Handshaking));
        script.expectNullContext = false;
        script.status            = SEC_E_OK;
        script.extra             = 0;
        script.prefix            = "TAIL";
        script.prefixSize        = 4;
        script.expectedSize      = 4;
        SC_TRY(connection.consumeEncrypted({}, consumed));
        SC_TRY(Result::Explicit(consumed == 0 and script.valid and script.calls == 2));
    }
    SC_TRY(Result::Explicit(connection.getState() == TlsConnectionState::Connected));
#ifdef SP_PROT_TLS1_3_CLIENT
    SC_TRY(Result::Explicit(connection.getInfo().negotiatedVersion == TlsVersion::TLS13));
#else
    SC_TRY(Result::Explicit(connection.getInfo().negotiatedVersion == TlsVersion::TLS12));
#endif
    SC_TRY(Result::Explicit(TlsTestHooks::schannelInput(connection).empty()));
    char   output[16];
    size_t produced = 0;
    SC_TRY(connection.produceEncrypted(output, produced));
    SC_TRY(Result::Explicit(produced == (continues ? 10u : 5u)));
    return Result::Explicit(memcmp(output, continues ? "TOKENTOKEN" : "TOKEN", produced) == 0);
}

static __declspec(noinline) SC::Result runSchannelFullInputStepTest(bool server)
{
    using namespace SC;
    TlsBackend backend;
    SC_TRY(backend.init(TlsBackendOptions{TlsBackendKind::Schannel}));
    TlsConnection connection;
    SC_TRY(connection.init(backend));
    SchannelStepScript script;
    script.server       = server;
    script.status       = SEC_E_INCOMPLETE_MESSAGE;
    script.expectedSize = 32 * 1024;
    SC_TRY(configureSchannelStep(connection, script, TlsVersion::TLS13));
    const auto clear            = MakeDeferred([&] { TlsTestHooks::clearSchannelStep(connection); });
    char       input[32 * 1024] = {};
    memcpy(input, "ABTAIL", 6);
    size_t consumed = 0;
    SC_TRY(connection.consumeEncrypted(input, consumed));
    SC_TRY(Result::Explicit(consumed == sizeof(input)));
    bool       complete = false;
    const auto result   = TlsTestHooks::advanceSchannelHandshake(connection, true, complete);
    SC_TRY(Result::Explicit(result.isError(TlsResultCategory, TlsError::ConnectionSchannelEncryptedInputStorageFull)));
    SC_TRY(Result::Explicit(script.valid and script.calls == 1 and not complete));
    SC_TRY(Result::Explicit(TlsTestHooks::schannelInput(connection).sizeInBytes() == sizeof(input)));
    return Result::Explicit(connection.getState() == TlsConnectionState::Error);
}

static __declspec(noinline) SC::Result runSchannelFullOutputStepTest(bool server)
{
    using namespace SC;
    TlsBackend backend;
    SC_TRY(backend.init(TlsBackendOptions{TlsBackendKind::Schannel}));
    TlsConnection connection;
    SC_TRY(connection.init(backend));
    SchannelStepScript script;
    script.server = server;
    script.extra  = 4;
    char queued[32 * 1024];
    memset(queued, 'X', sizeof(queued));
    SC_TRY(configureSchannelStep(connection, script, TlsVersion::TLS13, queued));
    const auto clear    = MakeDeferred([&] { TlsTestHooks::clearSchannelStep(connection); });
    size_t     consumed = 0;
    SC_TRY(connection.consumeEncrypted({"ABTAIL", 6}, consumed));
    bool       complete = false;
    const auto blocked  = TlsTestHooks::advanceSchannelHandshake(connection, true, complete);
    SC_TRY(
        Result::Explicit(blocked.isError(TlsResultCategory, TlsError::ConnectionSchannelEncryptedOutputStorageFull)));
    SC_TRY(Result::Explicit(script.calls == 0 and not complete));
    SC_TRY(Result::Explicit(connection.getState() == TlsConnectionState::Connected));
    size_t produced = 0;
    SC_TRY(connection.produceEncrypted({queued, 5}, produced));
    SC_TRY(Result::Explicit(produced == 5));
    SC_TRY(TlsTestHooks::advanceSchannelHandshake(connection, true, complete));
    SC_TRY(Result::Explicit(script.valid and script.calls == 1 and complete));
    SC_TRY(connection.produceEncrypted(queued, produced));
    SC_TRY(Result::Explicit(produced == sizeof(queued)));
    for (size_t idx = 0; idx < sizeof(queued) - 5; ++idx)
    {
        SC_TRY(Result::Explicit(queued[idx] == 'X'));
    }
    return Result::Explicit(memcmp(queued + sizeof(queued) - 5, "TOKEN", 5) == 0);
}
} // namespace
#endif
