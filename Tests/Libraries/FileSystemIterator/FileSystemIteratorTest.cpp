// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Libraries/FileSystemIterator/FileSystemIterator.h"
#include "Libraries/FileSystem/FileSystem.h"
#include "Libraries/FileSystemIterator/FileSystemIteratorErrorFormatter.h"
#include "Libraries/Strings/Path.h"
#include "Libraries/Strings/StringView.h"
#include "Libraries/Testing/Testing.h"

#include <string.h>
#if SC_PLATFORM_WINDOWS
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#else
#include <dirent.h>
#include <errno.h>
#include <unistd.h>
#endif
namespace SC
{
struct FileSystemIteratorTest;
}

struct SC::FileSystemIteratorTest : public SC::TestCase
{
    FileSystemIteratorTest(SC::TestReport& report) : TestCase(report, "FileSystemIteratorTest")
    {
        using namespace SC;
        if (test_section("recursive manual"))
        {
            walkRecursiveManual();
        }
        if (test_section("recursive"))
        {
            walkRecursive();
        }
        if (test_section("not enough"))
        {
            walkNotEnough();
        }
        if (test_section("completion and sticky errors"))
        {
            completionAndStickyErrors();
        }
#if !SC_PLATFORM_APPLE
        if (test_section("native enumeration failure is not exhaustion"))
        {
            nativeEnumerationFailure();
        }
#endif
        if (test_section("structured errors and formatter"))
        {
            structuredErrorsAndFormatter();
        }
#if SC_PLATFORM_WINDOWS
        if (test_section("prefixed input logical output"))
        {
            prefixedInputLogicalOutput();
        }
#endif
    };
    inline void walkRecursiveManual();
    inline void walkRecursive();
    inline void walkNotEnough();
    inline void completionAndStickyErrors();
    inline void nativeEnumerationFailure();
    inline void structuredErrorsAndFormatter();
#if SC_PLATFORM_WINDOWS
    inline void prefixedInputLogicalOutput();
#endif
};

void SC::FileSystemIteratorTest::walkRecursive()
{
    //! [walkRecursiveSnippet]
    FileSystemIterator::FolderState entries[16];

    FileSystemIterator fsIterator;
    fsIterator.options.recursive = true;
    SC_TEST_EXPECT(fsIterator.init(report.applicationRootDirectory.view(), entries));
    while (fsIterator.enumerateNext())
    {
        report.console.printLine(fsIterator.get().path);
    }
    SC_TEST_EXPECT(fsIterator.checkErrors());
    //! [walkRecursiveSnippet]

    FileSystem fs;
    SC_TEST_EXPECT(fs.init(report.applicationRootDirectory.view()));
    SC_TEST_EXPECT(fs.makeDirectoryRecursive("iteratorLevels/outer/inner"));
    SC_TEST_EXPECT(fs.writeString("iteratorLevels/outer/inner/file", "test"));
    SC_TEST_EXPECT(fs.writeString("iteratorLevels/outer/sibling", "test"));
    StringPath root;
    SC_TEST_EXPECT(root.assign(report.applicationRootDirectory.view()));
    SC_TEST_EXPECT(root.append("/iteratorLevels"));
    SC_TEST_EXPECT(fsIterator.init(root.view(), entries));
    int count = 0;
    while (fsIterator.enumerateNext())
    {
        const auto&      entry = fsIterator.get();
        const StringView name(entry.name);
        SC_TEST_EXPECT((name == "outer" and entry.level == 0) or
                       ((name == "inner" or name == "sibling") and entry.level == 1) or
                       (name == "file" and entry.level == 2));
        ++count;
    }
    SC_TEST_EXPECT(fsIterator.checkErrors());
    SC_TEST_EXPECT(count == 4);
    SC_TEST_EXPECT(fs.removeDirectoryRecursive("iteratorLevels"));
}

