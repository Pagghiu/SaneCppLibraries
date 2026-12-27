// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "../Common/CompilerMacrosExport.h"
#ifndef SC_EXPORT_LIBRARY_FILE
#define SC_EXPORT_LIBRARY_FILE 0
#endif
#define SC_FILE_EXPORT SC_COMPILER_LIBRARY_EXPORT(SC_EXPORT_LIBRARY_FILE)

#include "../Common/IGrowableBufferSpan.h"
#include "../Common/IGrowableBufferStringPath.h"
#include "../Common/PlatformMacrosInstructionSet.h"
#include "../Common/PlatformMacrosType.h"
#include "../Common/PrimitiveDefinitions.h"
#include "../Common/Span.h"
#include "../Common/StringSpan.h"
#include "../Common/UniqueHandle.h"
#include "FileError.h"

//! @defgroup group_file File
//! @copybrief library_file (see @ref library_file for more details)

namespace SC
{
namespace detail
{
#if SC_PLATFORM_WINDOWS
struct SC_FILE_EXPORT FileDescriptorDefinition
{
    using Handle = void*; // HANDLE
    static ResultFile releaseHandle(Handle& handle);
#ifdef __clang__
    static constexpr void* Invalid = __builtin_constant_p(-1) ? (void*)-1 : (void*)-1; // INVALID_HANDLE_VALUE
#else
    static constexpr void* Invalid = (void*)-1; // INVALID_HANDLE_VALUE
#endif
};

#else
//! [UniqueHandleDeclaration1Snippet]

/// @brief Definition used to declare FileDescriptor (as argument to UniqueHandle)
struct SC_FILE_EXPORT FileDescriptorDefinition
{
    using Handle = int; // fd
    static ResultFile releaseHandle(Handle& handle);

    static constexpr Handle Invalid = -1; // invalid fd
};
//! [UniqueHandleDeclaration1Snippet]
#endif
} // namespace detail

//! @addtogroup group_file
//! @{

/// @brief A structure to describe metadata associated with an open descriptor
enum class FileDescriptorEntryType : uint8_t
{
    Unknown,
    File,
    Directory,
    SymbolicLink,
    Other,
};

/// @brief A structure to describe file stats queried through a file descriptor
struct FileDescriptorStat
{
    FileDescriptorEntryType entryType = FileDescriptorEntryType::Unknown; ///< Type of entry associated with descriptor

    size_t fileSize      = 0; ///< Size of the file in bytes
    size_t hardLinkCount = 0; ///< Number of hard links to the entry
    TimeMs creationTime;      ///< Time when file was created when available
    TimeMs accessedTime;      ///< Time when file was last accessed when available
    TimeMs modifiedTime;      ///< Time when file was last modified

    struct
    {
        uint32_t mode          = 0; ///< POSIX st_mode
        uint32_t uid           = 0; ///< POSIX st_uid
        uint32_t gid           = 0; ///< POSIX st_gid
        uint64_t inode         = 0; ///< POSIX st_ino
        uint64_t device        = 0; ///< POSIX st_dev
        uint64_t specialDevice = 0; ///< POSIX st_rdev
        uint64_t blocks        = 0; ///< POSIX st_blocks
        uint64_t blockSize     = 0; ///< POSIX st_blksize
    } posix;

    struct
    {
        uint32_t attributes         = 0; ///< Windows file attributes
        uint32_t reparseTag         = 0; ///< Windows reparse tag
        uint32_t volumeSerialNumber = 0; ///< Windows volume serial number
        uint64_t fileIndex          = 0; ///< Windows file index
    } windows;
};

/// @brief Options used to open a file descriptor
struct SC_FILE_EXPORT FileOpen
{
    /// @brief Indicates the mode in which the file should be opened (read, write, append, etc.)
    enum Mode : uint8_t
    {
        Read = 0,   ///< `r`  Open for reading. An error occurs if the file does not exist.
        ReadWrite,  ///< `r+` Open for reading and writing. An error occurs if the file does not exist.
        Append,     ///< `a`  Open for appending. The file is created if it does not exist.
        AppendRead, ///< `a+` Open for reading and appending. The file is created if it does not exist.
        Write,      ///< `w`  Open for writing. The file is created (if it does not exist) or truncated (if it exists).
        WriteRead,  ///< `w+` Open for reading and writing. The file is created (if it does not exist) or truncated.
    };

    FileOpen(Mode mode = Read) : mode(mode) {}

