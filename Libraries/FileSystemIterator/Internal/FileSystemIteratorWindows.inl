// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

#include "../../FileSystemIterator/FileSystemIterator.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

namespace SC
{
namespace FileSystemIteratorWindowsDetail
{
#include "../../Common/WindowsPath.inl"
}
} // namespace SC

namespace
{
static bool fileSystemIteratorNeedsWindowsLongPathTransport(SC::StringSpan path)
{
    return path.sizeInBytes() / sizeof(wchar_t) >= MAX_PATH;
}
} // namespace

struct SC::FileSystemIterator::Internal
{
    static ResultFileSystemIterator initFolderState(FolderState& entry, const wchar_t* path,
                                                    WIN32_FIND_DATAW& dirEnumerator, uint32_t depth)
    {
        entry.fileDescriptor = ::FindFirstFileW(path, &dirEnumerator);
        if (INVALID_HANDLE_VALUE == entry.fileDescriptor)
        {
            return ResultFileSystemIterator(FileSystemIteratorError::OpenDirectoryFailed,
                                            FileSystemIteratorErrorDetail::WindowsFindFirstFile,
                                            static_cast<uint32_t>(::GetLastError()), depth);
        }
        return ResultFileSystemIterator(true);
    }

    static void closeFolderState(FolderState& entry)
    {
        if (entry.fileDescriptor != INVALID_HANDLE_VALUE)
        {
            ::FindClose(entry.fileDescriptor);
        }
    }

    static void destroy(RecurseStack& recurseStack)
    {
        while (not recurseStack.isEmpty())
        {
            closeFolderState(recurseStack.back());
            recurseStack.pop_back();
        }
    }
};

SC::ResultFileSystemIterator SC::FileSystemIterator::initInternal(StringSpan        directory,
                                                                  Span<FolderState> recursiveEntries)
{
    recurseStack.recursiveEntries = recursiveEntries;
    recurseStack.currentEntry     = -1;

    if (not FileSystemIteratorWindowsDetail::WindowsPath::makeAbsoluteLogicalPath(directory, {}, currentPath))
        return ResultFileSystemIterator(FileSystemIteratorError::PathResolutionFailed,
                                        FileSystemIteratorErrorDetail::WindowsResolveLogicalPath, 0, 0);
    const size_t dirLen = currentPath.view().sizeInBytes() / sizeof(wchar_t);

    StringPath searchPath = currentPath;
    if (not searchPath.append(L"\\*.*"))
        return ResultFileSystemIterator(FileSystemIteratorError::PathTooLong, FileSystemIteratorErrorDetail::BuildPath,
                                        0, 0);
    FileSystemIteratorWindowsDetail::WindowsPath::TransportString transportPath;
    const wchar_t* searchPattern = searchPath.view().getNullTerminatedNative();
    if (fileSystemIteratorNeedsWindowsLongPathTransport(searchPath.view()))
    {
        if (not FileSystemIteratorWindowsDetail::WindowsPath::appendTransportPrefix(searchPath.view(), transportPath))
            return ResultFileSystemIterator(FileSystemIteratorError::PathTooLong,
                                            FileSystemIteratorErrorDetail::BuildPath, 0, 0);
        searchPattern = transportPath.view().getNullTerminatedNative();
    }
    {
        FolderState entry;
        entry.textLengthInBytes = dirLen * sizeof(wchar_t);
        SC_TRY(recurseStack.push_back(entry));
    }

    FolderState&      currentFolder = recurseStack.back();
    WIN32_FIND_DATAW& dirEnumerator = reinterpret_cast<WIN32_FIND_DATAW&>(dirEnumeratorBuffer);
    currentFolder.fileDescriptor    = ::FindFirstFileW(searchPattern, &dirEnumerator);

    if (INVALID_HANDLE_VALUE == currentFolder.fileDescriptor)
    {
        return ResultFileSystemIterator(FileSystemIteratorError::OpenDirectoryFailed,
                                        FileSystemIteratorErrorDetail::WindowsFindFirstFile,
                                        static_cast<uint32_t>(::GetLastError()), 0);
    }

    expectDotDirectories = true;
    return ResultFileSystemIterator(true);
}

