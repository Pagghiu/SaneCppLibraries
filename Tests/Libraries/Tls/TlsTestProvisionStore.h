// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "Libraries/Tls/Internal/TlsTestHooks.h"
#include <string.h>
#include <windows.h>

// File-only trial coordinator. The caller must supply a protected, profile-local
// directory and an independently retained binding. No private bytes belong here.
struct TlsTestProvisionJournal final : SC::TlsTestHooks::NamedKeyScript::JournalStore
{
    struct Binding
    {
        char version[8] = "SC-PEM1";
        char phase      = 'P';

        char scope[64]  = "CurrentUser/Microsoft Software Key Storage Provider";
        char policy[48] = "RSA2048/signing-only/no-export";

        unsigned char profile[SECURITY_MAX_SID_SIZE] = {};

        char name[256] = {};

        unsigned char attempt[16]      = {};
        unsigned char publicSha256[32] = {};
    };

    enum class State
    {
        Invalid,
        Locked,
        Enrolled,
        Pending,
        Completed
    };
    BY_HANDLE_FILE_INFORMATION info = {};

    explicit TlsTestProvisionJournal(const Binding& binding) : expected(binding) {}
    TlsTestProvisionJournal(const TlsTestProvisionJournal&)            = delete;
    TlsTestProvisionJournal& operator=(const TlsTestProvisionJournal&) = delete;
    ~TlsTestProvisionJournal() { (void)close(); }

    bool close()
    {
        HANDLE previous = file;
        writable        = false;
        file            = INVALID_HANDLE_VALUE;
        state           = State::Invalid;
        return previous == INVALID_HANDLE_VALUE or CloseHandle(previous) != FALSE;
    }

    State open(const wchar_t* path, bool enroll)
    {
        if (file != INVALID_HANDLE_VALUE)
            return State::Invalid;
        state = State::Invalid;
        file = CreateFileW(path, enroll ? GENERIC_WRITE : GENERIC_READ, 0, nullptr, enroll ? CREATE_NEW : OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return GetLastError() == ERROR_SHARING_VIOLATION ? State::Locked : State::Invalid;
        if (not GetFileInformationByHandle(file, &info) or info.nNumberOfLinks != 1 or
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) or info.nFileSizeHigh != 0)
            return State::Invalid;
        if (enroll)
            return state = State::Enrolled;

        const DWORD size = info.nFileSizeLow;
        if (size != sizeof(Binding) and size != 2 * sizeof(Binding))
            return State::Invalid;
        Binding records[2];
        DWORD   read = 0;
        if (not ReadFile(file, records, size, &read, nullptr) or read != size or
            memcmp(&records[0], &expected, sizeof(Binding)) != 0)
            return State::Invalid;
        if (size == sizeof(Binding))
            return state = State::Pending;
        const auto completed = completion();
        if (memcmp(&records[1], &completed, sizeof(Binding)) != 0)
            return State::Invalid;
        return state = State::Completed;
    }

    using Journal = SC::TlsTestHooks::NamedKeyScript::Journal;
    Journal read() const override
    {
        switch (state)
        {
        case State::Enrolled: return Journal::Empty;
        case State::Pending: return Journal::Pending;
        case State::Completed: return Journal::Completed;
        default: return Journal::Unavailable;
        }
    }

    bool recordIntent() override { return state == State::Enrolled and append(State::Pending); }
    bool completeAttempt() override { return recordCompletion(expected); }
    bool recordCompletion(const Binding& receipt)
    {
        if (not writable or state != State::Pending)
            return false;
        state = State::Invalid;
        return memcmp(&receipt, &expected, sizeof(Binding)) == 0 and append(State::Completed);
    }

  private:
    HANDLE file     = INVALID_HANDLE_VALUE;
    State  state    = State::Invalid;
    bool   writable = false;

    const Binding expected;

    Binding completion() const
    {
        Binding record = expected;
        record.phase   = 'C';
        return record;
    }

    bool append(State next)
    {
        // A failed flush has unknown effects. Never retry on this handle.
        state = State::Invalid;

        DWORD      written = 0;
        const auto record  = next == State::Completed ? completion() : expected;
        if (not WriteFile(file, &record, sizeof(Binding), &written, nullptr) or written != sizeof(Binding) or
            not FlushFileBuffers(file))
            return false;
        writable = true;
        state    = next;
        return true;
    }
};