void SC::FileSystemIteratorTest::walkNotEnough()
{
    //! [walkNotEnoughSnippet]
    // Test that unsufficient number of folderStates leads to failure to iterate
    // One FolderState is needed for current directory, plus one for each level
    // of recursion done when iterating.

    FileSystemIterator::FolderState folderStates[1];

    FileSystem fs;
    SC_TEST_EXPECT(fs.init(report.applicationRootDirectory.view()));
    SC_TEST_EXPECT(fs.makeDirectory("test"));
    FileSystemIterator fsIterator;
    fsIterator.options.recursive = true;
    SC_TEST_EXPECT(fsIterator.init(report.applicationRootDirectory.view(), folderStates));
    while (fsIterator.enumerateNext())
    {
        report.console.printLine(fsIterator.get().path);
    }
    const ResultFileSystemIterator traversalResult = fsIterator.checkErrors();
    SC_TEST_EXPECT(traversalResult.isError(FileSystemIteratorError::RecursionLimitExceeded));
    SC_TEST_EXPECT(traversalResult.depth == 1);
    SC_TEST_EXPECT(traversalResult.detail == FileSystemIteratorErrorDetail::PushRecursionState);
    SC_TEST_EXPECT(fsIterator.checkErrors().isError(FileSystemIteratorError::RecursionLimitExceeded));
    SC_TEST_EXPECT(fs.removeEmptyDirectory("test"));
    //! [walkNotEnoughSnippet]
}

void SC::FileSystemIteratorTest::completionAndStickyErrors()
{
    FileSystemIterator beforeInit;
    SC_TEST_EXPECT(not beforeInit.enumerateNext());
    SC_TEST_EXPECT(beforeInit.checkErrors().isError(FileSystemIteratorError::NotInitialized));
    SC_TEST_EXPECT(not beforeInit.enumerateNext());
    SC_TEST_EXPECT(beforeInit.checkErrors().isError(FileSystemIteratorError::NotInitialized));

    FileSystemIterator             failedInit;
    const ResultFileSystemIterator missing = failedInit.init("FileSystemIteratorMissingDirectory", {});
    SC_TEST_EXPECT(missing.isError(FileSystemIteratorError::RecursionLimitExceeded));
    SC_TEST_EXPECT(failedInit.checkErrors().isError(FileSystemIteratorError::RecursionLimitExceeded));

    FileSystem fs;
    SC_TEST_EXPECT(fs.init(report.applicationRootDirectory.view()));
    constexpr StringView emptyDirectory = "FileSystemIteratorEmpty";
    (void)fs.removeEmptyDirectory(emptyDirectory);
    SC_TEST_EXPECT(fs.makeDirectory(emptyDirectory));

    StringPath emptyPath;
    SC_TEST_EXPECT(Path::join(emptyPath, {report.applicationRootDirectory.view(), emptyDirectory}));
    FileSystemIterator::FolderState entries[1];

    StringPath missingPath;
    SC_TEST_EXPECT(
        Path::join(missingPath, {report.applicationRootDirectory.view(), "FileSystemIteratorMissingDirectory"}));
    const ResultFileSystemIterator openFailure = failedInit.init(missingPath.view(), entries);
    SC_TEST_EXPECT(openFailure.isError(FileSystemIteratorError::OpenDirectoryFailed));
    SC_TEST_EXPECT(openFailure.nativeError != 0);
#if SC_PLATFORM_WINDOWS
    SC_TEST_EXPECT(openFailure.detail == FileSystemIteratorErrorDetail::WindowsFindFirstFile);
#else
    SC_TEST_EXPECT(openFailure.detail == FileSystemIteratorErrorDetail::PosixOpen);
#endif
    SC_TEST_EXPECT(failedInit.checkErrors().isError(FileSystemIteratorError::OpenDirectoryFailed));

    SC_TEST_EXPECT(failedInit.init(emptyPath.view(), entries));
#if !SC_PLATFORM_WINDOWS
    errno = EBADF; // Empty-directory exhaustion must not inherit an unrelated stale native error.
#endif
    SC_TEST_EXPECT(not failedInit.enumerateNext());
    SC_TEST_EXPECT(failedInit.checkErrors());
    SC_TEST_EXPECT(not failedInit.enumerateNext());
    SC_TEST_EXPECT(failedInit.checkErrors());

    FileSystemIterator invalidRecursion;
    invalidRecursion.options.recursive = true;
    SC_TEST_EXPECT(invalidRecursion.init(emptyPath.view(), entries));
    const ResultFileSystemIterator recursionResult = invalidRecursion.recurseSubdirectory();
    SC_TEST_EXPECT(recursionResult.isError(FileSystemIteratorError::InvalidRecursionState));
    SC_TEST_EXPECT(invalidRecursion.checkErrors().isError(FileSystemIteratorError::InvalidRecursionState));

    SC_TEST_EXPECT(fs.removeEmptyDirectory(emptyDirectory));
}