    Mode mode;                ///< Open mode (read, write, append, etc.). See FileOpen::Mode for more details.
    bool inheritable = false; ///< Set to true to make the file visible to child processes
    bool blocking    = true;  ///< Set to false if file will be used for Async I/O (see @ref library_async)
    bool sync        = false; ///< Set to true to open file in synchronous mode, bypassing local file system cache
    bool shareDelete = false; ///< Windows: allow reopening a file marked for deletion on close
    bool exclusive   = false; ///< Set to true to fail if the file already exists (like 'x' flag in fopen)

#if !SC_PLATFORM_WINDOWS
    int toPosixFlags() const;
    int toPosixAccess() const;
#endif
};
//! [UniqueHandleDeclaration2Snippet]

/// @brief Open, read and write to/from a file descriptor (like a file or pipe).
struct SC_FILE_EXPORT FileDescriptor : public UniqueHandle<detail::FileDescriptorDefinition>
{
    using UniqueHandle::UniqueHandle;

    ///...
    //! [UniqueHandleDeclaration2Snippet]

    /// @brief Opens a file descriptor handle for writing to /dev/null or equivalent on current OS.
    /// @return `true` if file has been opened successfully
    ResultFile openForWriteToDevNull();

    /// @brief Opens a duplicated file descriptor handle for reading from stdout.
    /// @note The returned handle CAN be closed because it will be a duplicate of the original handle.
    ResultFile openStdOutDuplicate();

    /// @brief Opens a duplicated file descriptor handle for reading from stderr.
    /// @note The returned handle CAN be closed because it will be a duplicate of the original handle.
    ResultFile openStdErrDuplicate();

    /// @brief Opens a duplicated file descriptor handle for reading from stdin.
    /// @note The returned handle CAN be closed because it will be a duplicate of the original handle.
    ResultFile openStdInDuplicate();

    /// @brief Opens a file descriptor handle from a file system path.
    /// @param path The absolute path to file. It MUST be encoded in ASCII,UTF-8/16 on Windows, ASCII,UTF-8 on POSIX.
    /// @param mode The mode used to open file (read-only, write-append etc.)
    /// @return Valid Result if file is opened successfully
    ResultFile open(StringSpan path, FileOpen mode);

    /// @brief Reads bytes at offset into user supplied span
    /// @param data Span of bytes where data should be written to
    /// @param actuallyRead A sub-span of data of the actually read bytes. A zero sized span means EOF.
    /// @param offset Offset from begin of the file descriptor where read should be started
    /// @return Valid result if read succeeded
    ResultFile read(Span<char> data, Span<char>& actuallyRead, uint64_t offset);

    /// @brief Reads bytes at offset into user supplied span
    /// @param data Span of bytes where data should be written to
    /// @param actuallyRead A sub-span of data of the actually read bytes. A zero sized span means EOF.
    /// @param offset Offset from begin of the file descriptor where read should be started
    /// @return Valid result if read succeeded
    ResultFile read(Span<uint8_t> data, Span<uint8_t>& actuallyRead, uint64_t offset);

    /// @brief Reads bytes from current position (FileDescriptor::seek) into user supplied Span
    /// @param data Span of bytes where data should be written to
    /// @param actuallyRead A sub-span of data of the actually read bytes. A zero sized span means EOF.
    /// @return Valid result if read succeeded
    ResultFile read(Span<char> data, Span<char>& actuallyRead);

    /// @brief Reads bytes from current position (FileDescriptor::seek) into Span, until full or EOF is reached
    /// @param data Span of bytes where data should be written to
    /// @param actuallyRead A sub-span of data of the actually read bytes. A zero sized span means EOF.
    /// @return Valid result if read succeeded
    ResultFile readUntilFullOrEOF(Span<char> data, Span<char>& actuallyRead);

    /// @brief Fill data or report IncompleteRead with a byte count when representable if EOF interrupts the read.
    ResultFile readExact(Span<char> data);

    /// @brief Reads bytes from current position (FileDescriptor::seek) into user supplied Span
    /// @param data Span of bytes where data should be written to
    /// @param actuallyRead A sub-span of data of the actually read bytes. A zero sized span means EOF.
    /// @return Valid result if read succeeded
    ResultFile read(Span<uint8_t> data, Span<uint8_t>& actuallyRead);

    /// @brief Reads into a given dynamic buffer until End of File (EOF) is signaled.
    ///        It works also for non-seekable file descriptors (stdout / in / err).
    /// @tparam T Type of the destination buffer implementing IGrowableBuffer interface (String, SmallString, Buffer)
    /// @param destination A destination buffer to write to (it will be resized as needed)
    /// @return Valid result if read succeeded until EOF
    template <typename T>
    ResultFile readUntilEOF(T& destination)
    {
        return readUntilEOF(GrowableBuffer<T>{destination});
    }

    /// @brief Reads into a given dynamic buffer until End of File (EOF) is signaled.
    ///        It works also for non-seekable file descriptors (stdout / in / err).
    /// @param buffer A destination buffer to write to (it will be resized as needed)
    /// @return Valid result if read succeeded until EOF
    ResultFile readUntilEOF(IGrowableBuffer&& buffer);

