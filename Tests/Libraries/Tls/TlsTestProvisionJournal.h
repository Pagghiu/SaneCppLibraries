// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "Libraries/Containers/Vector.h"
#include "Libraries/Process/Process.h"
#include "TlsTestProvisionStore.h"
#include <bcrypt.h>
#include <wchar.h>

namespace
{
using TrialJournal = TlsTestProvisionJournal;

struct PortableTrialIdentity
{
    char storage[16384];

    SC::TlsCertificateChain pem;

    SC::Result load(const SC::TestReport& report, SC::Span<const char> fixtureKey)
    {
        using namespace SC;
        StringPath path;
        SC_TRY(
            StringBuilder::format(path, "{}/Tests/Libraries/Https/PortablePemChain.pem", report.libraryRootDirectory));
        FileDescriptor file;
        SC_TRY(file.open(path.view(), FileOpen::Read));
        Span<char> chain;
        SC_TRY(file.readUntilFullOrEOF(storage, chain));
        SC_TRY(file.close());
        SC_TRY(Result::Explicit(chain.sizeInBytes() < sizeof(storage)));
        pem = {chain, fixtureKey};

        // Pin the same public leaf used by the independent HTTPS peer matrix.
        constexpr unsigned char expected[] = {0x0c, 0xbe, 0xcc, 0xe6, 0x04, 0x94, 0xb0, 0x42, 0x71, 0x7c, 0xf9,
                                              0x03, 0x05, 0x54, 0x64, 0x10, 0x2d, 0x3e, 0x7d, 0xa6, 0xed, 0x87,
                                              0x9e, 0x18, 0xba, 0xf2, 0x58, 0xbb, 0xee, 0xdb, 0xdd, 0xa9};

        unsigned char actual[32];
        return Result::Explicit(TlsTestHooks::schannelLeafFingerprint(pem, actual) and
                                memcmp(actual, expected, sizeof(actual)) == 0);
    }
};

bool fixtureBinding(SC::TlsCertificateChain pem, TrialJournal::Binding& binding)
{
    memcpy(binding.name, "Fixture.v1", sizeof("Fixture.v1"));
    HANDLE token = nullptr;
    if (not OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    alignas(TOKEN_USER) BYTE storage[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];

    DWORD length = 0;

    const bool queried = GetTokenInformation(token, TokenUser, storage, sizeof(storage), &length) != FALSE;
    if (not CloseHandle(token) or not queried)
        return false;
    const auto sid = reinterpret_cast<const TOKEN_USER*>(storage)->User.Sid;
    return IsValidSid(sid) and CopySid(sizeof(binding.profile), binding.profile, sid) and
           SC::TlsTestHooks::schannelLeafFingerprint(pem, binding.publicSha256);
}

// The parent retains the enrollment handle, denying replacement and additional
// writers. Recompute the public binding in the child rather than trusting the journal.
bool readEnrollment(const wchar_t* path, SC::TlsCertificateChain pem, TrialJournal::Binding& expected)
{
    wchar_t manifest[MAX_PATH];
    if (swprintf_s(manifest, MAX_PATH, L"%ls.enrollment", path) <= 0 or not fixtureBinding(pem, expected))
        return false;
    HANDLE file = CreateFileW(manifest, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    BY_HANDLE_FILE_INFORMATION info = {};
    TrialJournal::Binding      record;

    DWORD count = 0;

    const bool valid = GetFileInformationByHandle(file, &info) and info.nNumberOfLinks == 1 and
                       not(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) and info.nFileSizeHigh == 0 and
                       info.nFileSizeLow == sizeof(record) and
                       ReadFile(file, &record, sizeof(record), &count, nullptr) and count == sizeof(record);
    if (not CloseHandle(file) or not valid or memcmp(record.attempt, expected.attempt, sizeof(record.attempt)) == 0)
        return false;
    memcpy(expected.attempt, record.attempt, sizeof(record.attempt));
    expected.phase     = 'E';
    const bool matched = memcmp(&expected, &record, sizeof(record)) == 0;
    expected.phase     = 'P';
    return matched;
}

bool inspectTrialJournal(SC::TlsCertificateChain pem)
{
    using namespace SC;
    wchar_t     path[MAX_PATH];
    wchar_t     mode[2];
    const DWORD length = GetEnvironmentVariableW(L"SC_TLS_TEST_JOURNAL", path, MAX_PATH);
    if (length == 0 or length >= MAX_PATH or GetEnvironmentVariableW(L"SC_TLS_TEST_STATE", mode, 2) != 1)
        return false;
    TrialJournal::Binding binding;
    if (not readEnrollment(path, pem, binding))
        return false;
    TrialJournal journal(binding);
    const auto   state = journal.open(path, false);
    if (state != static_cast<TrialJournal::State>(mode[0] - L'0') or journal.recordIntent() or
        journal.recordCompletion(binding))
        return false;

    // Neither policy may look up a named key until the previous attempt is complete.
    const bool          completed = state == TrialJournal::State::Completed;
    TlsProvisionBinding authorization;
    if (completed)
    {
        authorization.name       = StringSpan::fromNullTerminated(binding.name, StringEncoding::Ascii);
        authorization.leafSha256 = binding.publicSha256;
    }
    const TlsPersistence policies[] = {TlsPersistence::ExistingOnly, TlsPersistence::AllowIfRequired};
    for (auto policy : policies)
    {
        for (int present = 0; present < 2; ++present)
        {
            TlsTestHooks::NamedKeyScript script;
            script.binding     = &authorization;
            script.store       = &journal;
            script.persistence = policy;
            script.found       = present != 0;
            script.absent      = not script.found;
            TlsServerCredentials credentials;
            TlsProvisionReport   outcome;
            const bool           ready   = completed and script.found;
            const bool           success = TlsTestHooks::checkSchannelPem(credentials, pem, script, outcome);
            TlsServerOptions     options;
            const bool           published = options.setIdentity(credentials);
            if (success != ready or published != ready or not outcome.cleanup or script.intents or script.creates or
                script.completions or script.opens != (completed ? 1u : 0u) or script.closes != (ready ? 1u : 0u) or
                outcome.disposition !=
                    (ready ? TlsProvisionDisposition::VerifiedReuse : TlsProvisionDisposition::NoWrite) or
                (not completed and outcome.phase != TlsProvisionPhase::Reconcile))
                return false;
        }
    }
    return journal.close();
}

// Only mutate the single-link file created by this test, through the checked handle.
bool editTrialFixture(const wchar_t* path, const BY_HANDLE_FILE_INFORMATION& original, const DWORD* truncateTo)
{
    const DWORD access = FILE_READ_ATTRIBUTES | (truncateTo ? GENERIC_WRITE : DELETE);
    HANDLE      file   = CreateFileW(path, access, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    BY_HANDLE_FILE_INFORMATION info = {};

    bool ok = GetFileInformationByHandle(file, &info) and info.nNumberOfLinks == 1 and
              not(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) and
              info.dwVolumeSerialNumber == original.dwVolumeSerialNumber and
              info.nFileIndexHigh == original.nFileIndexHigh and info.nFileIndexLow == original.nFileIndexLow;
    if (ok and truncateTo)
        ok = SetFilePointer(file, static_cast<LONG>(*truncateTo), nullptr, FILE_BEGIN) == *truncateTo and
             SetEndOfFile(file);
    else if (ok)
    {
        FILE_DISPOSITION_INFO disposition = {TRUE};
        ok = SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof(disposition)) != FALSE;
    }
    return CloseHandle(file) and ok;
}

SC::Result exerciseEnrollment(SC::TestReport& report, SC::TlsCertificateChain pem, bool failRelease,
                              const wchar_t* path, const TrialJournal::Binding& binding)
{
    using namespace SC;
    using State = TrialJournal::State;
    TrialJournal journal(binding);
    SC_TRY(Result::Explicit(journal.open(path, false) == State::Invalid));
    SC_TRY(Result::Explicit(journal.open(path, true) == State::Enrolled));
    const auto original = journal.info;
    const auto exercise = [&]() -> Result
    {
        const auto inspect = [&](State expected) -> Result
        {
            Vector<native_char_t> command, environment;
            SC_TRY(command.resize(16 * 1024));
            SC_TRY(environment.resize(64 * 1024));
            Process child(command.toSpan(), environment.toSpan());
            wchar_t mode[] = {static_cast<wchar_t>(L'0' + static_cast<int>(expected)), 0};
            SC_TRY(child.setEnvironment("SC_TLS_TEST_JOURNAL",
                                        StringSpan::fromNullTerminated(path, StringEncoding::Utf16)));
            SC_TRY(
                child.setEnvironment("SC_TLS_TEST_STATE", StringSpan::fromNullTerminated(mode, StringEncoding::Utf16)));
            SC_TRY(child.exec({report.executableFile.view(), "--quiet", "--test", "TlsTest", "--test-section",
                               "inspect PEM trial journal"}));
            return Result::Explicit(child.getExitStatus() == 0);
        };
        TlsTestHooks::NamedKeyScript script;
        script.store       = &journal;
        script.persistence = TlsPersistence::AllowIfRequired;
        script.absent      = true;

        script.failProviderRelease = failRelease;
        TlsServerCredentials credentials;
        TlsProvisionReport   outcome;
        const auto           result = TlsTestHooks::checkSchannelPem(credentials, pem, script, outcome);
        if (failRelease)
        {
            TlsServerOptions options;
            SC_TRY(Result::Explicit(not result and outcome.primary and not outcome.cleanup and
                                    outcome.disposition == TlsProvisionDisposition::VerifiedCreation and
                                    script.completions == 0 and not options.setIdentity(credentials)));
            SC_TRY(credentials.close());
            SC_TRY(Result::Explicit(journal.close()));
            return inspect(State::Pending);
        }
        SC_TRY(result);
        SC_TRY(Result::Explicit(outcome.disposition == TlsProvisionDisposition::VerifiedCreation and
                                script.intents == 1 and script.creates == 1 and script.completions == 1 and
                                script.closes == 2 and not journal.recordIntent() and not journal.completeAttempt()));
        SC_TRY(credentials.close());
        SC_TRY(inspect(State::Locked));
        auto stale = binding;
        stale.attempt[8] ^= 1;
        SC_TRY(Result::Explicit(journal.close()));
        SC_TRY(inspect(State::Completed));
        SC_TRY(Result::Explicit(journal.open(path, true) == State::Invalid));
        const auto rejected = [&](const TrialJournal::Binding& changed)
        {
            TrialJournal mismatch(changed);
            return mismatch.open(path, false) == State::Invalid and mismatch.close();
        };
        SC_TRY(Result::Explicit(rejected(stale)));
        auto differentUser = binding;
        differentUser.profile[0] ^= 1;
        SC_TRY(Result::Explicit(rejected(differentUser)));
        auto alias    = binding;
        alias.name[0] = 'f';
        SC_TRY(Result::Explicit(rejected(alias)));

        // Simulate partial completion and missing acknowledgment using only file fixtures.
        const auto truncate = [&](DWORD size) { return editTrialFixture(path, original, &size); };
        SC_TRY(Result::Explicit(truncate(sizeof(binding) + 1)));
        SC_TRY(inspect(State::Invalid));
        SC_TRY(Result::Explicit(truncate(sizeof(binding))));
        SC_TRY(inspect(State::Pending));
        SC_TRY(Result::Explicit(truncate(0)));
        SC_TRY(inspect(State::Invalid));
        auto other = original;
        other.nFileIndexLow ^= 1;
        return Result::Explicit(not editTrialFixture(path, other, nullptr));
    };
    const Result result  = exercise();
    const bool   cleaned = journal.close() and editTrialFixture(path, original, nullptr);
    SC_TRY(result);
    return Result::Explicit(cleaned);
}

SC::Result checkTrialJournal(SC::TestReport& report, SC::TlsCertificateChain pem, SC::TlsCertificateChain otherPem,
                             bool failRelease)
{
    using namespace SC;
    wchar_t     directory[MAX_PATH];
    wchar_t     path[MAX_PATH];
    const DWORD length = GetTempPathW(MAX_PATH, directory);
    SC_TRY(Result::Explicit(length > 0 and length < MAX_PATH));
    SC_TRY(Result::Explicit(swprintf_s(path, MAX_PATH, L"%lsSC-PEM-%lu-%llu-%d.tmp", directory, GetCurrentProcessId(),
                                       GetTickCount64(), int(failRelease)) > 0));
    TrialJournal::Binding binding;
    SC_TRY(Result::Explicit(
        fixtureBinding(pem, binding) and
        BCryptGenRandom(nullptr, binding.attempt, sizeof(binding.attempt), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0));
    wchar_t manifest[MAX_PATH];
    SC_TRY(Result::Explicit(swprintf_s(manifest, MAX_PATH, L"%ls.enrollment", path) > 0));
    HANDLE enrollment = CreateFileW(manifest, GENERIC_WRITE | DELETE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                                    FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    SC_TRY(Result::Explicit(enrollment != INVALID_HANDLE_VALUE));
    const auto run = [&]() -> Result
    {
        DWORD written = 0;
        auto  record  = binding;
        record.phase  = 'E';
        SC_TRY(Result::Explicit(WriteFile(enrollment, &record, sizeof(record), &written, nullptr) and
                                written == sizeof(record) and FlushFileBuffers(enrollment)));
        HANDLE writer = CreateFileW(manifest, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (writer != INVALID_HANDLE_VALUE)
        {
            (void)CloseHandle(writer);
            return Result::Explicit(false);
        }
        SC_TRY(Result::Explicit(GetLastError() == ERROR_SHARING_VIOLATION));
        TrialJournal::Binding wrong;
        SC_TRY(Result::Explicit(not readEnrollment(path, otherPem, wrong)));
        TrialJournal::Binding verified;
        SC_TRY(Result::Explicit(readEnrollment(path, pem, verified) and
                                memcmp(&binding, &verified, sizeof(binding)) == 0));
        return exerciseEnrollment(report, pem, failRelease, path, verified);
    };
    const Result          result      = run();
    FILE_DISPOSITION_INFO disposition = {TRUE};
    const bool            removed =
        SetFileInformationByHandle(enrollment, FileDispositionInfo, &disposition, sizeof(disposition)) != FALSE;
    const bool closed = CloseHandle(enrollment) != FALSE;
    SC_TRY(result);
    return Result::Explicit(removed and closed);
}
} // namespace