void SC::FileSystemIteratorTest::nativeEnumerationFailure()
{
#if !SC_PLATFORM_APPLE
    FileSystem fs;
    SC_TEST_EXPECT(fs.init(report.applicationRootDirectory.view()));
    constexpr StringView directory = "FileSystemIteratorReadFailure";
    (void)fs.removeEmptyDirectory(directory);
    SC_TEST_EXPECT(fs.makeDirectory(directory));
    StringPath path;
    SC_TEST_EXPECT(Path::join(path, {report.applicationRootDirectory.view(), directory}));
    {
        FileSystemIterator::FolderState entries[1];
        FileSystemIterator              iterator;
        SC_TEST_EXPECT(iterator.init(path.view(), entries));
        // Invalidate the native enumeration handle in caller-owned state. The next OS read must fail,
        // not silently report an empty directory. No unrelated handle is opened before iterator cleanup.
#if SC_PLATFORM_WINDOWS
        SC_TEST_EXPECT(::FindClose(entries[0].fileDescriptor));
        entries[0].fileDescriptor = INVALID_HANDLE_VALUE;
#else
        const int enumerationDescriptor = dirfd(static_cast<DIR*>(entries[0].dirEnumerator));
        SC_TEST_EXPECT(::close(enumerationDescriptor) == 0);
        if (entries[0].fileDescriptor == enumerationDescriptor)
            entries[0].fileDescriptor = -1;
#endif
        SC_TEST_EXPECT(not iterator.enumerateNext());
        const ResultFileSystemIterator failure = iterator.checkErrors();
        SC_TEST_EXPECT(failure.isError(FileSystemIteratorError::DirectoryEnumerationFailed));
        SC_TEST_EXPECT(failure.depth == 0);
#if SC_PLATFORM_WINDOWS
        SC_TEST_EXPECT(failure.detail == FileSystemIteratorErrorDetail::WindowsFindNextFile);
        SC_TEST_EXPECT(failure.nativeError == ERROR_INVALID_HANDLE);
#else
        SC_TEST_EXPECT(failure.detail == FileSystemIteratorErrorDetail::PosixReadDir);
        SC_TEST_EXPECT(failure.nativeError == EBADF);
#endif
        SC_TEST_EXPECT(not iterator.enumerateNext());
        SC_TEST_EXPECT(iterator.checkErrors().isError(FileSystemIteratorError::DirectoryEnumerationFailed));
        SC_TEST_EXPECT(iterator.init(path.view(), entries));
#if !SC_PLATFORM_WINDOWS
        errno = EBADF; // Successful exhaustion must not inherit an unrelated stale errno.
#endif
        SC_TEST_EXPECT(not iterator.enumerateNext());
        SC_TEST_EXPECT(iterator.checkErrors());
    }
    SC_TEST_EXPECT(fs.removeEmptyDirectory(directory));
#endif
}