    /// @brief Writes a string to the file descriptor
    /// @param data The string data to write
    /// @return Valid result if write succeeded
    ResultFile writeString(StringSpan data);

    /// @brief Writes bytes at offset from start of the file descriptor
    /// @param data Span of bytes containing the data to write
    /// @param offset Offset from begin of file descriptor to start writing
    /// @return Valid result if write succeeded
    ResultFile write(Span<const char> data, uint64_t offset);

    /// @brief Writes bytes at offset from start of the file descriptor
    /// @param data Span of bytes containing the data to write
    /// @param offset Offset from begin of file descriptor to start writing
    /// @return Valid result if write succeeded
    ResultFile write(Span<const uint8_t> data, uint64_t offset);

    /// @brief Writes bytes from current position (FileDescriptor::seek) of the file descriptor
    /// @param data Span of bytes containing the data to write
    /// @return Valid result if write succeeded
    ResultFile write(Span<const char> data);

    /// @brief Writes bytes from current position (FileDescriptor::seek) of the file descriptor
    /// @param data Span of bytes containing the data to write
    /// @return Valid result if write succeeded
    ResultFile write(Span<const uint8_t> data);

    /// @brief How the offset to FileDescriptor::seek is defined
    enum SeekMode
    {
        SeekStart,   ///< Offset to FileDescriptor::seek is to be applied from start of descriptor
        SeekEnd,     ///< Offset to FileDescriptor::seek is to be applied (backwards) from end of descriptor
        SeekCurrent, ///< Offset to FileDescriptor::seek is to be applied from current descriptor position
    };

    /// @brief Changes the current position in the file descriptor, if seekable.
    /// @param seekMode How the offset is defined (from start, end, current)
    /// @param offset An offset to be applied according to seekMode to this descriptor (can be negative)
    /// @return Valid result if seek succeeds
    ResultFile seek(SeekMode seekMode, int64_t offset);

    /// @brief Gets current descriptor position (if seekable)
    /// @param position (output) current position of file descriptor
    /// @return Valid result if seek succeeds
    ResultFile currentPosition(size_t& position) const;

    /// @brief Gets total file size in bytes (if seekable)
    /// @param sizeInBytes (output) total size of file
    /// @return Valid result if seek succeeds
    ResultFile sizeInBytes(size_t& sizeInBytes) const;

    /// @brief Obtains richer metadata associated with the currently open descriptor
    /// @param[out] fileStat Destination structure receiving descriptor metadata
    /// @return Valid result if metadata was read successfully
    ResultFile stat(FileDescriptorStat& fileStat) const;

    /// @brief Change file permission bits for the currently open descriptor
    /// @param mode Platform-native numeric mode bits
    /// @return Valid result if permissions were updated successfully
    ResultFile chmod(uint32_t mode);

    /// @brief Change owner and group for the currently open descriptor
    /// @param uid Platform-native numeric owner identifier
    /// @param gid Platform-native numeric group identifier
    /// @return Valid result if ownership was updated successfully
    ResultFile chown(uint32_t uid, uint32_t gid);

    /// @brief Flush file data and metadata to stable storage
    /// @return Valid result if synchronization succeeded
    ResultFile sync();

    /// @brief Flush file data to stable storage
    /// @return Valid result if synchronization succeeded
    ResultFile syncData();

    /// @brief Resize the underlying file to the specified size in bytes
    /// @param sizeInBytes New desired file size
    /// @return Valid result if truncation succeeded
    ResultFile truncate(uint64_t sizeInBytes);

  private:
    friend struct File;
    friend struct PipeDescriptor;
    struct Internal;
};

/// @brief Owns an exclusively created read/write file in a trusted absolute directory.
/// @details The path is borrowed until close or destruction. On Windows set FileOpen::shareDelete
/// when reopening the file. Close removes the POSIX name or requests deletion on final Windows close.
struct SC_FILE_EXPORT TemporaryFile
{
    TemporaryFile()                                = default;
    TemporaryFile(const TemporaryFile&)            = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;
    ~TemporaryFile() { (void)close(); }

    ResultFile create(StringSpan directory);
    ResultFile close();

    StringSpan      path() const { return name.view(); }
    FileDescriptor& descriptor() { return file; }

  private:
    StringPath     name;
    FileDescriptor file;
};

/// @brief Owns a shared read/write view of a nonempty file. The descriptor may close after map.
/// @details Callers must synchronize access and keep the file size fixed while any view exists.
struct SC_FILE_EXPORT FileMapping
{
    FileMapping()                              = default;
    FileMapping(const FileMapping&)            = delete;
    FileMapping& operator=(const FileMapping&) = delete;
    ~FileMapping() { (void)unmap(); }

    ResultFile map(const FileDescriptor& file);
    ResultFile unmap();

