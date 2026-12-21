// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

// Application-owned enrollment. Never link this translation unit into a server.
#include "../../Libraries/Tls/Tls.cpp"
#include <sddl.h>
#include <stdio.h>
#include <userenv.h>
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "userenv.lib")

namespace SC
{
#include "../../Libraries/Tls/Internal/TlsSchannelImport.inl"
}

namespace
{
using namespace SC;

struct Record
{
    char version[8] = "SC-PEM2";
    char phase      = 'P';
    char policy[96] = "CurrentUser/Microsoft Software Key Storage Provider/RSA2048/signing-only/no-export";
    BYTE sid[SECURITY_MAX_SID_SIZE] = {};
    char name[97]                   = {};
    char attempt[33]                = {};
    BYTE leaf[32]                   = {};
    BYTE unique[32]                 = {};
};
static_assert(sizeof(Record) == 8 + 1 + 96 + SECURITY_MAX_SID_SIZE + 97 + 33 + 64, "Fixed journal encoding");

bool profileLoaded(PSID sid)
{
    LPWSTR text = nullptr;
    if (not ConvertSidToStringSidW(sid, &text))
        return false;
    HKEY       hive   = nullptr;
    const auto status = RegOpenKeyExW(HKEY_USERS, text, 0, KEY_READ, &hive);
    LocalFree(text);
    return status == ERROR_SUCCESS and RegCloseKey(hive) == ERROR_SUCCESS;
}

bool regularFile(HANDLE file, DWORD& length)
{
    BY_HANDLE_FILE_INFORMATION info = {};
    if (not GetFileInformationByHandle(file, &info) or info.nNumberOfLinks != 1 or info.nFileSizeHigh or
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return false;
    length = info.nFileSizeLow;
    return true;
}

template <size_t N>
bool readPem(const wchar_t* path, char (&storage)[N], Span<const char>& output)
{
    HANDLE file =
        CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD      length = 0, count = 0;
    const bool ok = regularFile(file, length) and length > 0 and length <= N and
                    ReadFile(file, storage, length, &count, nullptr) and count == length;
    if (not CloseHandle(file) or not ok)
        return false;
    output = {storage, length};
    return true;
}

struct Journal
{
    Record  intent;
    wchar_t path[MAX_PATH] = {};
    HANDLE  file           = INVALID_HANDLE_VALUE;
    bool    pending        = false;

    Journal()                          = default;
    Journal(const Journal&)            = delete;
    Journal& operator=(const Journal&) = delete;
    ~Journal() { (void)close(); }

    bool close()
    {
        HANDLE previous = file;
        file            = INVALID_HANDLE_VALUE;
        return previous == INVALID_HANDLE_VALUE or CloseHandle(previous) != FALSE;
    }

    bool init(const wchar_t* name, const wchar_t* attempt)
    {
        TlsProvisionOptions options;
        options.persistence = TlsPersistence::ExistingOnly;
        options.name        = StringSpan::fromNullTerminated(name, StringEncoding::Utf16);
        if (not validProvisionOptions(options) or wcslen(name) >= sizeof(intent.name) or wcslen(attempt) != 32)
            return false;
        wchar_t canonical[97] = {};
        for (size_t i = 0; name[i]; ++i)
        {
            intent.name[i] = static_cast<char>(name[i]);
            canonical[i]   = name[i] >= 'A' and name[i] <= 'Z' ? static_cast<wchar_t>(name[i] + 32) : name[i];
        }
        bool nonzero = false;
        for (size_t i = 0; i < 32; ++i)
        {
            const auto c = attempt[i];
            if (not((c >= '0' and c <= '9') or (c >= 'a' and c <= 'f')))
                return false;
            intent.attempt[i] = static_cast<char>(c);
            nonzero |= c != '0';
        }
        HANDLE token = nullptr;
        if (not nonzero or not OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
            return false;
        alignas(TOKEN_USER) BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
        wchar_t                  profile[MAX_PATH];
        DWORD                    length = MAX_PATH, bytes = 0;
        const bool               ok = GetTokenInformation(token, TokenUser, user, sizeof(user), &bytes) and
                        CopySid(sizeof(intent.sid), intent.sid, reinterpret_cast<TOKEN_USER*>(user)->User.Sid) and
                        GetUserProfileDirectoryW(token, profile, &length);
        if (not CloseHandle(token) or not ok or not profileLoaded(intent.sid) or profile[0] == 0 or profile[1] != ':' or
            profile[2] != '\\' or wcslen(profile) + wcslen(canonical) + 32 >= MAX_PATH)
            return false;
        const wchar_t drive[] = {profile[0], L':', L'\\', 0};
        if (GetDriveTypeW(drive) != DRIVE_FIXED)
            return false;
        const wchar_t* suffixes[] = {L"", L"\\AppData", L"\\AppData\\Local"};
        for (const wchar_t* suffix : suffixes)
        {
            if (swprintf_s(path, MAX_PATH, L"%ls%ls", profile, suffix) <= 0)
                return false;
            DWORD attributes = GetFileAttributesW(path);
            if (attributes == INVALID_FILE_ATTRIBUTES or not(attributes & FILE_ATTRIBUTE_DIRECTORY) or
                (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
                return false;
        }
        return swprintf_s(path, MAX_PATH, L"%ls\\AppData\\Local\\SC.Pem.%ls.journal", profile, canonical) > 0;
    }

    bool open(bool enroll, BYTE (&unique)[32])
    {
        file = CreateFileW(path, enroll ? GENERIC_WRITE : GENERIC_READ, 0, nullptr, enroll ? CREATE_NEW : OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        DWORD length = 0;
        if (file == INVALID_HANDLE_VALUE or not regularFile(file, length))
            return false;
        if (enroll)
            return length == 0;
        Record records[2];
        DWORD  count = 0;
        if (length != sizeof(records) or not ReadFile(file, records, length, &count, nullptr) or count != length or
            memcmp(records, &intent, sizeof(intent)) != 0)
            return false;
        Record completed = intent;
        completed.phase  = 'C';
        memcpy(completed.unique, records[1].unique, sizeof(unique));
        if (memcmp(&completed, records + 1, sizeof(completed)) != 0 or
            memcmp(completed.unique, intent.unique, sizeof(unique)) == 0)
            return false;
        memcpy(unique, completed.unique, sizeof(unique));
        return true;
    }

    bool append(const Record& record)
    {
        DWORD count = 0;
        return WriteFile(file, &record, sizeof(record), &count, nullptr) and count == sizeof(record) and
               FlushFileBuffers(file);
    }
};

struct Enrollment final : TlsSchannelImport
{
    Journal&       journal;
    const bool     enroll;
    const wchar_t* name;
    BYTE           unique[32] = {};
    unsigned       lookups    = 0;
    bool           absent     = false;
    bool           reopened   = false;

    Enrollment(TlsSchannelProvision& runtimeRef, Journal& store, bool creating, const wchar_t* requested)
        : TlsSchannelImport(runtimeRef), journal(store), enroll(creating), name(requested)
    {}

    bool reconciled() { return journal.open(enroll, unique); }

    Lookup open(NCRYPT_PROV_HANDLE current, LPCWSTR requested)
    {
        if (wcscmp(name, requested) or ++lookups > 2 or (lookups == 2 and (not journal.pending or current != provider)))
            return Lookup::Failed;
        provider                 = current;
        NCRYPT_KEY_HANDLE opened = 0;
        const auto        status = runtime.openKey(current, &opened, requested, 0, NCRYPT_SILENT_FLAG);
        if (status == ERROR_SUCCESS)
        {
            handle = opened;
            return Lookup::Found;
        }
        absent = enroll and lookups == 1 and status == NTE_BAD_KEYSET;
        return absent ? Lookup::Absent : Lookup::Failed;
    }

    bool mayCreate() const { return enroll and absent and lookups == 1 and not handle; }
    bool recordIntent()
    {
        journal.pending = mayCreate() and journal.append(journal.intent);
        return journal.pending;
    }
    bool createExclusive()
    {
        if (not journal.pending or not mayCreate())
            return false;
        NCRYPT_KEY_HANDLE created = 0;
        if (create(provider, &created, NCRYPT_RSA_ALGORITHM, name, 0, 0) != ERROR_SUCCESS)
            return false;
        handle = created;
        return true;
    }

    bool policy(DWORD& type, DWORD& usage, DWORD& exports) const
    {
        // A pre-existing key is never adopted by an enrollment attempt.
        return (not enroll or lookups == 2) and Base::policy(type, usage, exports);
    }

    bool matches(PCCERT_CONTEXT leaf)
    {
        if (not Base::matches(leaf))
            return false;
        wchar_t id[256] = {};
        DWORD   bytes   = 0;
        BYTE    digest[32];
        DWORD   size = sizeof(digest);
        if (runtime.get(handle, NCRYPT_UNIQUE_NAME_PROPERTY, reinterpret_cast<BYTE*>(id), sizeof(id), &bytes,
                        NCRYPT_SILENT_FLAG) != ERROR_SUCCESS or
            bytes < 4 or bytes > sizeof(id) or bytes % sizeof(wchar_t) or
            wcsnlen(id, ARRAYSIZE(id)) + 1 != bytes / sizeof(wchar_t) or
            not CryptHashCertificate2(BCRYPT_SHA256_ALGORITHM, 0, nullptr, reinterpret_cast<BYTE*>(id), bytes, digest,
                                      &size) or
            size != sizeof(digest))
            return false;
        if (enroll and lookups == 1)
        {
            memcpy(unique, digest, sizeof(unique));
            return journal.pending;
        }
        reopened = memcmp(unique, digest, sizeof(unique)) == 0;
        return reopened;
    }

    bool recordCompletion()
    {
        if (not journal.pending or not reopened or lookups != 2)
            return false;
        Record record = journal.intent;
        record.phase  = 'C';
        memcpy(record.unique, unique, sizeof(unique));
        return journal.append(record);
    }
};

bool leafDigest(Span<const char> chain, BYTE (&digest)[32])
{
    Span<const char> bodies[5];
    BYTE             der[16384];
    size_t           size   = 0;
    DWORD            length = sizeof(digest);
    return countTlsPemItems(chain, "-----BEGIN CERTIFICATE-----", "-----END CERTIFICATE-----", bodies) and
           decodeTlsPemBody(bodies[0], der, size) and
           CryptHashCertificate2(BCRYPT_SHA256_ALGORITHM, 0, nullptr, der, static_cast<DWORD>(size), digest,
                                 &length) and
           length == sizeof(digest);
}
} // namespace

#pragma comment(lib, "crypt32.lib")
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
    const auto           args = argv + argc - 4;
    Journal              journal;
    char                 chain[32768], key[16384];
    const auto           wipe = MakeDeferred([&] { SecureZeroMemory(key, sizeof(key)); });
    TlsCertificateChain  pem;
    TlsSchannelProvision runtime;
    Enrollment           provider(runtime, journal, enroll, args[0]);
    if (not journal.init(args[0], args[1]) or not readPem(args[2], chain, pem.pemCertificateChain) or
        not readPem(args[3], key, pem.pemPrivateKey) or not leafDigest(pem.pemCertificateChain, journal.intent.leaf) or
        not provider.predecode(pem))
    {
        fprintf(stderr, "Invalid profile, name, attempt or RSA-2048 PEM inputs. No enrollment attempted.\n");
        return 2;
    }
    TlsProvisionReport report;
    memcpy(report.name, journal.intent.name, sizeof(journal.intent.name));
    TlsServerCredentials credentials;
    const auto           policy = enroll ? TlsPersistence::AllowIfRequired : TlsPersistence::ExistingOnly;
    const auto           result = finishProvision(
        report, runtime.prepare(credentials, pem.pemCertificateChain, pem.pemPrivateKey, report, provider, policy));
    const bool released = credentials.close();
    const bool closed   = journal.close();
    const auto expected = enroll ? TlsProvisionDisposition::VerifiedCreation : TlsProvisionDisposition::VerifiedReuse;
    if (not result or not released or not closed or report.disposition != expected)
    {
        fprintf(stderr,
                "Refused name=%s attempt=%s phase=%u disposition=%u primary=%u cleanup=%u credentialsClosed=%d "
                "journalClosed=%d. Stop and reconcile manually. Do not retry.\n",
                report.name, journal.intent.attempt, unsigned(report.phase), unsigned(report.disposition),
                unsigned(report.primary.errorValue()), unsigned(report.cleanup.errorValue()), int(released),
                int(closed));
        return 1;
    }
    if (printf("%s name=%s attempt=%s leaf-sha256=", enroll ? "Enrolled" : "Verified", report.name,
               journal.intent.attempt) < 0)
        return 1;
    for (BYTE value : journal.intent.leaf)
        if (printf("%02x", unsigned(value)) != 2)
            return 1;
    return putchar('\n') != EOF and fflush(stdout) == 0 and not ferror(stdout) ? 0 : 1;
}
