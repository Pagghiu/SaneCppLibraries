// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once

#include "Libraries/Common/Deferred.h"

#include <Windows.h>
#include <ncrypt.h>
#include <string.h>

struct TlsTestSchannelKeys
{
    wchar_t names[64][256] = {};
    size_t  count          = 0;

    template <typename T>
    static T symbol(HMODULE library, const char* name)
    {
        FARPROC address = ::GetProcAddress(library, name);
        T       result  = nullptr;
        static_assert(sizeof(result) == sizeof(address), "Native function pointer size");
        memcpy(&result, &address, sizeof(result));
        return result;
    }

    bool capture(bool machine)
    {
        count = 0;

        HMODULE library = ::LoadLibraryExW(L"ncrypt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (library == nullptr)
            return false;
        const auto releaseLibrary = SC::MakeDeferred([&] { ::FreeLibrary(library); });
        const auto open       = symbol<decltype(&::NCryptOpenStorageProvider)>(library, "NCryptOpenStorageProvider");
        const auto enumerate  = symbol<decltype(&::NCryptEnumKeys)>(library, "NCryptEnumKeys");
        const auto freeBuffer = symbol<decltype(&::NCryptFreeBuffer)>(library, "NCryptFreeBuffer");
        const auto freeObject = symbol<decltype(&::NCryptFreeObject)>(library, "NCryptFreeObject");
        if (not open or not enumerate or not freeBuffer or not freeObject)
            return false;
        NCRYPT_PROV_HANDLE provider = 0;
        if (open(&provider, MS_KEY_STORAGE_PROVIDER, 0) != ERROR_SUCCESS)
            return false;
        const auto releaseProvider = SC::MakeDeferred([&] { (void)freeObject(provider); });

        void* state = nullptr;

        const auto releaseState = SC::MakeDeferred(
            [&]
            {
                if (state != nullptr)
                    (void)freeBuffer(state);
            });
        for (;;)
        {
            NCryptKeyName*  key    = nullptr;
            SECURITY_STATUS status = enumerate(provider, nullptr, &key, &state, machine ? NCRYPT_MACHINE_KEY_FLAG : 0);
            if (status == NTE_NO_MORE_ITEMS)
                return true;
            if (status != ERROR_SUCCESS)
                return false;
            const auto releaseKey = SC::MakeDeferred([&] { (void)freeBuffer(key); });
            size_t     length     = 0;
            while (length < 256 and key->pszName[length] != 0)
                ++length;
            if (count == 64 or length == 256)
                return false;
            memcpy(names[count++], key->pszName, (length + 1) * sizeof(wchar_t));
        }
    }

    bool contains(const wchar_t* name) const
    {
        for (size_t index = 0; index < count; ++index)
        {
            size_t offset = 0;
            while (name[offset] != 0 and names[index][offset] == name[offset])
                ++offset;
            if (name[offset] == 0 and names[index][offset] == 0)
                return true;
        }
        return false;
    }

    bool extends(const TlsTestSchannelKeys& baseline) const
    {
        for (size_t index = 0; index < baseline.count; ++index)
            if (not contains(baseline.names[index]))
                return false;
        return true;
    }

    bool equals(const TlsTestSchannelKeys& other) const { return count == other.count and extends(other); }
};
