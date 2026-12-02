// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once

#include "Libraries/Tls/Tls.h"

#if SC_PLATFORM_WINDOWS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

struct TlsTestBorrowedIdentity
{
    char leaf[16384]         = {};
    char intermediate[16384] = {};
    char wrongLeaf[16384]    = {};
    char rootPem[4096]       = {};

    wchar_t keyName[256]        = {};
    wchar_t missingKeyName[256] = {};

    SC::Span<const char> intermediates[1];

    SC::TlsSchannelBorrowedIdentity identity;

    SC::Span<const char> wrongLeafDer;
    SC::Span<const char> rootCertificatePem;

    static bool environment(const char* name, char* output, size_t capacity)
    {
        size_t required = 0;
        if (getenv_s(&required, output, capacity, name) != 0 or required <= 1 or required > capacity)
        {
            printf("Borrowed identity fixture requires %s\n", name);
            return false;
        }
        return true;
    }

    static bool certificate(const char* variable, SC::Span<char> storage, SC::Span<const char>& result)
    {
        char path[1024] = {};
        if (not environment(variable, path, sizeof(path)))
            return false;
        FILE* file = nullptr;
        if (fopen_s(&file, path, "rb") != 0 or file == nullptr)
            return false;
        size_t     size   = fread(storage.data(), 1, storage.sizeInBytes(), file);
        const bool valid  = size != 0 and not ferror(file) and fgetc(file) == EOF;
        const int  closed = fclose(file);
        if (not valid or closed != 0)
            return false;
        result = {storage.data(), size};
        return true;
    }

    bool loadLeaf()
    {
        char name[768] = {};
        if (not environment("SC_TLS_BORROWED_KEY_NAME", name, sizeof(name)))
            return false;
        int units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, keyName, 248);
        if (units <= 1)
            return false;
        memcpy(missingKeyName, keyName, static_cast<size_t>(units - 1) * sizeof(wchar_t));
        const wchar_t suffix[] = L"-absent";
        memcpy(missingKeyName + units - 1, suffix, sizeof(suffix));
        identity.keyName =
            SC::StringSpan({reinterpret_cast<const char*>(keyName), static_cast<size_t>(units - 1) * sizeof(wchar_t)},
                           true, SC::StringEncoding::Utf16);
        identity.intermediateCertificatesDer = {};
        return certificate("SC_TLS_BORROWED_LEAF_DER", leaf, identity.leafCertificateDer);
    }

    bool load()
    {
        if (not loadLeaf() or not certificate("SC_TLS_BORROWED_INTERMEDIATE_DER", intermediate, intermediates[0]) or
            not certificate("SC_TLS_BORROWED_WRONG_DER", wrongLeaf, wrongLeafDer) or
            not certificate("SC_TLS_BORROWED_ROOT_PEM", rootPem, rootCertificatePem))
            return false;
        identity.intermediateCertificatesDer = intermediates;
        return true;
    }
};
#endif