SC::ResultFileSystemIterator SC::FileSystemIterator::enumerateNextInternal(Entry& entry, bool& hasEntry)
{
    hasEntry = false;
    if (recurseStack.isEmpty())
        return ResultFileSystemIterator(FileSystemIteratorError::NotInitialized);
    FolderState* parent = &recurseStack.back();
    static_assert(sizeof(dirEnumeratorBuffer) >= sizeof(WIN32_FIND_DATAW), "WIN32_FIND_DATAW");
    WIN32_FIND_DATAW& dirEnumerator = reinterpret_cast<WIN32_FIND_DATAW&>(dirEnumeratorBuffer);

    size_t dirLen = parent->textLengthInBytes / sizeof(wchar_t);

    for (;;)
    {
        if (!expectDotDirectories)
        {
            if (!::FindNextFileW(parent->fileDescriptor, &dirEnumerator))
            {
                const DWORD errorCode = ::GetLastError();
                if (errorCode != ERROR_NO_MORE_FILES)
                    return ResultFileSystemIterator(FileSystemIteratorError::DirectoryEnumerationFailed,
                                                    FileSystemIteratorErrorDetail::WindowsFindNextFile,
                                                    static_cast<uint32_t>(errorCode),
                                                    static_cast<uint32_t>(recurseStack.size() - 1));
                Internal::closeFolderState(recurseStack.back());
                recurseStack.pop_back();
                if (recurseStack.isEmpty())
                    return ResultFileSystemIterator(true);
                parent = &recurseStack.back();
                dirLen = parent->textLengthInBytes / sizeof(wchar_t);
                continue;
            }
        }
        expectDotDirectories = false;
        if (!(parent->gotDot1 && parent->gotDot2))
        {
            const bool isDot1 = ::wcsncmp(dirEnumerator.cFileName, L".", 2) == 0;
            const bool isDot2 = ::wcsncmp(dirEnumerator.cFileName, L"..", 3) == 0;
            if (isDot1)
                parent->gotDot1 = true;
            if (isDot2)
                parent->gotDot2 = true;
            if (isDot1 || isDot2)
                continue;
        }
        break;
    }

    entry.name = StringSpan::fromNullTerminated(dirEnumerator.cFileName, StringEncoding::Utf16);

    (void)currentPath.resize(dirLen);
    if (not currentPath.append(L"\\") or not currentPath.append(entry.name))
        return ResultFileSystemIterator(FileSystemIteratorError::PathTooLong, FileSystemIteratorErrorDetail::BuildPath,
                                        0, static_cast<uint32_t>(recurseStack.size() - 1));

    // FindFirstFileW reuses the enumeration buffer during automatic recursion.
    entry.name = StringSpan::fromNullTerminated(currentPath.view().getNullTerminatedNative() + dirLen + 1,
                                                StringEncoding::Utf16);
    entry.parentFileDescriptor = parent->fileDescriptor;
    entry.level                = static_cast<decltype(entry.level)>(recurseStack.size() - 1);
    if (dirEnumerator.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
    {
        entry.type = Type::Directory;
        if (options.recursive)
        {
            SC_TRY(recurseSubdirectoryInternal(entry));
        }
    }
    else
    {
        entry.type = Type::File;
    }

    if (options.forwardSlashes)
    {
        outputPath              = currentPath;
        wchar_t*     pathData   = outputPath.writableSpan().data();
        const size_t pathLength = outputPath.view().sizeInBytes() / sizeof(wchar_t);
        for (size_t i = 0; i < pathLength; ++i)
        {
            if (pathData[i] == L'\\')
                pathData[i] = L'/';
        }
        entry.path = outputPath.view();
    }
    else
    {
        entry.path = currentPath.view();
    }
    hasEntry = true;
    return ResultFileSystemIterator(true);
}

SC::ResultFileSystemIterator SC::FileSystemIterator::recurseSubdirectoryInternal(Entry& entry)
{
    StringPath recursePath;

    // Build subdirectory path
    recursePath = currentPath;
    (void)recursePath.resize(recurseStack.back().textLengthInBytes / sizeof(wchar_t));
    if (not recursePath.append(L"\\") or not recursePath.append(entry.name))
        return ResultFileSystemIterator(FileSystemIteratorError::PathTooLong, FileSystemIteratorErrorDetail::BuildPath,
                                        0, static_cast<uint32_t>(recurseStack.size()));

    {
        // Store the length of the sub directory without the trailing \*.* added later
        FolderState newParent;
        newParent.textLengthInBytes = recursePath.view().sizeInBytes();
        SC_TRY(recurseStack.push_back(newParent));
    }
    StringPath searchPath = recursePath;
    if (not searchPath.append(L"\\*.*"))
        return ResultFileSystemIterator(FileSystemIteratorError::PathTooLong, FileSystemIteratorErrorDetail::BuildPath,
                                        0, static_cast<uint32_t>(recurseStack.size() - 1));
    FileSystemIteratorWindowsDetail::WindowsPath::TransportString transportPath;
    const wchar_t* searchPattern = searchPath.view().getNullTerminatedNative();
    if (fileSystemIteratorNeedsWindowsLongPathTransport(searchPath.view()))
    {
        if (not FileSystemIteratorWindowsDetail::WindowsPath::appendTransportPrefix(searchPath.view(), transportPath))
            return ResultFileSystemIterator(FileSystemIteratorError::PathTooLong,
                                            FileSystemIteratorErrorDetail::BuildPath, 0,
                                            static_cast<uint32_t>(recurseStack.size() - 1));
        searchPattern = transportPath.view().getNullTerminatedNative();
    }

    FolderState&      currentFolder = recurseStack.back();
    WIN32_FIND_DATAW& dirEnumerator = reinterpret_cast<WIN32_FIND_DATAW&>(dirEnumeratorBuffer);
    currentFolder.fileDescriptor    = ::FindFirstFileW(searchPattern, &dirEnumerator);
    if (INVALID_HANDLE_VALUE == currentFolder.fileDescriptor)
    {
        return ResultFileSystemIterator(
            FileSystemIteratorError::OpenDirectoryFailed, FileSystemIteratorErrorDetail::WindowsFindFirstFile,
            static_cast<uint32_t>(::GetLastError()), static_cast<uint32_t>(recurseStack.size() - 1));
    }

    expectDotDirectories = true;
    return ResultFileSystemIterator(true);
}