    bool isMapped() const { return not mapped.empty(); }
    /// @brief Borrowed bytes valid until unmap or destruction.
    Span<char> bytes() const { return mapped; }

  private:
    Span<char> mapped;
};

struct SC_FILE_EXPORT PipeOptions
{
    bool readInheritable  = false; ///< Set to true to make the read side of the pipe visible to child processes
    bool writeInheritable = false; ///< Set to true to make the write side of the pipe visible to child processes
    bool blocking         = true;  ///< Set to false if pipe will be used for Async I/O (see @ref library_async)
};

/// @brief Read / Write pipe (Process stdin/stdout and IPC communication)
struct SC_FILE_EXPORT PipeDescriptor
{
    FileDescriptor readPipe;  ///< The read side of the pipe
    FileDescriptor writePipe; ///< The write side of the pipe

    /// @brief Creates a Pipe. File descriptors are created as blocking and non-inheritable
    /// @return Valid Result if pipe creation succeeded
    ResultFile createPipe(PipeOptions options = {});

    /// @brief Closes the pipe
    /// @return Valid Result if pipe destruction succeeded
    ResultFile close();
};

struct SC_FILE_EXPORT NamedPipeNameOptions
{
    StringSpan posixDirectory = "/tmp"; ///< Posix only. Must be an absolute directory path.
};

/// @brief Utility for building platform-native named pipe endpoint names from logical names.
struct SC_FILE_EXPORT NamedPipeName
{
    /// @brief Builds a platform-native named pipe endpoint path.
    /// @param logicalName A logical pipe name token (must not contain `/` or `\`).
    /// @param outName Destination receiving native endpoint path.
    /// @param options Optional path generation options.
    /// @return Valid Result on success.
    static ResultFile build(StringSpan logicalName, StringPath& outName, NamedPipeNameOptions options = {});
};

struct SC_FILE_EXPORT NamedPipeServerOptions
{
    PipeOptions connectionOptions     = {}; ///< Accepted connection options (blocking + inheritability)
    uint32_t    maxPendingConnections = 16; ///< Max number of pending connections to queue

    struct Posix
    {
        bool removeEndpointOnClose      = true;  ///< Remove the named pipe endpoint when the server is closed
        bool removeEndpointBeforeCreate = false; ///< Remove the named pipe endpoint before creating a new one
    } posix;
};

struct SC_FILE_EXPORT NamedPipeClientOptions
{
    PipeOptions connectionOptions = {}; ///< Connection options (blocking + inheritability)
    struct Windows
    {
        uint32_t connectTimeoutMilliseconds = 0xffffffff; ///< Client connection timeout in ms. (default: no timeout)
    } windows;
};

/// @brief Named pipe server endpoint. Use create + accept to obtain connected PipeDescriptor pairs.
/// @note See @ref SC::NamedPipeClient for client-side connection.
/// @note Example:
/// \snippet Tests/Libraries/File/FileTest.cpp NamedPipeServerSnippet
struct SC_FILE_EXPORT NamedPipeServer
{
    /// @brief Creates a named pipe server endpoint.
    /// @param name Platform-native absolute endpoint name.
    ///             Use filesystem absolute paths on POSIX and `\\.\pipe\...` or `\\?\pipe\...` on Windows.
    ///             See SC::NamedPipeName::build for a cross-platform helper.
    /// @param options Server creation options.
    /// @return Valid Result if create succeeds.
    ResultFile create(StringSpan name, NamedPipeServerOptions options = {});
    /// @brief Accept one client connection and return it as a connected PipeDescriptor.
    /// @param[out] outConnection Connected read/write pipe handles.
    /// @return Valid Result on success.
    ResultFile accept(PipeDescriptor& outConnection);
    /// @brief Closes the listening endpoint.
    /// @note Safe to call multiple times.
    /// @return Valid Result on success.
    ResultFile close();

  private:
    NamedPipeServerOptions options;
    StringPath             name;
#if SC_PLATFORM_WINDOWS
    FileDescriptor pendingConnection;
    bool           firstInstance = true;
#else
    FileDescriptor listeningSocket;
#endif
    bool created = false;
};

/// @brief Named pipe client endpoint creator.
struct SC_FILE_EXPORT NamedPipeClient
{
    /// @brief Connects to an existing named pipe server endpoint.
    /// @param name Platform-native absolute endpoint name.
    ///             Use filesystem absolute paths on POSIX and `\\.\pipe\...` or `\\?\pipe\...` on Windows.
    ///             See SC::NamedPipeName::build for a cross-platform helper.
    /// @param[out] outConnection Connected read/write pipe handles.
    /// @param options Client connection options.
    /// @return Valid Result on success.
    static ResultFile connect(StringSpan name, PipeDescriptor& outConnection, NamedPipeClientOptions options = {});
};
//! @}
} // namespace SC
