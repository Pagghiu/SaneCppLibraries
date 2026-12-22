// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

#define SC_TLS_ENABLE_MANAGED_PEM 1
#include "../../Libraries/Tls/Tls.cpp"

namespace
{
using namespace SC;
template <size_t N>
bool readPem(const wchar_t* path, char (&storage)[N], Span<const char>& output)
{
    HANDLE file =
        CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD      length = 0, count = 0;
    const bool ok = TlsManagedPemInternal::regularFile(file, length) and length > 0 and length <= N and
                    ReadFile(file, storage, length, &count, nullptr) and count == length;
    if (not CloseHandle(file) or not ok)
        return false;
    output = {storage, length};
    return true;
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    using namespace SC;
    const bool enroll = argc == 7 and wcscmp(argv[1], L"enroll") == 0 and wcscmp(argv[2], L"--allow-persistence") == 0;
    if (not enroll and (argc != 6 or wcscmp(argv[1], L"verify") != 0))
    {
        fprintf(
            stderr,
            "Usage: WindowsPemProvision (enroll --allow-persistence | verify) NAME ATTEMPT_HEX CHAIN.pem KEY.pem\n");
        return 2;
    }
    const auto          args = argv + argc - 4;
    char                chain[32768], key[16384];
    const auto          wipe = MakeDeferred([&] { SecureZeroMemory(key, sizeof(key)); });
    TlsCertificateChain pem;
    if (not readPem(args[2], chain, pem.pemCertificateChain) or not readPem(args[3], key, pem.pemPrivateKey))
    {
        fprintf(stderr, "Cannot read PEM files. No enrollment attempted.\n");
        return 2;
    }
    TlsManagedPem operation;
    operation.name      = StringSpan::fromNullTerminated(args[0], StringEncoding::Utf16);
    operation.attempt   = StringSpan::fromNullTerminated(args[1], StringEncoding::Utf16);
    operation.admission = enroll ? TlsManagedPem::Admission::EnrollOnce : TlsManagedPem::Admission::VerifyCompleted;
    TlsManagedPem::Outcome outcome;
    TlsServerCredentials   credentials;
    const auto             result   = operation.prepare(credentials, pem, TlsBackendKind::Schannel, outcome);
    const auto&            report   = outcome.report;
    const bool             released = credentials.close();
    const bool             closed   = outcome.journalClosed;
    const auto expected = enroll ? TlsProvisionDisposition::VerifiedCreation : TlsProvisionDisposition::VerifiedReuse;
    if (not result or not released or not closed or report.disposition != expected)
    {
        fprintf(stderr,
                "Refused name=%s attempt=%ls phase=%u disposition=%u primary=%u cleanup=%u credentialsClosed=%d "
                "journalClosed=%d. Stop and reconcile manually. Do not retry.\n",
                report.name, args[1], unsigned(report.phase), unsigned(report.disposition),
                unsigned(report.primary.errorValue()), unsigned(report.cleanup.errorValue()), int(released),
                int(closed));
        return 1;
    }
    if (printf("%s name=%s attempt=%ls leaf-sha256=", enroll ? "Enrolled" : "Verified", report.name, args[1]) < 0)
        return 1;
    for (BYTE value : outcome.leafSha256)
        if (printf("%02x", unsigned(value)) != 2)
            return 1;
    return putchar('\n') != EOF and fflush(stdout) == 0 and not ferror(stdout) ? 0 : 1;
}