void SC::FileSystemIteratorTest::structuredErrorsAndFormatter()
{
    static_assert(sizeof(ResultFileSystemIterator) == 16, "ResultFileSystemIterator must remain 16 bytes");
    static_assert(sizeof(void*) != 8 or sizeof(ResultFileSystemIterator) == sizeof(Result) + 8,
                  "ResultFileSystemIterator detail must fit the final 16-byte target");
    static_assert(__is_standard_layout(ResultFileSystemIterator),
                  "ResultFileSystemIterator must remain standard-layout");
    static_assert(TypeTraits::IsTriviallyCopyable<ResultFileSystemIterator>::value,
                  "ResultFileSystemIterator must remain trivially copyable");

    ResultFileSystemIterator detailed(FileSystemIteratorError::OpenDirectoryFailed,
                                      FileSystemIteratorErrorDetail::PosixOpen, 12345, 54321);
    char                     message[128];
    ResultErrorFormat        formatted = formatFileSystemIteratorError(detailed, message);
    SC_TEST_EXPECT(formatted);
    SC_TEST_EXPECT(formatted.requiredCapacity <= sizeof(message));
    const StringView messageView = StringView::fromNullTerminated(message, StringEncoding::Ascii);
    SC_TEST_EXPECT(messageView.containsString("12345"));
    SC_TEST_EXPECT(messageView.containsString("54321"));

    const Result plain = detailed;
    SC_TEST_EXPECT(plain.isError(FileSystemIteratorResultCategory, FileSystemIteratorError::OpenDirectoryFailed));
    SC_TEST_EXPECT(detailed.detail == FileSystemIteratorErrorDetail::PosixOpen);

    ResultFileSystemIterator rootFailure(FileSystemIteratorError::PathTooLong, FileSystemIteratorErrorDetail::BuildPath,
                                         0, 0);
    char                     rootMessage[128];
    formatted = formatFileSystemIteratorError(rootFailure, rootMessage);
    SC_TEST_EXPECT(formatted);
    SC_TEST_EXPECT(formatted.requiredCapacity <= sizeof(rootMessage));

    ResultFileSystemIterator unknownDetail(FileSystemIteratorError::PathTooLong,
                                           static_cast<FileSystemIteratorErrorDetail>(999), 0, 0);
    formatted = formatFileSystemIteratorError(unknownDetail, rootMessage);
    SC_TEST_EXPECT(formatted.status == ResultErrorFormatStatus::UnknownError);
    SC_TEST_EXPECT(rootMessage[0] == '\0');

    const ResultFileSystemIterator foreign(Result::Error(ResultCategory(1234), 1));
    SC_TEST_EXPECT(not foreign);
    SC_TEST_EXPECT(foreign.nativeError == 0);
    SC_TEST_EXPECT(foreign.depth == 0);
    SC_TEST_EXPECT(foreign.detail == FileSystemIteratorErrorDetail::None);
    SC_TEST_EXPECT(foreign.result.isError(ResultCategory(1234), 1));
    formatted = formatFileSystemIteratorError(foreign, message);
    SC_TEST_EXPECT(formatted.status == ResultErrorFormatStatus::ForeignCategory);

    formatted = formatFileSystemIteratorError(Result(true), message);
    SC_TEST_EXPECT(formatted.status == ResultErrorFormatStatus::NotAnError);
    formatted = formatFileSystemIteratorError(Result::Error(ResultCategory(1234), 1), message);
    SC_TEST_EXPECT(formatted.status == ResultErrorFormatStatus::ForeignCategory);
    formatted = formatFileSystemIteratorError(Result::Error(FileSystemIteratorResultCategory, 9999), message);
    SC_TEST_EXPECT(formatted.status == ResultErrorFormatStatus::UnknownError);
}
void SC::FileSystemIteratorTest::walkRecursiveManual()
{
    //! [walkRecursiveManualSnippet]
    FileSystemIterator::FolderState entries[16];

    FileSystemIterator fsIterator;
    fsIterator.options.recursive = false; // As we manually call recurseSubdirectory
    SC_TEST_EXPECT(fsIterator.init(report.applicationRootDirectory.view(), entries));
    while (fsIterator.enumerateNext())
    {
        const FileSystemIterator::Entry& entry = fsIterator.get();
        report.console.printLine(entry.path);
        // Only recurse directories not ending with "someExcludePattern"
        if (entry.isDirectory() and not StringView(entry.name).endsWith("someExcludePattern"))
        {
            SC_TEST_EXPECT(fsIterator.recurseSubdirectory());
        }
    }
    SC_TEST_EXPECT(fsIterator.checkErrors());
    //! [walkRecursiveManualSnippet]
}

#if SC_PLATFORM_WINDOWS
void SC::FileSystemIteratorTest::prefixedInputLogicalOutput()
{
    FileSystemIterator::FolderState entries[16];

    StringPath prefixedRoot;
    SC_TEST_EXPECT(prefixedRoot.assign("\\\\?\\"_a8));
    SC_TEST_EXPECT(prefixedRoot.append(report.applicationRootDirectory.view()));

    FileSystemIterator fsIterator;
    SC_TEST_EXPECT(fsIterator.init(prefixedRoot.view(), entries));
    SC_TEST_EXPECT(fsIterator.enumerateNext());
    SC_TEST_EXPECT(not StringView(fsIterator.get().path).startsWith("\\\\?\\"_a8));
    SC_TEST_EXPECT(fsIterator.checkErrors());
}
#endif

namespace SC
{
void runFileSystemIteratorTest(SC::TestReport& report) { FileSystemIteratorTest test(report); }
} // namespace SC
