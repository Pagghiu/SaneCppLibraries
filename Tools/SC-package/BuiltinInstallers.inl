// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

static Result findFirstSubdirectory(StringView directory, String& output)
{
    FileSystemIterator::FolderState entries[1];
    FileSystemIterator              iterator;
    SC_TRY(iterator.init(directory, entries));
    while (iterator.enumerateNext())
    {
        const FileSystemIterator::Entry entry = iterator.get();
        if (entry.isDirectory())
        {
            SC_TRY(output.assign(entry.name));
            return Result(true);
        }
    }
    SC_TRY(iterator.checkErrors());
    return Result::Error(PackageResultCategory, PackageError::PackageDirectoryMissing);
}

static Result tryFindFirstSubdirectory(StringView directory, String& output, bool& found)
{
    found = false;

    FileSystem fs;
    SC_TRY(fs.init("."));
    if (not fs.existsAndIsDirectory(directory))
    {
        return Result(true);
    }

    SC_TRY(findFirstSubdirectory(directory, output));
    found = true;
    return Result(true);
}

static Result resolveMSVCVersions(StringView packageRoot, String& msvcVersion, String& sdkVersion)
{
    String msvcDirectory       = StringEncoding::Utf8;
    String sdkBinDirectory     = StringEncoding::Utf8;
    String sdkIncludeDirectory = StringEncoding::Utf8;
    String sdkLibDirectory     = StringEncoding::Utf8;
    SC_TRY(Path::join(msvcDirectory, {packageRoot, "VC", "Tools", "MSVC"}));
    SC_TRY(Path::join(sdkBinDirectory, {packageRoot, "Windows Kits", "10", "bin"}));
    SC_TRY(Path::join(sdkIncludeDirectory, {packageRoot, "Windows Kits", "10", "Include"}));
    SC_TRY(Path::join(sdkLibDirectory, {packageRoot, "Windows Kits", "10", "Lib"}));
    SC_TRY(findFirstSubdirectory(msvcDirectory.view(), msvcVersion));

    bool hasSDKVersion = false;
    SC_TRY(tryFindFirstSubdirectory(sdkBinDirectory.view(), sdkVersion, hasSDKVersion));
    if (not hasSDKVersion)
    {
        SC_TRY(tryFindFirstSubdirectory(sdkIncludeDirectory.view(), sdkVersion, hasSDKVersion));
    }
    if (not hasSDKVersion)
    {
        SC_TRY(tryFindFirstSubdirectory(sdkLibDirectory.view(), sdkVersion, hasSDKVersion));
    }
    if (not hasSDKVersion)
        return Result::Error(PackageResultCategory, PackageError::VersionDirectoryMissing);
    return Result(true);
}

static StringView portableMSVCCacheLeafName()
{
    return HostPlatform == Platform::Apple   ? StringView::fromNullTerminated("portable-macos", StringEncoding::Ascii)
           : HostPlatform == Platform::Linux ? StringView::fromNullTerminated("portable-linux", StringEncoding::Ascii)
                                             : StringView::fromNullTerminated("portable-host", StringEncoding::Ascii);
}

static StringView hostPlatformName()
{
    return HostPlatform == Platform::Apple        ? StringView::fromNullTerminated("apple", StringEncoding::Ascii)
           : HostPlatform == Platform::Linux      ? StringView::fromNullTerminated("linux", StringEncoding::Ascii)
           : HostPlatform == Platform::NetBSD     ? StringView::fromNullTerminated("netbsd", StringEncoding::Ascii)
           : HostPlatform == Platform::FreeBSD    ? StringView::fromNullTerminated("freebsd", StringEncoding::Ascii)
           : HostPlatform == Platform::OpenBSD    ? StringView::fromNullTerminated("openbsd", StringEncoding::Ascii)
           : HostPlatform == Platform::Windows    ? StringView::fromNullTerminated("windows", StringEncoding::Ascii)
           : HostPlatform == Platform::Emscripten ? StringView::fromNullTerminated("emscripten", StringEncoding::Ascii)
                                                  : StringView::fromNullTerminated("unknown", StringEncoding::Ascii);
}

static StringView hostInstructionSetName()
{
    return HostInstructionSet == InstructionSet::ARM64 ? StringView::fromNullTerminated("arm64", StringEncoding::Ascii)
           : HostInstructionSet == InstructionSet::Intel64
               ? StringView::fromNullTerminated("x86_64", StringEncoding::Ascii)
               : StringView::fromNullTerminated("x86", StringEncoding::Ascii);
}

static Result resolveHostCommandPath(StringView executable, String& output)
{
    if (StringView(executable).containsString("/") or StringView(executable).containsString("\\"))
    {
        SC_TRY(output.assign(executable));
        return Result(true);
    }

    Process process;
    String  commandPath = StringEncoding::Utf8;
    switch (HostPlatform)
    {
    case Platform::Windows: SC_TRY(process.exec({"where", executable}, commandPath)); break;
    case Platform::Apple:
    case Platform::NetBSD:
    case Platform::OpenBSD:
    case Platform::FreeBSD:
    case Platform::Linux: SC_TRY(process.exec({"which", executable}, commandPath)); break;
    case Platform::Emscripten: return Result::Error(PackageResultCategory, PackageError::HostCommandUnavailable);
    }
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::HostCommandUnavailable);
    StringView resolvedCommand = StringView(commandPath.view()).trimWhiteSpaces();
#if SC_PLATFORM_WINDOWS
    StringViewTokenizer tokenizer(resolvedCommand);
    if (not tokenizer.tokenizeNext({'\n'}))
        return Result::Error(PackageResultCategory, PackageError::HostCommandUnavailable);
    resolvedCommand = tokenizer.component.trimWhiteSpaces();
#endif
    SC_TRY(output.assign(resolvedCommand));
    return Result(true);
}

static bool probeCommandVersion(StringView executable)
{
    Process process;
    String  version = StringEncoding::Utf8;
    return process.exec({executable, "--version"}, version) and process.getExitStatus() == 0;
}

static bool resolveRunnableHostCommand(StringView executable, String& output)
{
    if (not resolveHostCommandPath(executable, output))
    {
        return false;
    }
    return probeCommandVersion(output.view());
}

static bool isArm64HostInstructionSet() { return HostInstructionSet == InstructionSet::ARM64; }
static bool supportsAutomaticLinuxSysrootInstall()
{
    return HostPlatform == Platform::Apple or HostPlatform == Platform::Linux or HostPlatform == Platform::Windows;
}

static Result writeLinuxWineWrapper(StringView packagesCacheDirectory, StringView wrapperName, StringView firstStage,
                                    StringView secondStage, String& output)
{
    FileSystem fs;
    SC_TRY(fs.init("."));

    String wrapperDirectory = StringEncoding::Utf8;
    SC_TRY(Path::join(wrapperDirectory, {packagesCacheDirectory, "msvc"}));
    SC_TRY(fs.makeDirectoryRecursive(wrapperDirectory.view()));

    SC_TRY(Path::join(output, {wrapperDirectory.view(), wrapperName}));

    String scriptContents = StringEncoding::Utf8;
    auto   builder        = StringBuilder::create(scriptContents);
    SC_TRY(builder.append("#!/bin/sh\n"));
    SC_TRY(builder.append("exec \"{}\" \"{}\" \"$@\"\n", firstStage, secondStage));
    builder.finalize();

    SC_TRY(fs.writeString(output.view(), scriptContents.view()));
    SC_TRY(fs.chmod(output.view(), 0755u));
    return Result(true);
}

static Result extractDebArchive(StringView sourceFile, StringView destinationDirectory)
{
    FileSystem fs;
    SC_TRY(fs.init("."));

    String extractDirectory = format("{}-deb-extract", destinationDirectory);
    if (fs.existsAndIsDirectory(extractDirectory.view()))
    {
        SC_TRY(fs.removeDirectoriesRecursive(extractDirectory.view()));
    }
    SC_TRY(fs.makeDirectoryRecursive(extractDirectory.view()));

#if SC_PLATFORM_WINDOWS
    Process process;
    SC_TRY(process.exec({"tar", "-xf", sourceFile, "-C", extractDirectory.view()}));
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::ArchiveContainerExtractionFailed);
#else
    Process process;
    SC_TRY(process.setWorkingDirectory(extractDirectory.view()));
    SC_TRY(process.exec({"ar", "-x", sourceFile}));
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::ArchiveContainerExtractionFailed);
#endif

    String archivePath   = StringEncoding::Utf8;
    auto   expandArchive = [&](StringView archiveName, bool& expanded) -> Result
    {
        expanded = false;
        SC_TRY(Path::join(archivePath, {extractDirectory.view(), archiveName}));
        if (not fs.existsAndIsFile(archivePath.view()))
        {
            return Result(true);
        }

        Process tarProcess;
        SC_TRY(tarProcess.exec({"tar", "-xf", archivePath.view(), "-C", destinationDirectory}));
        if (tarProcess.getExitStatus() != 0)
            return Result::Error(PackageResultCategory, PackageError::ArchivePayloadExtractionFailed);
        expanded = true;
        return Result(true);
    };

    bool expanded = false;
    SC_TRY(expandArchive("data.tar.xz", expanded));
    if (not expanded)
    {
        SC_TRY(expandArchive("data.tar.zst", expanded));
    }
    if (not expanded)
    {
        SC_TRY(expandArchive("data.tar.gz", expanded));
    }
    if (not expanded)
    {
        SC_TRY(expandArchive("data.tar", expanded));
    }
    if (not expanded)
        return Result::Error(PackageResultCategory, PackageError::ArchivePayloadUnsupported);
    SC_TRY(fs.removeDirectoriesRecursive(extractDirectory.view()));
    return Result(true);
}

static Result extractApkArchive(StringView sourceFile, StringView destinationDirectory)
{
    Process process;
    SC_TRY(process.exec({"tar", "-xzf", sourceFile, "-C", destinationDirectory}));
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::ArchiveExtractionFailed);
    return Result(true);
}

static Result downloadTextFile(StringView url, StringView destinationFile)
{
    Process process;
    String  stdErr = StringEncoding::Utf8;
    SC_TRY(process.exec({"curl", "-L", "-o", destinationFile, url}, {}, {}, stdErr));
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::MetadataDownloadFailed);
    return Result(true);
}

static Result decompressGzipTextFile(StringView compressedPath, StringView destinationFile)
{
#if SC_PLATFORM_WINDOWS
    Process process;
    String  stdErr = StringEncoding::Utf8;
    SC_TRY(process.setEnvironment("SC_GZIP_SOURCE", compressedPath));
    SC_TRY(process.setEnvironment("SC_GZIP_DEST", destinationFile));
    static constexpr StringView script =
        "$src=$env:SC_GZIP_SOURCE; "
        "$dst=$env:SC_GZIP_DEST; "
        "$input=[System.IO.File]::OpenRead($src); "
        "try { "
        "  $gzip=[System.IO.Compression.GzipStream]::new($input,[System.IO.Compression.CompressionMode]::Decompress); "
        "  try { "
        "    $output=[System.IO.File]::Create($dst); "
        "    try { $gzip.CopyTo($output) } finally { $output.Dispose() } "
        "  } finally { $gzip.Dispose() } "
        "} finally { $input.Dispose() }";
    SC_TRY(process.exec({"powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", script}, {}, {},
                        stdErr));
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::MetadataDecompressionFailed);
    return Result(true);
#else
    Process process;
    String  output = StringEncoding::Utf8;
    SC_TRY(process.exec({"gzip", "-dc", compressedPath}, output));
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::MetadataDecompressionFailed);

    FileSystem fs;
    SC_TRY(fs.init("."));
    SC_TRY(fs.writeString(destinationFile, output.view()));
    return Result(true);
#endif
}

static Result downloadGzipTextFile(StringView url, StringView destinationFile)
{
    String compressedPath = format("{}.gz", destinationFile);
    SC_TRY(downloadTextFile(url, compressedPath.view()));
    return decompressGzipTextFile(compressedPath.view(), destinationFile);
}

#if SC_PLATFORM_LINUX
static bool isLexicographicallyAfter(StringView candidate, StringView current)
{
    const size_t minSize =
        candidate.sizeInBytes() < current.sizeInBytes() ? candidate.sizeInBytes() : current.sizeInBytes();
    for (size_t idx = 0; idx < minSize; ++idx)
    {
        const auto lhs = candidate.bytesWithoutTerminator()[idx];
        const auto rhs = current.bytesWithoutTerminator()[idx];
        if (lhs == rhs)
        {
            continue;
        }
        return lhs > rhs;
    }
    return candidate.sizeInBytes() > current.sizeInBytes();
}
#endif

static Result extractPackageIndexField(StringView stanza, StringView fieldName, String& output)
{
    size_t searchIndex = 0;
    while (searchIndex < stanza.sizeInBytes())
    {
        size_t lineEnd = searchIndex;
        while (lineEnd < stanza.sizeInBytes() and stanza.bytesWithoutTerminator()[lineEnd] != '\n')
        {
            lineEnd++;
        }
        const StringView line = {
            {stanza.bytesWithoutTerminator() + searchIndex, lineEnd - searchIndex}, false, StringEncoding::Ascii};
        if (line.startsWith(fieldName))
        {
            SC_TRY(output.assign(line.sliceStart(fieldName.sizeInBytes()).trimWhiteSpaces()));
            return Result(true);
        }
        searchIndex = lineEnd + 1;
    }
    return Result::Error(PackageResultCategory, PackageError::PackageIndexFieldMissing);
}

struct UbuntuPackageMetadata
{
    String version  = StringEncoding::Utf8;
    String filename = StringEncoding::Utf8;
    String sha256   = StringEncoding::Utf8;
};

static Result resolveUbuntuPackageMetadata(StringView packageIndex, StringView packageName,
                                           UbuntuPackageMetadata& metadata)
{
    const StringView indexView = packageIndex;
    size_t           stanzaPos = 0;
    while (stanzaPos < indexView.sizeInBytes())
    {
        size_t stanzaEnd = stanzaPos;
        while (stanzaEnd + 1 < indexView.sizeInBytes())
        {
            if (indexView.bytesWithoutTerminator()[stanzaEnd] == '\n' and
                indexView.bytesWithoutTerminator()[stanzaEnd + 1] == '\n')
            {
                break;
            }
            stanzaEnd++;
        }

        const StringView stanza = {
            {indexView.bytesWithoutTerminator() + stanzaPos, stanzaEnd - stanzaPos}, false, StringEncoding::Ascii};
        String stanzaPackageName = StringEncoding::Utf8;
        if (extractPackageIndexField(stanza, "Package:", stanzaPackageName) and stanzaPackageName.view() == packageName)
        {
            SC_TRY(extractPackageIndexField(stanza, "Version:", metadata.version));
            SC_TRY(extractPackageIndexField(stanza, "Filename:", metadata.filename));
            SC_TRY(extractPackageIndexField(stanza, "SHA256:", metadata.sha256));
            return Result(true);
        }
        stanzaPos = stanzaEnd + 2;
    }
    return Result::Error(PackageResultCategory, PackageError::PackageMetadataNotFound);
}

struct AlpinePackageMetadata
{
    String version = StringEncoding::Utf8;
};

static Result resolveAlpinePackageMetadata(StringView packageIndex, StringView packageName,
                                           AlpinePackageMetadata& metadata)
{
    const StringView indexView = packageIndex;
    size_t           recordPos = 0;
    while (recordPos < indexView.sizeInBytes())
    {
        size_t recordEnd = recordPos;
        while (recordEnd + 1 < indexView.sizeInBytes())
        {
            if (indexView.bytesWithoutTerminator()[recordEnd] == '\n' and
                indexView.bytesWithoutTerminator()[recordEnd + 1] == '\n')
            {
                break;
            }
            recordEnd++;
        }

        const StringView record = {
            {indexView.bytesWithoutTerminator() + recordPos, recordEnd - recordPos}, false, StringEncoding::Ascii};
        StringView currentPackageName;
        StringView currentVersion;

        size_t lineStart = 0;
        while (lineStart < record.sizeInBytes())
        {
            size_t lineEnd = lineStart;
            while (lineEnd < record.sizeInBytes() and record.bytesWithoutTerminator()[lineEnd] != '\n')
            {
                lineEnd++;
            }
            const StringView line = StringView({record.bytesWithoutTerminator() + lineStart, lineEnd - lineStart},
                                               false, StringEncoding::Ascii)
                                        .trimWhiteSpaces();
            if (line.startsWith("P:"))
            {
                currentPackageName = line.sliceStart(2);
            }
            else if (line.startsWith("V:"))
            {
                currentVersion = line.sliceStart(2);
            }
            lineStart = lineEnd + 1;
        }

        if (currentPackageName == packageName)
        {
            SC_TRY(metadata.version.assign(currentVersion));
            return Result(true);
        }

        recordPos = recordEnd + 2;
    }
    return Result::Error(PackageResultCategory, PackageError::PackageMetadataNotFound);
}

#if SC_PLATFORM_LINUX
struct LinuxBox64PackageMetadata
{
    String version = StringEncoding::Utf8;
    String url     = StringEncoding::Utf8;
    String sha256  = StringEncoding::Utf8;
};

static Result resolveLinuxBox64PackageMetadata(StringView downloadsDirectory, LinuxBox64PackageMetadata& metadata)
{
    static constexpr StringView packageIndexURL =
        "https://raw.githubusercontent.com/Pi-Apps-Coders/box64-debs/master/debian/Packages";
    static constexpr StringView packageBaseURL =
        "https://raw.githubusercontent.com/Pi-Apps-Coders/box64-debs/master/debian";

    FileSystem fs;
    SC_TRY(fs.init("."));

    String packageIndexPath = StringEncoding::Utf8;
    SC_TRY(Path::join(packageIndexPath, {downloadsDirectory, "box64-packages-index.txt"}));
    SC_TRY(downloadTextFile(packageIndexURL, packageIndexPath.view()));

    String packageIndex = StringEncoding::Utf8;
    SC_TRY(fs.read(packageIndexPath.view(), packageIndex));

    const StringView indexView = packageIndex.view();
    size_t           stanzaPos = 0;
    while (stanzaPos < indexView.sizeInBytes())
    {
        size_t stanzaEnd = stanzaPos;
        while (stanzaEnd + 1 < indexView.sizeInBytes())
        {
            if (indexView.bytesWithoutTerminator()[stanzaEnd] == '\n' and
                indexView.bytesWithoutTerminator()[stanzaEnd + 1] == '\n')
            {
                break;
            }
            stanzaEnd++;
        }

        const StringView stanza      = indexView.sliceStartLength(stanzaPos, stanzaEnd - stanzaPos);
        String           packageName = StringEncoding::Utf8;
        if (extractPackageIndexField(stanza, "Package:", packageName) and packageName.view() == "box64-generic-arm")
        {
            String version  = StringEncoding::Utf8;
            String filename = StringEncoding::Utf8;
            String sha256   = StringEncoding::Utf8;
            SC_TRY(extractPackageIndexField(stanza, "Version:", version));
            SC_TRY(extractPackageIndexField(stanza, "Filename:", filename));
            SC_TRY(extractPackageIndexField(stanza, "SHA256:", sha256));

            if (metadata.version.isEmpty() or isLexicographicallyAfter(version.view(), metadata.version.view()))
            {
                String           normalizedFilename = StringEncoding::Utf8;
                const StringView filenameView       = filename.view();
                if (filenameView.startsWith("./"))
                {
                    SC_TRY(normalizedFilename.assign(filenameView.sliceStartLength(2, filenameView.sizeInBytes() - 2)));
                }
                else
                {
                    SC_TRY(normalizedFilename.assign(filenameView));
                }

                SC_TRY(metadata.version.assign(version.view()));
                SC_TRY(metadata.sha256.assign(sha256.view()));
                SC_TRY(Path::join(metadata.url, {packageBaseURL, normalizedFilename.view()}));
            }
        }

        stanzaPos = stanzaEnd + 2;
    }

    if (metadata.url.view().isEmpty())
        return Result::Error(PackageResultCategory, PackageError::PackageMetadataNotFound);
    if (metadata.sha256.view().isEmpty())
        return Result::Error(PackageResultCategory, PackageError::PackageMetadataHashMissing);
    return Result(true);
}

static Result writeLinuxBox64WineScript(StringView packageRoot, StringView executableName, StringView wineCommand)
{
    FileSystem fs;
    SC_TRY(fs.init("."));

    String binDirectory = StringEncoding::Utf8;
    SC_TRY(Path::join(binDirectory, {packageRoot, "bin"}));
    SC_TRY(fs.makeDirectoryRecursive(binDirectory.view()));

    String scriptPath = StringEncoding::Utf8;
    SC_TRY(Path::join(scriptPath, {binDirectory.view(), executableName}));

    String scriptContents = StringEncoding::Utf8;
    auto   builder        = StringBuilder::create(scriptContents);
    SC_TRY(builder.append("#!/bin/sh\n"));
    SC_TRY(builder.append("case \"$0\" in\n"));
    SC_TRY(builder.append("  */*) SCRIPT_DIR=${0%/*} ;;\n"));
    SC_TRY(builder.append("  *) SCRIPT_DIR=. ;;\n"));
    SC_TRY(builder.append("esac\n"));
    SC_TRY(builder.append("SCRIPT_DIR=$(CDPATH= cd -- \"$SCRIPT_DIR\" && pwd)\n"));
    SC_TRY(builder.append("RUNNER_ROOT=$(CDPATH= cd -- \"$SCRIPT_DIR/..\" && pwd)\n"));
    SC_TRY(builder.append("BOX64_BIN=\"$RUNNER_ROOT/box64/usr/bin/box64\"\n"));
    SC_TRY(builder.append("if [ ! -x \"$BOX64_BIN\" ]; then\n"));
    SC_TRY(builder.append("  BOX64_BIN=\"$RUNNER_ROOT/box64/usr/local/bin/box64\"\n"));
    SC_TRY(builder.append("fi\n"));
    SC_TRY(builder.append("WINE_BIN=\"$RUNNER_ROOT/wine/opt/wine-stable/bin/{}\"\n", wineCommand));
    SC_TRY(builder.append("LIB_PATH=\"$RUNNER_ROOT/amd64-libs/usr/lib/x86_64-linux-gnu\"\n"));
    SC_TRY(builder.append("export BOX64_NOBANNER=1\n"));
    SC_TRY(builder.append("if [ -n \"$BOX64_LD_LIBRARY_PATH\" ]; then\n"));
    SC_TRY(builder.append("  export BOX64_LD_LIBRARY_PATH=\"$LIB_PATH:$BOX64_LD_LIBRARY_PATH\"\n"));
    SC_TRY(builder.append("else\n"));
    SC_TRY(builder.append("  export BOX64_LD_LIBRARY_PATH=\"$LIB_PATH\"\n"));
    SC_TRY(builder.append("fi\n"));
    SC_TRY(builder.append("exec \"$BOX64_BIN\" \"$WINE_BIN\" \"$@\"\n"));
    builder.finalize();

    SC_TRY(fs.writeString(scriptPath.view(), scriptContents.view()));
    SC_TRY(fs.chmod(scriptPath.view(), 0755u));
    return Result(true);
}

static Result writeLinuxNativeWineScript(StringView packageRoot, StringView executableName)
{
    FileSystem fs;
    SC_TRY(fs.init("."));

    String binDirectory = StringEncoding::Utf8;
    SC_TRY(Path::join(binDirectory, {packageRoot, "bin"}));
    SC_TRY(fs.makeDirectoryRecursive(binDirectory.view()));

    String scriptPath = StringEncoding::Utf8;
    SC_TRY(Path::join(scriptPath, {binDirectory.view(), executableName}));

    String scriptContents = StringEncoding::Utf8;
    auto   builder        = StringBuilder::create(scriptContents);
    SC_TRY(builder.append("#!/bin/sh\n"));
    SC_TRY(builder.append("case \"$0\" in\n"));
    SC_TRY(builder.append("  */*) SCRIPT_DIR=${0%/*} ;;\n"));
    SC_TRY(builder.append("  *) SCRIPT_DIR=. ;;\n"));
    SC_TRY(builder.append("esac\n"));
    SC_TRY(builder.append("SCRIPT_DIR=$(CDPATH= cd -- \"$SCRIPT_DIR\" && pwd)\n"));
    SC_TRY(builder.append("RUNNER_ROOT=$(CDPATH= cd -- \"$SCRIPT_DIR/..\" && pwd)\n"));
    SC_TRY(builder.append("WINE_ROOT=\"$RUNNER_ROOT/root\"\n"));
    SC_TRY(builder.append("WINE_BIN=\"$WINE_ROOT/usr/lib/wine/wine64\"\n"));
    SC_TRY(builder.append("WINE_LIB_ROOT=\"$WINE_ROOT/usr/lib/aarch64-linux-gnu\"\n"));
    SC_TRY(builder.append("export LD_LIBRARY_PATH=\"$WINE_LIB_ROOT${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}\"\n"));
    SC_TRY(builder.append("export PATH=\"$WINE_ROOT/usr/lib/wine:$WINE_ROOT/usr/bin${PATH:+:$PATH}\"\n"));
    SC_TRY(builder.append("export WINEDLLPATH=\"$WINE_LIB_ROOT/wine\"\n"));
    SC_TRY(builder.append("exec \"$WINE_BIN\" \"$@\"\n"));
    builder.finalize();

    SC_TRY(fs.writeString(scriptPath.view(), scriptContents.view()));
    SC_TRY(fs.chmod(scriptPath.view(), 0755u));
    return Result(true);
}

static Result patchLinuxNativeWineserverScript(StringView packageRoot)
{
    FileSystem fs;
    SC_TRY(fs.init("."));

    String wineserverPath = StringEncoding::Utf8;
    SC_TRY(Path::join(wineserverPath, {packageRoot, "root", "usr", "lib", "wine", "wineserver"}));
    if (not fs.existsAndIsFile(wineserverPath.view()))
        return Result::Error(PackageResultCategory, PackageError::PackageLayoutIncomplete);

    String scriptContents = StringEncoding::Utf8;
    auto   builder        = StringBuilder::create(scriptContents);
    SC_TRY(builder.append("#!/bin/sh -e\n"));
    SC_TRY(builder.append("case \"$0\" in\n"));
    SC_TRY(builder.append("  */*) SCRIPT_DIR=${0%/*} ;;\n"));
    SC_TRY(builder.append("  *) SCRIPT_DIR=. ;;\n"));
    SC_TRY(builder.append("esac\n"));
    SC_TRY(builder.append("SCRIPT_DIR=$(CDPATH= cd -- \"$SCRIPT_DIR\" && pwd)\n"));
    SC_TRY(builder.append("exec \"$SCRIPT_DIR/wineserver64\" -p0 \"$@\"\n"));
    builder.finalize();

    SC_TRY(fs.writeString(wineserverPath.view(), scriptContents.view()));
    SC_TRY(fs.chmod(wineserverPath.view(), 0755u));
    return Result(true);
}

static Result ensureLinuxNativeWineLoaderAlias(StringView packageRoot, StringView aliasName)
{
    FileSystem fs;
    SC_TRY(fs.init("."));

    String aliasesRoot = StringEncoding::Utf8;
    String targetRoot  = StringEncoding::Utf8;
    String aliasPath   = StringEncoding::Utf8;
    SC_TRY(Path::join(aliasesRoot, {packageRoot, "lib", "wine"}));
    SC_TRY(Path::join(targetRoot, {packageRoot, "root", "usr", "lib", "aarch64-linux-gnu", "wine"}));
    SC_TRY(Path::join(aliasPath, {aliasesRoot.view(), aliasName}));
    SC_TRY(fs.makeDirectoryRecursive(aliasesRoot.view()));
    SC_TRY(fs.removeLinkIfExists(aliasPath.view()));
    if (fs.existsAndIsDirectory(aliasPath.view()))
    {
        SC_TRY(fs.removeDirectoriesRecursive(aliasPath.view()));
    }
    if (not createLink(targetRoot.view(), aliasPath.view()))
    {
        SC_TRY(fs.makeDirectoryRecursive(aliasPath.view()));
    }
    return Result(true);
}

static Result repairLinuxNativeWineRunnerLayout(StringView packageRoot)
{
    SC_TRY(writeLinuxNativeWineScript(packageRoot, "wine"));
    SC_TRY(patchLinuxNativeWineserverScript(packageRoot));
    SC_TRY(ensureLinuxNativeWineLoaderAlias(packageRoot, "arm64-windows"));
    SC_TRY(ensureLinuxNativeWineLoaderAlias(packageRoot, "aarch64-windows"));
    return Result(true);
}
#endif

static Result resolveLinuxWineExecutable(StringView packagesCacheDirectory, StringView packagesInstallDirectory,
                                         String& output)
{
    String wine64Path = StringEncoding::Utf8;
    String winePath   = StringEncoding::Utf8;
    String box64Path  = StringEncoding::Utf8;

    const bool hasWine64 = resolveRunnableHostCommand("wine64", wine64Path);
    const bool hasWine   = resolveRunnableHostCommand("wine", winePath);
    const bool hasBox64  = resolveRunnableHostCommand("box64", box64Path);

    if (isArm64HostInstructionSet() and hasBox64)
    {
        if (hasWine64)
        {
            return writeLinuxWineWrapper(packagesCacheDirectory, "box64-wine64-wrapper.sh", box64Path.view(),
                                         wine64Path.view(), output);
        }
        if (hasWine)
        {
            return writeLinuxWineWrapper(packagesCacheDirectory, "box64-wine-wrapper.sh", box64Path.view(),
                                         winePath.view(), output);
        }
    }

    if (hasWine64)
    {
        SC_TRY(output.assign(wine64Path.view()));
        return Result(true);
    }
    if (hasWine)
    {
        SC_TRY(output.assign(winePath.view()));
        return Result(true);
    }

    if (isArm64HostInstructionSet())
    {
        Package winePackage;
        if (installLinuxWineRunner(packagesCacheDirectory, packagesInstallDirectory, winePackage))
        {
            SC_TRY(Path::join(output, {winePackage.installDirectoryLink.view(), "bin", "wine"}));
            return Result(true);
        }
        return Result::Error(PackageResultCategory, PackageError::RunnerUnavailable);
    }
    return Result::Error(PackageResultCategory, PackageError::RunnerUnavailable);
}

static Result readEnvironmentVariable(StringView name, String& value, bool& found)
{
    found = false;
#if SC_PLATFORM_WINDOWS
    if (not name.isNullTerminated())
    {
        return Result::Error(PackageResultCategory, PackageError::EnvironmentVariableNameNotTerminated);
    }

    char*   variableValue = nullptr;
    size_t  variableSize  = 0;
    errno_t result        = _dupenv_s(&variableValue, &variableSize, name.bytesWithoutTerminator());
    if (result != 0 or variableValue == nullptr or variableSize == 0)
    {
        free(variableValue);
        return Result(true);
    }

    found = true;
    SC_TRY(value.assign(StringView::fromNullTerminated(variableValue, StringEncoding::Native)));
    free(variableValue);
    return Result(true);
#else
    if (not name.isNullTerminated())
    {
        return Result::Error(PackageResultCategory, PackageError::EnvironmentVariableNameNotTerminated);
    }

    if (const char* variableValue = ::getenv(name.bytesWithoutTerminator()))
    {
        found = true;
        SC_TRY(value.assign(StringView::fromNullTerminated(variableValue, StringEncoding::Native)));
    }
    return Result(true);
#endif
}

static Result readMSVCPackageMetadataWine(StringView packageRoot, String& wineExecutable, bool& found)
{
    found = false;

    FileSystem fs;
    SC_TRY(fs.init("."));

    String metadataPath = StringEncoding::Utf8;
    SC_TRY(Path::join(metadataPath, {packageRoot, "sc-msvc-package.json"}));
    if (not fs.existsAndIsFile(metadataPath.view()))
    {
        return Result(true);
    }

    String metadata = StringEncoding::Utf8;
    SC_TRY(fs.read(metadataPath.view(), metadata));

    StringView remainder;
    if (not StringView(metadata.view()).splitAfter("\"wine\":", remainder))
    {
        return Result(true);
    }

    remainder = remainder.trimWhiteSpaces();

    StringView afterQuote;
    if (not remainder.splitAfter("\"", afterQuote))
    {
        return Result(true);
    }

    StringView parsedWine;
    if (not afterQuote.splitBefore("\"", parsedWine))
    {
        return Result(true);
    }

    String resolvedWine = StringEncoding::Utf8;
    SC_TRY(resolveHostCommandPath(parsedWine, resolvedWine));
    SC_TRY(wineExecutable.assign(resolvedWine.view()));
    found = true;
    return Result(true);
}

static Result resolveMSVCWineExecutable(StringView packagesCacheDirectory, StringView packagesInstallDirectory,
                                        StringView overrideWineExecutable, String& wineExecutable)
{
    if (not overrideWineExecutable.isEmpty())
    {
        SC_TRY(resolveHostCommandPath(overrideWineExecutable, wineExecutable));
        return Result(true);
    }

    bool hasOverrideWine = false;
    SC_TRY(readEnvironmentVariable("SC_MSVC_WINE", wineExecutable, hasOverrideWine));
    if (hasOverrideWine)
    {
        String resolvedWine = StringEncoding::Utf8;
        SC_TRY(resolveHostCommandPath(wineExecutable.view(), resolvedWine));
        SC_TRY(wineExecutable.assign(resolvedWine.view()));
        return Result(true);
    }

    String metadataWine         = StringEncoding::Utf8;
    bool   hasMetadataWine      = false;
    String installedPackageRoot = format("{}/msvc_{}", packagesInstallDirectory,
                                         HostPlatform == Platform::Apple   ? "macos"
                                         : HostPlatform == Platform::Linux ? "linux"
                                                                           : "host");
    SC_TRY(readMSVCPackageMetadataWine(installedPackageRoot.view(), metadataWine, hasMetadataWine));
    if (not hasMetadataWine)
    {
        String cachedPackageRoot = format("{}/msvc/{}", packagesCacheDirectory, portableMSVCCacheLeafName());
        SC_TRY(readMSVCPackageMetadataWine(cachedPackageRoot.view(), metadataWine, hasMetadataWine));
        if (not hasMetadataWine)
        {
            String legacyCachedPackageRoot = format("{}/msvc/portable-x64", packagesCacheDirectory);
            SC_TRY(readMSVCPackageMetadataWine(legacyCachedPackageRoot.view(), metadataWine, hasMetadataWine));
        }
    }
    if (hasMetadataWine)
    {
        SC_TRY(wineExecutable.assign(metadataWine.view()));
        return Result(true);
    }

    switch (HostPlatform)
    {
    case Platform::Apple: {
        Package winePackage;
        SC_TRY(installWineStableRunner(packagesCacheDirectory, packagesInstallDirectory, winePackage));
        SC_TRY(StringBuilder::format(wineExecutable, "{}/Wine Stable.app/Contents/Resources/wine/bin/wine",
                                     winePackage.installDirectoryLink));
        return Result(true);
    }
    case Platform::Linux:
        return resolveLinuxWineExecutable(packagesCacheDirectory, packagesInstallDirectory, wineExecutable);
    case Platform::Windows:
    case Platform::NetBSD:
    case Platform::OpenBSD:
    case Platform::FreeBSD:
    case Platform::Emscripten: return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
    }
    Assert::unreachable();
}

static constexpr StringView qemuRunnerCacheLeafName()
{
    switch (HostPlatform)
    {
    case Platform::Apple:
        switch (HostInstructionSet)
        {
        case InstructionSet::ARM64: return "macos-arm64";
        case InstructionSet::Intel64: return "macos-intel64";
        case InstructionSet::Intel32: return StringSpan{};
        }
        break;
    case Platform::Linux:
        switch (HostInstructionSet)
        {
        case InstructionSet::ARM64: return "linux-arm64";
        case InstructionSet::Intel64: return "linux-intel64";
        case InstructionSet::Intel32: return StringSpan{};
        }
        break;
    case Platform::Windows:
        switch (HostInstructionSet)
        {
        case InstructionSet::ARM64: return "windows-arm64";
        case InstructionSet::Intel64: return "windows-intel64";
        case InstructionSet::Intel32: return StringSpan{};
        }
        break;
    case Platform::NetBSD:
    case Platform::OpenBSD:
    case Platform::FreeBSD:
    case Platform::Emscripten: return StringSpan{};
    }
    Assert::unreachable();
}

static constexpr StringView qemuRunnerInstallLeafName()
{
    switch (HostPlatform)
    {
    case Platform::Apple:
        switch (HostInstructionSet)
        {
        case InstructionSet::ARM64: return "macos_arm64";
        case InstructionSet::Intel64: return "macos_intel64";
        case InstructionSet::Intel32: return StringSpan{};
        }
        break;
    case Platform::Linux:
        switch (HostInstructionSet)
        {
        case InstructionSet::ARM64: return "linux_arm64";
        case InstructionSet::Intel64: return "linux_intel64";
        case InstructionSet::Intel32: return StringSpan{};
        }
        break;
    case Platform::Windows:
        switch (HostInstructionSet)
        {
        case InstructionSet::ARM64: return "windows_arm64";
        case InstructionSet::Intel64: return "windows_intel64";
        case InstructionSet::Intel32: return StringSpan{};
        }
        break;
    case Platform::NetBSD:
    case Platform::OpenBSD:
    case Platform::FreeBSD:
    case Platform::Emscripten: return StringSpan{};
    }
    Assert::unreachable();
}

static Result resolveImportedQEMURootFromMetadata(StringView metadataPath, String& root, bool& found)
{
    found = false;

    FileSystem fs;
    SC_TRY(fs.init("."));
    if (not fs.existsAndIsFile(metadataPath))
    {
        return Result(true);
    }

    String metadata = StringEncoding::Utf8;
    SC_TRY(fs.read(metadataPath, metadata));

    StringView          sourcePath;
    StringViewTokenizer lines(metadata.view());
    while (lines.tokenizeNextLine())
    {
        StringView line = lines.component.trimWhiteSpaces();
        if (line.startsWith("SC_PACKAGE_URL=import:"))
        {
            SC_TRY(line.splitAfter("SC_PACKAGE_URL=import:", sourcePath));
            break;
        }
        if (line.startsWith("SC_PACKAGE_URL=/"))
        {
            SC_TRY(line.splitAfter("SC_PACKAGE_URL=", sourcePath));
            break;
        }
#if SC_PLATFORM_WINDOWS
        if (line.startsWith("SC_PACKAGE_URL=") and line.containsString(":\\"_a8))
        {
            SC_TRY(line.splitAfter("SC_PACKAGE_URL=", sourcePath));
            break;
        }
#endif
    }

    if (sourcePath.isEmpty())
    {
        return Result(true);
    }

    SC_TRY(root.assign(sourcePath));
    found = true;
    return Result(true);
}

static Result resolveImportedQEMURootFromPATH(String& root)
{
    static constexpr StringView candidates[] = {"qemu-x86_64", "qemu-x86_64-static", "qemu-aarch64",
                                                "qemu-aarch64-static"};
    for (const StringView candidate : candidates)
    {
        String executablePath = StringEncoding::Utf8;
        if (resolveRunnableHostCommand(candidate, executablePath))
        {
            SC_TRY(root.assign(Path::dirname(executablePath.view(), Path::AsNative)));
            return Result(true);
        }
    }
    return Result::Error(PackageResultCategory, PackageError::RunnerExecutableMissing);
}

static Result qemuRunnerExecutableCandidates(InstructionSet architecture, Span<const StringView>& candidates)
{
#if SC_PLATFORM_WINDOWS
    static constexpr StringView x86_64Candidates[] = {"qemu-x86_64.exe", "qemu-x86_64-static.exe"};
    static constexpr StringView arm64Candidates[]  = {"qemu-aarch64.exe", "qemu-aarch64-static.exe"};
#else
    static constexpr StringView x86_64Candidates[] = {"qemu-x86_64", "qemu-x86_64-static"};
    static constexpr StringView arm64Candidates[]  = {"qemu-aarch64", "qemu-aarch64-static"};
#endif
    switch (architecture)
    {
    case InstructionSet::Intel64:
        candidates = {x86_64Candidates, sizeof(x86_64Candidates) / sizeof(x86_64Candidates[0])};
        return Result(true);
    case InstructionSet::ARM64:
        candidates = {arm64Candidates, sizeof(arm64Candidates) / sizeof(arm64Candidates[0])};
        return Result(true);
    case InstructionSet::Intel32:
        return Result::Error(PackageResultCategory, PackageError::RunnerArchitectureUnsupported);
    }
    Assert::unreachable();
}

Result resolveQEMURunnerExecutable(StringView packageRoot, InstructionSet architecture, String& output)
{
    Span<const StringView> candidates;
    SC_TRY(qemuRunnerExecutableCandidates(architecture, candidates));

    FileSystem fs;
    SC_TRY(fs.init("."));

    for (const StringView candidate : candidates)
    {
        String executable = StringEncoding::Utf8;
        SC_TRY(Path::join(executable, {packageRoot, "bin", candidate}));
        if (fs.existsAndIsFile(executable.view()))
        {
            SC_TRY(output.assign(executable.view()));
            return Result(true);
        }

        SC_TRY(executable.assign({}));
        SC_TRY(Path::join(executable, {packageRoot, candidate}));
        if (fs.existsAndIsFile(executable.view()))
        {
            SC_TRY(output.assign(executable.view()));
            return Result(true);
        }
    }

    switch (architecture)
    {
    case InstructionSet::Intel64:
    case InstructionSet::ARM64: return Result::Error(PackageResultCategory, PackageError::RunnerExecutableMissing);
    case InstructionSet::Intel32:
        return Result::Error(PackageResultCategory, PackageError::RunnerArchitectureUnsupported);
    }
    Assert::unreachable();
}

static Result resolveQEMURunnerExecutableExport(StringView packageRoot, InstructionSet architecture, String& output)
{
    Span<const StringView> candidates;
    SC_TRY(qemuRunnerExecutableCandidates(architecture, candidates));

    FileSystem fs;
    SC_TRY(fs.init("."));

    for (const StringView candidate : candidates)
    {
        String executable = StringEncoding::Utf8;
        SC_TRY(Path::join(executable, {packageRoot, "bin", candidate}));
        if (fs.existsAndIsFile(executable.view()))
        {
            SC_TRY(StringBuilder::format(output, "bin/{}", candidate));
            return Result(true);
        }

        SC_TRY(executable.assign({}));
        SC_TRY(Path::join(executable, {packageRoot, candidate}));
        if (fs.existsAndIsFile(executable.view()))
        {
            SC_TRY(output.assign(candidate));
            return Result(true);
        }
    }

    switch (architecture)
    {
    case InstructionSet::Intel64:
    case InstructionSet::ARM64: return Result::Error(PackageResultCategory, PackageError::RunnerExecutableMissing);
    case InstructionSet::Intel32:
        return Result::Error(PackageResultCategory, PackageError::RunnerArchitectureUnsupported);
    }
    Assert::unreachable();
}

static Result testQEMURunnerExecutable(StringView executable, String* versionLine = nullptr)
{
    Process process;
    String  output = StringEncoding::Utf8;
    SC_TRY(process.exec({executable, "--version"}, output));
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::RunnerProbeFailed);

    StringView          firstLine = StringView(output.view()).trimWhiteSpaces();
    StringViewTokenizer tokenizer(firstLine);
    if (tokenizer.tokenizeNextLine())
    {
        firstLine = tokenizer.component.trimWhiteSpaces();
    }

    if (not firstLine.containsString("qemu") and not firstLine.containsString("QEMU"))
        return Result::Error(PackageResultCategory, PackageError::RunnerIdentityMismatch);
    if (versionLine != nullptr)
    {
        SC_TRY(versionLine->assign(firstLine));
    }
    return Result(true);
}

static Result testQEMUPackageRoot(StringView packageRoot, String* detectedTargets = nullptr)
{
    bool   foundX86_64 = false;
    bool   foundArm64  = false;
    String targets     = StringEncoding::Utf8;
    for (const InstructionSet architecture : {InstructionSet::Intel64, InstructionSet::ARM64})
    {
        String executable = StringEncoding::Utf8;
        if (resolveQEMURunnerExecutable(packageRoot, architecture, executable))
        {
            SC_TRY(testQEMURunnerExecutable(executable.view()));
            if (architecture == InstructionSet::Intel64)
            {
                foundX86_64 = true;
            }
            else
            {
                foundArm64 = true;
            }
            if (detectedTargets != nullptr and not targets.isEmpty())
            {
                SC_TRY(StringBuilder::createForAppendingTo(targets).append(","));
            }
            SC_TRY(StringBuilder::createForAppendingTo(targets).append(
                architecture == InstructionSet::Intel64 ? "x86_64"_a8 : "arm64"_a8));
        }
    }

    if (not foundX86_64 and not foundArm64)
    {
        return Result::Error(PackageResultCategory, PackageError::RunnerSetMissing);
    }
    if (not foundX86_64)
    {
        return Result::Error(PackageResultCategory, PackageError::Intel64RunnerMissing);
    }
    if (not foundArm64)
    {
        return Result::Error(PackageResultCategory, PackageError::Arm64RunnerMissing);
    }
    if (detectedTargets != nullptr)
    {
        SC_TRY(detectedTargets->assign(targets.view()));
    }
    return Result(true);
}

struct ImportPackageInstallOptions
{
    StringView importDirectory;
};

struct MSVCPackageInstallOptions
{
    StringView importDirectory;
    StringView wineExecutable;
};

static Result parseImportPackageInstallOptions(Span<const StringView> arguments, ImportPackageInstallOptions& options)
{
    options = {};
    if (arguments.sizeInElements() <= 1)
    {
        return Result(true);
    }

    for (size_t idx = 1; idx < arguments.sizeInElements(); ++idx)
    {
        const StringView argument = arguments[idx];
        if (argument == "--import-directory")
        {
            if (idx + 1 >= arguments.sizeInElements())
                return Result::Error(PackageResultCategory, PackageError::ImportDirectoryValueMissing);
            options.importDirectory = arguments[++idx];
        }
        else if (argument.startsWith("--"))
        {
            return Result::Error(PackageResultCategory, PackageError::UnknownInstallOption);
        }
        else if (options.importDirectory.isEmpty())
        {
            options.importDirectory = argument;
        }
        else
        {
            return Result::Error(PackageResultCategory, PackageError::UnexpectedInstallArgument);
        }
    }
    return Result(true);
}

static Result parseMSVCPackageInstallOptions(Span<const StringView> arguments, MSVCPackageInstallOptions& options)
{
    options = {};
    if (arguments.sizeInElements() <= 1)
    {
        return Result(true);
    }

    for (size_t idx = 1; idx < arguments.sizeInElements(); ++idx)
    {
        const StringView argument = arguments[idx];
        if (argument == "--import-directory")
        {
            if (idx + 1 >= arguments.sizeInElements())
                return Result::Error(PackageResultCategory, PackageError::ImportDirectoryValueMissing);
            options.importDirectory = arguments[++idx];
        }
        else if (argument == "--wine")
        {
            if (idx + 1 >= arguments.sizeInElements())
                return Result::Error(PackageResultCategory, PackageError::RunnerPathValueMissing);
            options.wineExecutable = arguments[++idx];
        }
        else if (argument.startsWith("--"))
        {
            return Result::Error(PackageResultCategory, PackageError::UnknownInstallOption);
        }
        else if (options.importDirectory.isEmpty())
        {
            // Legacy compatibility: keep accepting a positional import directory after "msvc".
            options.importDirectory = argument;
        }
        else
        {
            return Result::Error(PackageResultCategory, PackageError::UnexpectedInstallArgument);
        }
    }
    return Result(true);
}

static Result writeMSVCPackageMetadata(StringView packageRoot, StringView wineExecutable)
{
    String msvcVersion = StringEncoding::Utf8;
    String sdkVersion  = StringEncoding::Utf8;
    SC_TRY(resolveMSVCVersions(packageRoot, msvcVersion, sdkVersion));

    String metadata = StringEncoding::Utf8;
    auto   builder  = StringBuilder::create(metadata);
    SC_TRY(builder.append("{\n"));
    SC_TRY(builder.append("  \"toolchain\": \"msvc\",\n"));
    SC_TRY(builder.append("  \"host\": \"x64\",\n"));
    SC_TRY(builder.append("  \"target\": \"multi\",\n"));
    SC_TRY(builder.append("  \"targets\": [\"x64\", \"arm64\"],\n"));
    SC_TRY(builder.append("  \"msvcVersion\": \"{}\",\n", msvcVersion.view()));
    SC_TRY(builder.append("  \"sdkVersion\": \"{}\",\n", sdkVersion.view()));
    SC_TRY(builder.append("  \"wine\": \"{}\"\n", wineExecutable));
    SC_TRY(builder.append("}\n"));
    builder.finalize();

    FileSystem fs;
    SC_TRY(fs.init("."));
    String metadataPath = StringEncoding::Utf8;
    SC_TRY(Path::join(metadataPath, {packageRoot, "sc-msvc-package.json"}));
    SC_TRY(fs.writeString(metadataPath.view(), metadata.view()));
    return Result(true);
}

static Result writeMSVCWrapperScripts(StringView packageRoot);

static Result repairMSVCPackageLayout(StringView packageRoot, StringView wineExecutable)
{
    FileSystem fs;
    SC_TRY(fs.init("."));

    String metadataPath = StringEncoding::Utf8;
    SC_TRY(Path::join(metadataPath, {packageRoot, "sc-msvc-package.json"}));
    if (not fs.existsAndIsFile(metadataPath.view()))
    {
        SC_TRY(writeMSVCPackageMetadata(packageRoot, wineExecutable));
    }

    SC_TRY(writeMSVCWrapperScripts(packageRoot));

    return Result(true);
}

static Result msvcPackagePathExists(FileSystem& fs, StringView packageRoot, Span<const StringView> components,
                                    PackageError missingError)
{
    String path = StringEncoding::Utf8;
    SC_TRY(Path::join(path, {packageRoot}));
    SC_TRY(Path::append(path, components, Path::AsNative));
    if (not fs.exists(path.view()))
    {
        return Result::Error(PackageResultCategory, missingError);
    }
    return Result(true);
}

static Result validateMSVCPackageLayout(FileSystem& fs, StringView packageRoot)
{
    String msvcVersion = StringEncoding::Utf8;
    String sdkVersion  = StringEncoding::Utf8;
    SC_TRY(resolveMSVCVersions(packageRoot, msvcVersion, sdkVersion));

    SC_TRY(msvcPackagePathExists(fs, packageRoot, {"VC", "Tools", "MSVC", msvcVersion.view(), "include"},
                                 PackageError::ToolchainIncludesMissing));
    SC_TRY(msvcPackagePathExists(fs, packageRoot, {"Windows Kits", "10", "Include", sdkVersion.view(), "um"},
                                 PackageError::SystemApiIncludesMissing));
    SC_TRY(msvcPackagePathExists(fs, packageRoot, {"Windows Kits", "10", "Include", sdkVersion.view(), "shared"},
                                 PackageError::SystemSharedIncludesMissing));
    SC_TRY(msvcPackagePathExists(fs, packageRoot, {"Windows Kits", "10", "Include", sdkVersion.view(), "ucrt"},
                                 PackageError::SystemRuntimeIncludesMissing));
    SC_TRY(msvcPackagePathExists(fs, packageRoot, {"Windows Kits", "10", "Include", sdkVersion.view(), "winrt"},
                                 PackageError::SystemProjectionIncludesMissing));
    SC_TRY(msvcPackagePathExists(fs, packageRoot, {"Windows Kits", "10", "Include", sdkVersion.view(), "cppwinrt"},
                                 PackageError::SystemCppProjectionIncludesMissing));

    SC_TRY(msvcPackagePathExists(fs, packageRoot, {"VC", "Tools", "MSVC", msvcVersion.view(), "lib", "x64"},
                                 PackageError::Intel64ToolchainLibrariesMissing));
    SC_TRY(msvcPackagePathExists(fs, packageRoot, {"Windows Kits", "10", "Lib", sdkVersion.view(), "um", "x64"},
                                 PackageError::Intel64SystemApiLibrariesMissing));
    SC_TRY(msvcPackagePathExists(fs, packageRoot, {"Windows Kits", "10", "Lib", sdkVersion.view(), "ucrt", "x64"},
                                 PackageError::Intel64SystemRuntimeLibrariesMissing));
    SC_TRY(msvcPackagePathExists(fs, packageRoot,
                                 {"VC", "Tools", "MSVC", msvcVersion.view(), "bin", "Hostx64", "x64", "cl.exe"},
                                 PackageError::Intel64CompilerMissing));
    SC_TRY(msvcPackagePathExists(fs, packageRoot,
                                 {"VC", "Tools", "MSVC", msvcVersion.view(), "bin", "Hostx64", "x64", "link.exe"},
                                 PackageError::Intel64LinkerMissing));
    SC_TRY(msvcPackagePathExists(fs, packageRoot,
                                 {"VC", "Tools", "MSVC", msvcVersion.view(), "bin", "Hostx64", "x64", "lib.exe"},
                                 PackageError::Intel64ArchiverMissing));

    SC_TRY(msvcPackagePathExists(fs, packageRoot, {"VC", "Tools", "MSVC", msvcVersion.view(), "lib", "arm64"},
                                 PackageError::Arm64ToolchainLibrariesMissing));
    SC_TRY(msvcPackagePathExists(fs, packageRoot, {"Windows Kits", "10", "Lib", sdkVersion.view(), "um", "arm64"},
                                 PackageError::Arm64SystemApiLibrariesMissing));
    SC_TRY(msvcPackagePathExists(fs, packageRoot, {"Windows Kits", "10", "Lib", sdkVersion.view(), "ucrt", "arm64"},
                                 PackageError::Arm64SystemRuntimeLibrariesMissing));
    SC_TRY(msvcPackagePathExists(fs, packageRoot,
                                 {"VC", "Tools", "MSVC", msvcVersion.view(), "bin", "Hostx64", "arm64", "cl.exe"},
                                 PackageError::Arm64CompilerMissing));
    SC_TRY(msvcPackagePathExists(fs, packageRoot,
                                 {"VC", "Tools", "MSVC", msvcVersion.view(), "bin", "Hostx64", "arm64", "link.exe"},
                                 PackageError::Arm64LinkerMissing));
    SC_TRY(msvcPackagePathExists(fs, packageRoot,
                                 {"VC", "Tools", "MSVC", msvcVersion.view(), "bin", "Hostx64", "arm64", "lib.exe"},
                                 PackageError::Arm64ArchiverMissing));
    return Result(true);
}

static Result writeMSVCWrapperScripts(StringView packageRoot)
{
    FileSystem fs;
    SC_TRY(fs.init("."));

    String sourceWrapper = StringEncoding::Utf8;
    SC_TRY(resolveToolSupportPath("PortableMSVCWrapper.py", sourceWrapper));
    String wrapperContents = StringEncoding::Utf8;
    SC_TRY(readFileIntoString(sourceWrapper.view(), wrapperContents));

    static constexpr StringView targetArchitectures[] = {"x64", "arm64"};
    static constexpr StringView toolNames[]           = {"cl", "link", "lib"};
    for (const StringView targetArchitecture : targetArchitectures)
    {
        String binDirectory = StringEncoding::Utf8;
        SC_TRY(Path::join(binDirectory, {packageRoot, "bin", targetArchitecture}));
        SC_TRY(fs.makeDirectoryRecursive(binDirectory.view()));

        String destinationWrapper = StringEncoding::Utf8;
        SC_TRY(Path::join(destinationWrapper, {binDirectory.view(), "msvc-wrapper.py"}));
        SC_TRY(fs.writeString(destinationWrapper.view(), wrapperContents.view()));
        SC_TRY(fs.chmod(destinationWrapper.view(), 0755u));

        for (const StringView toolName : toolNames)
        {
            String scriptPath = StringEncoding::Utf8;
            SC_TRY(Path::join(scriptPath, {binDirectory.view(), toolName}));

            String scriptContents = StringEncoding::Utf8;
            auto   builder        = StringBuilder::create(scriptContents);
            SC_TRY(builder.append("#!/bin/sh\n"));
            SC_TRY(builder.append("case \"$0\" in\n"));
            SC_TRY(builder.append("  */*) SCRIPT_DIR=${0%/*} ;;\n"));
            SC_TRY(builder.append("  *) SCRIPT_DIR=. ;;\n"));
            SC_TRY(builder.append("esac\n"));
            SC_TRY(builder.append("SCRIPT_DIR=$(CDPATH= cd -- \"$SCRIPT_DIR\" && pwd)\n"));
            SC_TRY(builder.append("exec \"$SCRIPT_DIR/msvc-wrapper.py\" {} \"$@\"\n", toolName));
            builder.finalize();

            SC_TRY(fs.writeString(scriptPath.view(), scriptContents.view()));
            SC_TRY(fs.chmod(scriptPath.view(), 0755u));
        }
    }
    return Result(true);
}

static Result finalizeInstalledPackageFromRoot(StringView packageRoot, Package& package)
{
    FileSystem fs;
    SC_TRY(fs.init("."));
    SC_TRY(fs.removeLinkIfExists(package.installDirectoryLink.view()));
    if (not createLink(packageRoot, package.installDirectoryLink.view()))
    {
        if (fs.existsAndIsDirectory(package.installDirectoryLink.view()))
        {
            SC_TRY(fs.removeDirectoriesRecursive(package.installDirectoryLink.view()));
        }
        SC_TRY(fs.copyDirectory(packageRoot, package.installDirectoryLink.view()));
    }
    return Result(true);
}

static Result finalizeInstalledPackage(Package& package)
{
    return finalizeInstalledPackageFromRoot(package.packageLocalDirectory.view(), package);
}

static Result removePackageInstallLink(FileSystem& fs, const Package& package)
{
    SC_TRY(fs.removeLinkIfExists(package.installDirectoryLink.view()));
    if (fs.existsAndIsDirectory(package.installDirectoryLink.view()))
    {
        SC_TRY(fs.removeDirectoriesRecursive(package.installDirectoryLink.view()));
    }
    return Result(true);
}

static Result writeManualPackageReceipt(const Package& package, StringView name, StringView version, StringView variant,
                                        StringView source, StringView sourceHash,
                                        Span<const PackageReceiptExport> exports = {},
                                        Span<const StringView>           phases  = {});

Result installQEMURunner(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package,
                         StringView importDirectory)
{
    const StringView cacheLeaf   = qemuRunnerCacheLeafName();
    const StringView installLeaf = qemuRunnerInstallLeafName();
    if (cacheLeaf.isEmpty() or installLeaf.isEmpty())
        return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);

    package.packageFullName       = format("qemu-{}", cacheLeaf);
    package.packageLocalDirectory = format("{}/qemu/{}", packagesCacheDirectory, cacheLeaf);
    package.packageLocalTxt       = format("{}/qemu/{}.txt", packagesCacheDirectory, cacheLeaf);
    package.installDirectoryLink  = format("{}/qemu_{}", packagesInstallDirectory, installLeaf);

    FileSystem fs;
    SC_TRY(fs.init("."));
    SC_TRY(fs.makeDirectoryRecursive(packagesCacheDirectory));
    SC_TRY(fs.makeDirectoryRecursive(packagesInstallDirectory));
    SC_TRY(fs.makeDirectoryRecursive(Path::dirname(package.packageLocalTxt.view(), Path::AsNative)));

    if (fs.existsAndIsDirectory(package.installDirectoryLink.view()) and
        testQEMUPackageRoot(package.installDirectoryLink.view()))
    {
        if (importDirectory.isEmpty())
        {
            String qemuX86_64Export = StringEncoding::Utf8;
            String qemuArm64Export  = StringEncoding::Utf8;
            SC_TRY(resolveQEMURunnerExecutableExport(package.installDirectoryLink.view(), InstructionSet::Intel64,
                                                     qemuX86_64Export));
            SC_TRY(resolveQEMURunnerExecutableExport(package.installDirectoryLink.view(), InstructionSet::ARM64,
                                                     qemuArm64Export));
            const PackageReceiptExport exports[] = {
                {PackageExportKind::Runner, PackageExport::RunnerQEMU, "."},
                {PackageExportKind::Capability, PackageCapability::RunnerQEMUX86_64, qemuX86_64Export.view()},
                {PackageExportKind::Capability, PackageCapability::RunnerQEMUArm64, qemuArm64Export.view()},
            };
            static constexpr StringView phases[] = {
                "resolveImportedQEMU",
                "validateQEMUTargets",
                "writeReceipt",
            };
            SC_TRY(writeManualPackageReceipt(package, "qemu", "imported", installLeaf, "cached", {}, exports, phases));
            return Result(true);
        }
    }

    String sourceRoot     = StringEncoding::Utf8;
    bool   hasSourceRoot  = false;
    bool   explicitImport = not importDirectory.isEmpty();
    if (explicitImport)
    {
        SC_TRY(sourceRoot.assign(importDirectory));
        hasSourceRoot = true;
    }
    else
    {
        SC_TRY(resolveImportedQEMURootFromMetadata(package.packageLocalTxt.view(), sourceRoot, hasSourceRoot));
        if (not hasSourceRoot and resolveImportedQEMURootFromPATH(sourceRoot))
        {
            hasSourceRoot = true;
        }
    }

    if (not hasSourceRoot)
        return Result::Error(PackageResultCategory, PackageError::RunnerUnavailable);
    if (not fs.existsAndIsDirectory(sourceRoot.view()))
        return Result::Error(PackageResultCategory, PackageError::ImportDirectoryMissing);

    SC_TRY(finalizeInstalledPackageFromRoot(sourceRoot.view(), package));

    String       detectedTargets = StringEncoding::Utf8;
    const Result qemuValidation  = testQEMUPackageRoot(package.installDirectoryLink.view(), &detectedTargets);
    if (not qemuValidation)
    {
        SC_TRY(removePackageInstallLink(fs, package));
        return qemuValidation;
    }

    String metadata = StringEncoding::Utf8;
    auto   builder  = StringBuilder::create(metadata);
    SC_TRY(builder.append("SC_PACKAGE_URL=import:{}\n", sourceRoot.view()));
    SC_TRY(builder.append("SC_PACKAGE_TARGETS={}\n", detectedTargets.view()));
    builder.finalize();
    SC_TRY(fs.writeString(package.packageLocalTxt.view(), metadata.view()));
    String qemuX86_64Export = StringEncoding::Utf8;
    String qemuArm64Export  = StringEncoding::Utf8;
    SC_TRY(resolveQEMURunnerExecutableExport(package.installDirectoryLink.view(), InstructionSet::Intel64,
                                             qemuX86_64Export));
    SC_TRY(
        resolveQEMURunnerExecutableExport(package.installDirectoryLink.view(), InstructionSet::ARM64, qemuArm64Export));
    const PackageReceiptExport exports[] = {
        {PackageExportKind::Runner, PackageExport::RunnerQEMU, "."},
        {PackageExportKind::Capability, PackageCapability::RunnerQEMUX86_64, qemuX86_64Export.view()},
        {PackageExportKind::Capability, PackageCapability::RunnerQEMUArm64, qemuArm64Export.view()},
    };
    static constexpr StringView phases[] = {
        "resolveImportedQEMU",
        "validateQEMUTargets",
        "writeReceipt",
    };
    SC_TRY(writeManualPackageReceipt(package, "qemu", "imported", installLeaf, sourceRoot.view(), {}, exports, phases));
    return Result(true);
}

static Result testMSVCToolchain(const Package& package)
{
    FileSystem fs;
    SC_TRY(fs.init("."));
    SC_TRY(validateMSVCPackageLayout(fs, package.installDirectoryLink.view()));

    static constexpr StringView targetArchitectures[] = {"x64", "arm64"};
    for (const StringView targetArchitecture : targetArchitectures)
    {
        String testDirectory = StringEncoding::Utf8;
        SC_TRY(Path::join(testDirectory, {package.packageLocalDirectory.view(), "tmp", targetArchitecture}));
        SC_TRY(fs.makeDirectoryRecursive(testDirectory.view()));

        String sourcePath = StringEncoding::Utf8;
        String objectPath = StringEncoding::Utf8;
        String outputPath = StringEncoding::Utf8;
        SC_TRY(Path::join(sourcePath, {testDirectory.view(), "toolchain-smoke.cpp"}));
        SC_TRY(Path::join(objectPath, {testDirectory.view(), "toolchain-smoke.obj"}));
        SC_TRY(Path::join(outputPath, {testDirectory.view(), "toolchain-smoke.exe"}));

        SC_TRY(fs.writeString(sourcePath.view(), "#define WIN32_LEAN_AND_MEAN\n"
                                                 "#include <WinSock2.h>\n"
                                                 "int main()\n"
                                                 "{\n"
                                                 "    WSADATA data = {};\n"
                                                 "    return WSAStartup(MAKEWORD(2, 2), &data);\n"
                                                 "}\n"));

        String compilerWrapper = StringEncoding::Utf8;
        String linkerWrapper   = StringEncoding::Utf8;
        SC_TRY(Path::join(compilerWrapper, {package.installDirectoryLink.view(), "bin", targetArchitecture, "cl"}));
        SC_TRY(Path::join(linkerWrapper, {package.installDirectoryLink.view(), "bin", targetArchitecture, "link"}));

        {
            String  output = StringEncoding::Utf8;
            String  errors = StringEncoding::Utf8;
            Process process;
            SC_TRY(process.exec({compilerWrapper.view(), "/nologo", "/EHsc", "/MTd", "/Z7", "/c", sourcePath.view(),
                                 format("/Fo{}", objectPath.view()).view()},
                                output, Process::StdIn(), errors));
            if (process.getExitStatus() != 0)
                return Result::Error(PackageResultCategory, PackageError::ToolchainCompileFailed);
        }
        if (not fs.existsAndIsFile(objectPath.view()))
            return Result::Error(PackageResultCategory, PackageError::ToolchainObjectMissing);

        {
            String  output = StringEncoding::Utf8;
            String  errors = StringEncoding::Utf8;
            Process process;
            SC_TRY(process.exec({linkerWrapper.view(), "/nologo", objectPath.view(), "Ws2_32.lib",
                                 format("/OUT:{}", outputPath.view()).view()},
                                output, Process::StdIn(), errors));
            if (process.getExitStatus() != 0)
                return Result::Error(PackageResultCategory, PackageError::ToolchainLinkFailed);
        }
        if (not fs.existsAndIsFile(outputPath.view()))
            return Result::Error(PackageResultCategory, PackageError::ToolchainExecutableMissing);
    }
    return Result(true);
}

static Result prepareMSVCWinePrefixHeadless(StringView wineExecutable, StringView prefixDirectory)
{
    auto configureProcess = [&](Process& process) -> Result
    {
        SC_TRY(process.setEnvironment("WINEPREFIX", prefixDirectory));
        SC_TRY(process.setEnvironment("WINEARCH", "win64"));
        SC_TRY(process.setEnvironment("WINEDLLOVERRIDES", "winemenubuilder.exe=d;winedbg.exe=d;vctip.exe=d"));
        SC_TRY(process.setEnvironment("WINEDEBUG", "-all"));
        SC_TRY(process.setEnvironment("MVK_CONFIG_LOG_LEVEL", "0"));
        return Result(true);
    };

    auto runRegCommand = [&](Span<const StringSpan> arguments, PackageError configurationError,
                             int allowedExitStatus = 0) -> Result
    {
        Process process;
        String  stdOut = StringEncoding::Utf8;
        String  stdErr = StringEncoding::Utf8;
        SC_TRY(configureProcess(process));
        SC_TRY(process.exec(arguments, stdOut, {}, stdErr));
        if (not(process.getExitStatus() == allowedExitStatus or process.getExitStatus() == 0))
        {
            return Result::Error(PackageResultCategory, configurationError);
        }
        return Result(true);
    };

    const StringSpan showCrashDialogArguments[] = {
        wineExecutable, "reg",
        "add",          "HKEY_CURRENT_USER\\Software\\Wine\\WineDbg",
        "/v",           "ShowCrashDialog",
        "/t",           "REG_DWORD",
        "/d",           "0",
        "/f",
    };
    SC_TRY(runRegCommand(showCrashDialogArguments, PackageError::RunnerCrashDialogConfigurationFailed));

    const StringSpan breakOnFirstChanceArguments[] = {
        wineExecutable, "reg",
        "add",          "HKEY_CURRENT_USER\\Software\\Wine\\WineDbg",
        "/v",           "BreakOnFirstChance",
        "/t",           "REG_DWORD",
        "/d",           "0",
        "/f",
    };
    SC_TRY(runRegCommand(breakOnFirstChanceArguments, PackageError::RunnerFirstChanceConfigurationFailed));

    const StringSpan removeWinemenubuilderArguments[] = {
        wineExecutable, "reg",
        "delete",       "HKEY_LOCAL_MACHINE\\Software\\Microsoft\\Windows\\CurrentVersion\\RunServices",
        "/v",           "winemenubuilder",
        "/f",
    };
    SC_TRY(runRegCommand(removeWinemenubuilderArguments, PackageError::RunnerMenuServiceConfigurationFailed, 1));

    const StringSpan removeWow64WinemenubuilderArguments[] = {
        wineExecutable, "reg",
        "delete",       "HKEY_LOCAL_MACHINE\\Software\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\RunServices",
        "/v",           "winemenubuilder",
        "/f",
    };
    SC_TRY(runRegCommand(removeWow64WinemenubuilderArguments, PackageError::RunnerMenuServiceConfigurationFailed, 1));
    return Result(true);
}

#include "PackageReceipts.inl"

#include "PackageRecipe.inl"

Result installDoxygen(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package)
{
    // https://github.com/doxygen/doxygen/releases/download/Release_1_12_0/Doxygen-1.12.0.dmg
    static constexpr StringView packageVersion     = "1.12.0";
    static constexpr StringView packageVersionDash = "1_12_0";
    static constexpr StringView testVersion        = "1.12.0 (c73f5d30f9e8b1df5ba15a1d064ff2067cbb8267";
    static constexpr StringView baseURL            = "https://github.com/doxygen/doxygen/releases/download";

    PackageRecipe recipe;
    recipe.download.packagesCacheDirectory   = packagesCacheDirectory;
    recipe.download.packagesInstallDirectory = packagesInstallDirectory;
    recipe.download.packageName              = "doxygen";
    recipe.download.packageVersion           = packageVersion;

    SC_TRY(StringBuilder::format(recipe.download.url, "{0}/Release_{1}/", baseURL, packageVersionDash));

    recipe.functions.keepDownloadedArchive = false;
    switch (HostPlatform)
    {
    case Platform::Apple: {
        auto sb = StringBuilder::createForAppendingTo(recipe.download.url);
        SC_TRY(sb.append("Doxygen-{0}.dmg", recipe.download.packageVersion));
        sb.finalize();
        recipe.download.packagePlatform  = "macos";
        recipe.download.expectedHash     = "354ee835cf03e8a0187460a1456eb108";
        recipe.package.packageBaseName   = format("Doxygen-{0}.dmg", recipe.download.packageVersion);
        recipe.functions.extractFunction = [](StringView fileName, StringView directory) -> Result
        {
            String mountPoint = format("/Volumes/Doxygen-{0}", packageVersion);
            SC_TRY(Process().exec({"hdiutil", "attach", "-nobrowse", "-readonly", "-noverify", "-noautoopen",
                                   "-mountpoint", mountPoint.view(), fileName}));
            FileSystem fs;
            SC_TRY(fs.init(directory));
            String fileToCopy = format("/Volumes/Doxygen-{0}/Doxygen.app/Contents/Resources/doxygen", packageVersion);
            SC_TRY(fs.copyFile(fileToCopy.view(), "doxygen", FileSystem::CopyFlags().setOverwrite(true)));
            SC_TRY(Process().exec({"hdiutil", "detach", mountPoint.view()}));
            return Result(true);
        };
    }
    break;

    case Platform::Linux: {
        switch (HostInstructionSet)
        {
        case InstructionSet::ARM64:
            return Result::Error(PackageResultCategory, PackageError::InstallerArchitectureUnsupported);
        default: break;
        }
        auto sb = StringBuilder::createForAppendingTo(recipe.download.url);
        SC_TRY(sb.append("doxygen-{0}.linux.bin.tar.gz", recipe.download.packageVersion));
        sb.finalize();
        recipe.download.packagePlatform  = "linux";
        recipe.download.expectedHash     = "fd96a5defa535dfe2e987b46540844a4";
        recipe.package.packageBaseName   = format("doxygen-{0}.linux.bin.tar.gz", recipe.download.packageVersion);
        recipe.functions.extractFunction = [](StringView fileName, StringView directory) -> Result
        { return tarExpandSingleFileTo(fileName, directory, "doxygen-1.12.0/bin/doxygen", 2); };
    }
    break;
    case Platform::Windows: {
        auto sb = StringBuilder::createForAppendingTo(recipe.download.url);
        SC_TRY(sb.append("doxygen-{0}.windows.x64.bin.zip", recipe.download.packageVersion));
        sb.finalize();
        recipe.download.packagePlatform = "windows";
        recipe.download.expectedHash    = "d014a212331693ffcf72ad99b2087ea0";
        recipe.package.packageBaseName  = format("doxygen-{0}.windows.x64.bin.zip", recipe.download.packageVersion);
    }
    break;
    case Platform::NetBSD:
    case Platform::OpenBSD:
    case Platform::FreeBSD:
    case Platform::Emscripten: return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
    }

    recipe.functions.testFunction = [](const Download& download, const Package& package)
    {
        (void)(download);
        String result;
        String path;
        switch (HostPlatform)
        {
        case Platform::Linux: //
        case Platform::Apple: //
            path = format("{0}/doxygen", package.installDirectoryLink);
            break;
        case Platform::Windows: path = format("{0}/doxygen.exe", package.installDirectoryLink); break;
        case Platform::NetBSD:
        case Platform::OpenBSD:
        case Platform::FreeBSD:
        case Platform::Emscripten: return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
        }
        SC_TRY(Process().exec({path.view(), "-v"}, result).toResult());
        if (not StringView(result.view()).startsWith(testVersion))
            return Result::Error(PackageResultCategory, PackageError::ToolVersionMismatch);
        return Result(true);
    };
    const PackageReceiptExport exports[] = {
        {PackageExportKind::Tool, "doxygen", HostPlatform == Platform::Windows ? "doxygen.exe"_a8 : "doxygen"_a8},
    };
    static constexpr StringView phases[] = {
        "resolveDoxygenRelease",
        "extractDoxygenExecutable",
        "validateDoxygenVersion",
        "writeReceipt",
    };
    recipe.exports = exports;
    recipe.phases  = phases;
    return installPackageRecipe(recipe, package);
}

Result installDoxygenAwesomeCss(StringView packagesCacheDirectory, StringView packagesInstallDirectory,
                                Package& package)
{
    const PackageReceiptExport exports[] = {
        {PackageExportKind::Asset, "doxygen-awesome-css", "."},
    };

    PackageRecipe recipe;
    recipe.download.packagesCacheDirectory   = packagesCacheDirectory;
    recipe.download.packagesInstallDirectory = packagesInstallDirectory;
    recipe.download.packageName              = "doxygen-awesome-css";
    recipe.download.packageVersion           = "568f56c"; // corresponds to "v2.3.4";
    recipe.download.url                      = "https://github.com/jothepro/doxygen-awesome-css.git";
    recipe.download.isGitClone               = true;
    recipe.download.shallowClone             = "568f56cde6ac78b6dfcc14acd380b2e745c301ea";
    recipe.package.packageBaseName           = format("doxygen-awesome-css-{0}", recipe.download.packagePlatform);
    recipe.functions.testFunction            = &verifyGitCommitHashInstall;
    static constexpr StringView phases[]     = {
        "fetchGitRevision",
        "validateGitCommit",
        "writeReceipt",
    };
    recipe.exports = exports;
    recipe.phases  = phases;
    return installPackageRecipe(recipe, package);
}

Result installTaskflowBenchmarks(StringView packagesCacheDirectory, StringView packagesInstallDirectory,
                                 Package& package)
{
    const PackageReceiptExport exports[] = {
        {PackageExportKind::Asset, PackageExport::TaskflowBenchmarksRoot, "."},
    };

    PackageRecipe recipe;
    recipe.download.packagesCacheDirectory   = packagesCacheDirectory;
    recipe.download.packagesInstallDirectory = packagesInstallDirectory;
    recipe.download.packageName              = "taskflow-benchmarks";
    recipe.download.packageVersion           = "ec97c00";
    recipe.download.shallowClone             = "ec97c0095bd10907584a3b408e181410796b48fe";
    recipe.download.url                      = "https://github.com/taskflow/taskflow.git";
    recipe.download.isGitClone               = true;
    recipe.package.packageBaseName           = "taskflow-benchmarks";
    recipe.functions.testFunction            = &verifyGitCommitHashInstall;
    static constexpr StringView phases[]     = {
        "fetchGitRevision",
        "validateGitCommit",
        "writeReceipt",
    };
    recipe.exports = exports;
    recipe.phases  = phases;
    return installPackageRecipe(recipe, package);
}

Result installJsonTestSuite(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package)
{
    const PackageReceiptExport exports[] = {
        {PackageExportKind::Asset, PackageExport::JsonTestSuiteTestParsing, "test_parsing"},
    };

    PackageRecipe recipe;
    recipe.download.packagesCacheDirectory   = packagesCacheDirectory;
    recipe.download.packagesInstallDirectory = packagesInstallDirectory;
    recipe.download.packageName              = "json-test-suite";
    recipe.download.packageVersion           = "1ef36fa";
    recipe.download.shallowClone             = "1ef36fa01286573e846ac449e8683f8833c5b26a";
    recipe.download.url                      = "https://github.com/nst/JSONTestSuite.git";
    recipe.download.isGitClone               = true;
    recipe.package.packageBaseName           = "json-test-suite";
    recipe.functions.testFunction            = &verifyGitCommitHashInstall;
    static constexpr StringView phases[]     = {
        "fetchGitRevision",
        "validateGitCommit",
        "writeReceipt",
    };
    recipe.exports = exports;
    recipe.phases  = phases;
    return installPackageRecipe(recipe, package);
}

Result clangFormatMatchesVersion(StringView versionString, StringView wantedVersion)
{
    StringViewTokenizer tokenizer(versionString);
    if (not tokenizer.tokenizeNext({'-'})) // component = "clang-"
        return Result::Error(PackageResultCategory, PackageError::ToolVersionMalformed);
    if (not tokenizer.tokenizeNext({' '})) // component = "format"
        return Result::Error(PackageResultCategory, PackageError::ToolVersionMalformed);
    if (not tokenizer.tokenizeNext({' '})) // component = "version"
        return Result::Error(PackageResultCategory, PackageError::ToolVersionMalformed);
    if (not tokenizer.tokenizeNext({' '})) // component = "x.y.z"
        return Result::Error(PackageResultCategory, PackageError::ToolVersionMalformed);
    if (tokenizer.component.trimAnyOf({'\n', '\r'}) != wantedVersion)
        return Result::Error(PackageResultCategory, PackageError::ToolVersionMismatch);
    return Result(true);
}

Result findExecutablePath(StringView executableName, String& foundPath)
{
    switch (HostPlatform)
    {
    case Platform::Windows: {
        SC_TRY(Process().exec({"where", executableName}, foundPath));
        StringViewTokenizer tokenizer(foundPath.view());
        SC_TRY(tokenizer.tokenizeNext({'\n'}));
        SC_TRY(foundPath.assign(tokenizer.component));
    }
    break;
    case Platform::Apple:
    case Platform::NetBSD:
    case Platform::OpenBSD:
    case Platform::FreeBSD:
    case Platform::Linux: SC_TRY(Process().exec({"which", executableName}, foundPath)); break;
    case Platform::Emscripten: return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
    }
    SC_TRY(foundPath.assign(StringView(foundPath.view()).trimAnyOf({'\n', '\r'})));
    return Result(true);
}

Result findSystemClangFormat(Console& console, StringView wantedVersion, String& foundPath)
{
    StringView       majorVersion = wantedVersion;
    SmallString<32>  versionedExecutable;
    SmallString<255> version;

    (void)wantedVersion.splitBefore(".", majorVersion);

    switch (HostPlatform)
    {
    case Platform::Apple: {
        SmallString<32> llvmFormula;
        SC_TRY(StringBuilder::format(llvmFormula, "llvm@{}", majorVersion));
        if (Process().exec({"brew", "--prefix", llvmFormula.view()}, foundPath))
        {
            (void)foundPath.assign(StringView(foundPath.view()).trimAnyOf({'\n', '\r'}));
            auto sb  = StringBuilder::createForAppendingTo(foundPath);
            bool res = sb.append("/bin/clang-format");
            sb.finalize();
            if (res and Process().exec({foundPath.view(), "--version"}, version) and
                clangFormatMatchesVersion(version.view(), wantedVersion))
            {
                console.print("Found \"");
                console.print(foundPath.view());
                console.print("\" ");
                console.print(version.view());
                return Result(true);
            }
        }
    }
    break;
    default: break;
    }

    SC_TRY(StringBuilder::format(versionedExecutable, "clang-format-{}", majorVersion));
    if (Process().exec({versionedExecutable.view(), "--version"}, version) and
        clangFormatMatchesVersion(version.view(), wantedVersion))
    {
        SC_TRY(findExecutablePath(versionedExecutable.view(), foundPath));
        console.print("Found \"");
        console.print(foundPath.view());
        console.print("\" ");
        console.print(version.view());
        return Result(true);
    }

    if (Process().exec({"clang-format", "--version"}, version) and
        clangFormatMatchesVersion(version.view(), wantedVersion))
    {
        SC_TRY(findExecutablePath("clang-format", foundPath));
        console.print("Found \"");
        console.print(foundPath.view());
        console.print("\" ");
        console.print(version.view());
        return Result(true);
    }

    return Result::Error(PackageResultCategory, PackageError::HostToolUnavailable);
}

static constexpr StringView hostLLVMExecutableName(StringView baseName);
static Result               resolveHostLLVMArchive(StringView packageName, StringView packagesCacheDirectory,
                                                   StringView packagesInstallDirectory, Download& download, Package& package,
                                                   StringView& archiveRoot);

Result installClangBinaries(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package)
{
    PackageRecipe recipe;
    recipe.functions.keepDownloadedArchive = false;
    StringView archiveRoot                 = {};
    SC_TRY(resolveHostLLVMArchive("clang-binaries"_a8, packagesCacheDirectory, packagesInstallDirectory,
                                  recipe.download, recipe.package, archiveRoot));

    static constexpr StringView wantedVersion            = "20.1.8";
    String                      clangFormatPathInArchive = StringEncoding::Utf8;
    SC_TRY(Path::join(clangFormatPathInArchive, {archiveRoot, "bin", hostLLVMExecutableName("clang-format"_a8)}));

    recipe.functions.extractFunction =
        [&clangFormatPathInArchive](StringView sourceFile, StringView destinationDirectory)
    { return tarExpandSingleFileTo(sourceFile, destinationDirectory, clangFormatPathInArchive.view(), 1); };

    recipe.functions.testFunction = [](const Download&, const Package& package)
    {
        String  result;
        String  formatExecutable;
        Process process;
        SC_TRY(Path::join(formatExecutable,
                          {package.installDirectoryLink.view(), "bin", hostLLVMExecutableName("clang-format"_a8)}));
        SC_TRY(process.exec({formatExecutable.view(), "--version"}, result).toResult());
        if (process.getExitStatus() != 0)
            return Result::Error(PackageResultCategory, PackageError::ToolProbeFailed);
        return clangFormatMatchesVersion(result.view(), wantedVersion);
    };
    String clangFormat = StringEncoding::Utf8;
    SC_TRY(Path::join(clangFormat, {"bin", hostLLVMExecutableName("clang-format"_a8)}));
    const PackageReceiptExport exports[] = {
        {PackageExportKind::Tool, "clang-format", clangFormat.view()},
    };
    static constexpr StringView phases[] = {
        "resolveHostLLVMArchive",
        "extractClangFormat",
        "validateClangFormatVersion",
        "writeReceipt",
    };
    recipe.exports = exports;
    recipe.phases  = phases;
    return installPackageRecipe(recipe, package);
}

static constexpr StringView hostLLVMExecutableName(StringView baseName)
{
#if SC_PLATFORM_WINDOWS
    if (baseName == "clang"_a8)
    {
        return "clang.exe"_a8;
    }
    if (baseName == "clang++"_a8)
    {
        return "clang++.exe"_a8;
    }
    if (baseName == "clang-format"_a8)
    {
        return "clang-format.exe"_a8;
    }
    if (baseName == "lld"_a8)
    {
        return "lld.exe"_a8;
    }
    if (baseName == "llvm-ar"_a8)
    {
        return "llvm-ar.exe"_a8;
    }
#endif
    return baseName;
}

static Result resolveHostLLVMArchive(StringView packageName, StringView packagesCacheDirectory,
                                     StringView packagesInstallDirectory, Download& download, Package& package,
                                     StringView& archiveRoot)
{
    download                          = {};
    download.packagesCacheDirectory   = packagesCacheDirectory;
    download.packagesInstallDirectory = packagesInstallDirectory;
    download.packageName              = packageName;
    download.packageVersion           = "20.1.8";
    download.hashType                 = Hashing::TypeSHA256;

    switch (HostPlatform)
    {
    case Platform::Apple: {
        switch (HostInstructionSet)
        {
        case InstructionSet::ARM64:
            download.packagePlatform = "macos_arm64";
            download.url             = "https://github.com/llvm/llvm-project/releases/download/llvmorg-20.1.8/"
                                       "LLVM-20.1.8-macOS-ARM64.tar.xz";
            download.expectedHash    = "a9a22f450d35f1f73cd61ab6a17c6f27d8f6051d56197395c1eb397f0c9bbec4";
            package.packageBaseName  = "LLVM-20.1.8-macOS-ARM64.tar.xz";
            archiveRoot              = "LLVM-20.1.8-macOS-ARM64";
            return Result(true);
        case InstructionSet::Intel64:
            return Result::Error(PackageResultCategory, PackageError::PackageArchiveUnavailable);
        case InstructionSet::Intel32:
            return Result::Error(PackageResultCategory, PackageError::InstallerArchitectureUnsupported);
        }
        break;
    }
    case Platform::Linux: {
        switch (HostInstructionSet)
        {
        case InstructionSet::ARM64:
            download.packagePlatform = "linux_arm64";
            download.url             = "https://github.com/llvm/llvm-project/releases/download/llvmorg-20.1.8/"
                                       "LLVM-20.1.8-Linux-ARM64.tar.xz";
            download.expectedHash    = "b855cc17d935fdd83da82206b7a7cfc680095efd1e9e8182c4a05e761958bef8";
            package.packageBaseName  = "LLVM-20.1.8-Linux-ARM64.tar.xz";
            archiveRoot              = "LLVM-20.1.8-Linux-ARM64";
            return Result(true);
        case InstructionSet::Intel64:
            download.packagePlatform = "linux_intel64";
            download.url             = "https://github.com/llvm/llvm-project/releases/download/llvmorg-20.1.8/"
                                       "LLVM-20.1.8-Linux-X64.tar.xz";
            download.expectedHash    = "1ead36b3dfcb774b57be530df42bec70ab2d239fbce9889447c7a29a4ddc1ae6";
            package.packageBaseName  = "LLVM-20.1.8-Linux-X64.tar.xz";
            archiveRoot              = "LLVM-20.1.8-Linux-X64";
            return Result(true);
        case InstructionSet::Intel32:
            return Result::Error(PackageResultCategory, PackageError::InstallerArchitectureUnsupported);
        }
        break;
    }
    case Platform::Windows: {
        switch (HostInstructionSet)
        {
        case InstructionSet::ARM64:
            download.packagePlatform = "windows_arm64";
            download.url             = "https://github.com/llvm/llvm-project/releases/download/llvmorg-20.1.8/"
                                       "clang%2Bllvm-20.1.8-aarch64-pc-windows-msvc.tar.xz";
            download.expectedHash    = "0df3e81e8fe26370dd2b60b9e009d81cd130d3fdc41b257434aa663c5d9f0c13";
            package.packageBaseName  = "clang+llvm-20.1.8-aarch64-pc-windows-msvc.tar.xz";
            archiveRoot              = "clang+llvm-20.1.8-aarch64-pc-windows-msvc";
            return Result(true);
        case InstructionSet::Intel64:
            download.packagePlatform = "windows_intel64";
            download.url             = "https://github.com/llvm/llvm-project/releases/download/llvmorg-20.1.8/"
                                       "clang%2Bllvm-20.1.8-x86_64-pc-windows-msvc.tar.xz";
            download.expectedHash    = "f229769f11d6a6edc8ada599c0cda964b7dee6ab1a08c6cf9dd7f513e85b107f";
            package.packageBaseName  = "clang+llvm-20.1.8-x86_64-pc-windows-msvc.tar.xz";
            archiveRoot              = "clang+llvm-20.1.8-x86_64-pc-windows-msvc";
            return Result(true);
        case InstructionSet::Intel32:
            return Result::Error(PackageResultCategory, PackageError::InstallerArchitectureUnsupported);
        }
        break;
    }
    case Platform::NetBSD:
    case Platform::OpenBSD:
    case Platform::FreeBSD:
    case Platform::Emscripten: return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
    }
    Assert::unreachable();
}

Result installLLVMToolchain(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package)
{
    PackageRecipe recipe;
    recipe.functions.keepDownloadedArchive = false;
    StringView archiveRoot                 = {};
    SC_TRY(resolveHostLLVMArchive("llvm"_a8, packagesCacheDirectory, packagesInstallDirectory, recipe.download,
                                  recipe.package, archiveRoot));

    static constexpr StringView wantedVersion = "20.1.8";
    recipe.functions.extractFunction          = [](StringView sourceFile, StringView destinationDirectory)
    { return extractTarArchiveFlatteningRoot(sourceFile, destinationDirectory); };

    recipe.functions.testFunction = [](const Download&, const Package& package)
    {
        String  clangExecutable  = StringEncoding::Utf8;
        String  llvmArExecutable = StringEncoding::Utf8;
        String  result           = StringEncoding::Utf8;
        Process process;
        SC_TRY(Path::join(clangExecutable,
                          {package.installDirectoryLink.view(), "bin", hostLLVMExecutableName("clang"_a8)}));
        SC_TRY(process.exec({clangExecutable.view(), "--version"}, result).toResult());
        if (process.getExitStatus() != 0)
            return Result::Error(PackageResultCategory, PackageError::ToolProbeFailed);
        if (not StringView(result.view()).containsString("clang version"))
            return Result::Error(PackageResultCategory, PackageError::ToolIdentityMismatch);
        if (not StringView(result.view()).containsString(wantedVersion))
            return Result::Error(PackageResultCategory, PackageError::ToolVersionMismatch);

        result = "";
        Process process2;
        SC_TRY(Path::join(llvmArExecutable,
                          {package.installDirectoryLink.view(), "bin", hostLLVMExecutableName("llvm-ar"_a8)}));
        SC_TRY(process2.exec({llvmArExecutable.view(), "--version"}, result).toResult());
        if (process2.getExitStatus() != 0)
            return Result::Error(PackageResultCategory, PackageError::ArchiverProbeFailed);
        return Result(true);
    };
    String clang   = StringEncoding::Utf8;
    String clangxx = StringEncoding::Utf8;
    String llvmAr  = StringEncoding::Utf8;
    String lld     = StringEncoding::Utf8;
    SC_TRY(Path::join(clang, {"bin", hostLLVMExecutableName("clang"_a8)}));
    SC_TRY(Path::join(clangxx, {"bin", hostLLVMExecutableName("clang++"_a8)}));
    SC_TRY(Path::join(llvmAr, {"bin", hostLLVMExecutableName("llvm-ar"_a8)}));
    SC_TRY(Path::join(lld, {"bin", HostPlatform == Platform::Windows ? "lld.exe"_a8 : "ld.lld"_a8}));
    const PackageReceiptExport exports[] = {
        {PackageExportKind::Tool, PackageExport::Clang, clang.view()},
        {PackageExportKind::Tool, PackageExport::ClangXX, clangxx.view()},
        {PackageExportKind::Tool, PackageExport::LLVMAr, llvmAr.view()},
        {PackageExportKind::Tool, PackageExport::LLVMLinker, lld.view()},
        {PackageExportKind::Capability, PackageCapability::ToolCCompiler, clang.view()},
        {PackageExportKind::Capability, PackageCapability::ToolCXXCompiler, clangxx.view()},
        {PackageExportKind::Capability, PackageCapability::ToolArchiver, llvmAr.view()},
        {PackageExportKind::Capability, PackageCapability::ToolLinker, lld.view()},
    };
    static constexpr StringView phases[] = {
        "resolveHostLLVMArchive",
        "extractLLVMToolchain",
        "validateLLVMToolchain",
        "writeReceipt",
    };
    recipe.exports = exports;
    recipe.phases  = phases;
    return installPackageRecipe(recipe, package);
}

#if SC_PLATFORM_LINUX
static Result resolveFilCRawCompilerPath(StringView packageRoot, StringView executableName, String& output)
{
    SC_TRY(Path::join(output, {packageRoot, "build", "bin", executableName}));
    return Result(true);
}

static Result resolveFilCCompilerPath(StringView packageRoot, StringView executableName, String& output)
{
    FileSystem fs;
    SC_TRY(fs.init("."));

    String wrapperPath = StringEncoding::Utf8;
    SC_TRY(Path::join(wrapperPath, {packageRoot, "sc-filc", "bin", executableName}));
    if (fs.existsAndIsFile(wrapperPath.view()))
    {
        SC_TRY(output.assign(wrapperPath.view()));
        return Result(true);
    }

    return resolveFilCRawCompilerPath(packageRoot, executableName, output);
}

static Result probeFilCCompiler(StringView compilerPath, String& versionOutput)
{
    String compilerDirectory = StringEncoding::Utf8;
    SC_TRY(compilerDirectory.assign(Path::dirname(compilerPath, Path::AsNative)));

    Process process;
    SC_TRY(process.setWorkingDirectory(compilerDirectory.view()));
    SC_TRY(process.exec({compilerPath, "--version"}, versionOutput));
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::ToolProbeFailed);
    if (not StringView(versionOutput.view()).containsString("Fil-C"))
        return Result::Error(PackageResultCategory, PackageError::ToolIdentityMismatch);
    if (not StringView(versionOutput.view()).containsString("Target:"))
        return Result::Error(PackageResultCategory, PackageError::ToolMetadataMissing);
    return Result(true);
}

static Result extractVersionLineSuffix(StringView versionOutput, StringView prefix, String& value)
{
    StringViewTokenizer lines(versionOutput);
    while (lines.tokenizeNextLine())
    {
        StringView line = lines.component.trimWhiteSpaces();
        if (line.startsWith(prefix))
        {
            SC_TRY(value.assign(line.sliceStart(prefix.sizeInBytes()).trimWhiteSpaces()));
            return Result(true);
        }
    }
    return Result::Error(PackageResultCategory, PackageError::ToolMetadataMissing);
}

static Result extractFilCVersion(StringView versionOutput, String& version)
{
    StringView suffix;
    if (not versionOutput.splitAfter("Fil-C ", suffix))
        return Result::Error(PackageResultCategory, PackageError::ToolMetadataMissing);
    StringViewTokenizer tokens(suffix);
    if (not tokens.tokenizeNext({' ', '\t', '\r', '\n', ')'}))
        return Result::Error(PackageResultCategory, PackageError::ToolMetadataMissing);
    SC_TRY(version.assign(tokens.component));
    return Result(true);
}

static Result writeFilCPackageMetadata(StringView packageRoot, StringView version, StringView flavor,
                                       StringView compilerC, StringView compilerCpp, StringView linker,
                                       StringView archiver, StringView targetTriple)
{
    String metadataPath = StringEncoding::Utf8;
    SC_TRY(Path::join(metadataPath, {packageRoot, "sc-filc-package.json"}));

    String metadata = StringEncoding::Utf8;
    auto   builder  = StringBuilder::create(metadata);
    SC_TRY(builder.append("{\n"));
    SC_TRY(builder.append("  \"version\": \"{}\",\n", version));
    SC_TRY(builder.append("  \"flavor\": \"{}\",\n", flavor));
    SC_TRY(builder.append("  \"compilerC\": \"{}\",\n", compilerC));
    SC_TRY(builder.append("  \"compilerCpp\": \"{}\",\n", compilerCpp));
    SC_TRY(builder.append("  \"linker\": \"{}\",\n", linker));
    SC_TRY(builder.append("  \"archiver\": \"{}\",\n", archiver));
    SC_TRY(builder.append("  \"targetTriple\": \"{}\"\n", targetTriple));
    SC_TRY(builder.append("}\n"));
    builder.finalize();

    FileSystem fs;
    SC_TRY(fs.init("."));
    SC_TRY(fs.writeString(metadataPath.view(), metadata.view()));
    return Result(true);
}

static Result writeFilCCompilerWrapperScript(FileSystem& fs, StringView scriptPath, StringView compilerPath)
{
    String script  = StringEncoding::Utf8;
    auto   builder = StringBuilder::create(script);
    SC_TRY(builder.append("#!/bin/sh\n"));
    SC_TRY(builder.append("COMPILER_PATH=\"{}\"\n", compilerPath));
    SC_TRY(builder.append("COMPILER_DIR=$(dirname \"$COMPILER_PATH\")\n"));
    SC_TRY(builder.append("cd \"$COMPILER_DIR\" || exit 1\n"));
    SC_TRY(builder.append("exec \"$COMPILER_PATH\" \"$@\"\n"));
    builder.finalize();
    SC_TRY(fs.writeString(scriptPath, script.view()));
    SC_TRY(fs.chmod(scriptPath, 0755u));
    return Result(true);
}

static Result prepareFilCCompilerLaunchers(StringView packageRoot)
{
    FileSystem fs;
    SC_TRY(fs.init("."));

    if (HostPlatform != Platform::Linux)
    {
        return Result(true);
    }

    if (HostInstructionSet == InstructionSet::ARM64 and fs.existsAndIsDirectory("/usr/include/aarch64-linux-gnu/asm"))
    {
        String osInclude = StringEncoding::Utf8;
        SC_TRY(Path::join(osInclude, {packageRoot, "pizfix", "os-include"}));
        if (fs.existsAndIsDirectory(osInclude.view()))
        {
            // Upstream setup prefers x86 headers even on hosts with both architectures installed.
            String asmLink = StringEncoding::Utf8;
            SC_TRY(Path::join(asmLink, {osInclude.view(), "asm"}));
            StringPath destination;
            if (not fs.readSymbolicLink(asmLink.view(), destination) or
                destination.view() != "/usr/include/aarch64-linux-gnu/asm")
            {
                SC_TRY(fs.removeLinkIfExists(asmLink.view()));
                SC_TRY(fs.createSymbolicLink("/usr/include/aarch64-linux-gnu/asm", asmLink.view()));
            }
        }
    }

    String rawCompilerC   = StringEncoding::Utf8;
    String rawCompilerCpp = StringEncoding::Utf8;
    String wrapperRoot    = StringEncoding::Utf8;
    String wrapperC       = StringEncoding::Utf8;
    String wrapperCpp     = StringEncoding::Utf8;
    SC_TRY(resolveFilCRawCompilerPath(packageRoot, "clang", rawCompilerC));
    SC_TRY(resolveFilCRawCompilerPath(packageRoot, "clang++", rawCompilerCpp));
    SC_TRY(Path::join(wrapperRoot, {packageRoot, "sc-filc", "bin"}));
    SC_TRY(Path::join(wrapperC, {wrapperRoot.view(), "clang"}));
    SC_TRY(Path::join(wrapperCpp, {wrapperRoot.view(), "clang++"}));
    SC_TRY(fs.makeDirectoryRecursive(wrapperRoot.view()));
    SC_TRY(writeFilCCompilerWrapperScript(fs, wrapperC.view(), rawCompilerC.view()));
    SC_TRY(writeFilCCompilerWrapperScript(fs, wrapperCpp.view(), rawCompilerCpp.view()));
    return Result(true);
}

static Result ensureFilCPackagePrepared(StringView packageRoot, bool freshlyExtracted)
{
    FileSystem fs;
    SC_TRY(fs.init("."));

    String compilerCpp = StringEncoding::Utf8;
    SC_TRY(resolveFilCRawCompilerPath(packageRoot, "clang++", compilerCpp));
    if (not freshlyExtracted and fs.existsAndIsFile(compilerCpp.view()))
    {
        return Result(true);
    }

    String setupPath = StringEncoding::Utf8;
    SC_TRY(Path::join(setupPath, {packageRoot, "setup.sh"}));
    if (not fs.existsAndIsFile(setupPath.view()))
        return Result::Error(PackageResultCategory, PackageError::PackageLayoutIncomplete);

    Process process;
    SC_TRY(process.setWorkingDirectory(packageRoot));
    SC_TRY(process.exec({"sh", "./setup.sh"}));
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::PackageSetupFailed);
    if (not fs.existsAndIsFile(compilerCpp.view()))
        return Result::Error(PackageResultCategory, PackageError::ToolchainExecutableMissing);
    return Result(true);
}

static Result testFilCToolchain(const Package& package, String* detectedVersion = nullptr,
                                String* detectedTarget = nullptr)
{
    String compilerC    = StringEncoding::Utf8;
    String compilerCpp  = StringEncoding::Utf8;
    String versionOut   = StringEncoding::Utf8;
    String version      = StringEncoding::Utf8;
    String targetTriple = StringEncoding::Utf8;
    SC_TRY(resolveFilCCompilerPath(package.installDirectoryLink.view(), "clang", compilerC));
    SC_TRY(resolveFilCCompilerPath(package.installDirectoryLink.view(), "clang++", compilerCpp));
    SC_TRY(probeFilCCompiler(compilerCpp.view(), versionOut));
    SC_TRY(extractFilCVersion(versionOut.view(), version));
    SC_TRY(extractVersionLineSuffix(versionOut.view(), "Target:"_a8, targetTriple));
    const StringView expectedTarget =
        HostInstructionSet == InstructionSet::ARM64 ? "aarch64-unknown-linux-gnu"_a8 : "x86_64-unknown-linux-gnu"_a8;
    if (targetTriple != expectedTarget)
        return Result::Error(PackageResultCategory, PackageError::ToolTargetUnsupported);

    Process process;
    String  cVersionOut   = StringEncoding::Utf8;
    String  cTargetTriple = StringEncoding::Utf8;
    SC_TRY(process.exec({compilerC.view(), "--version"}, cVersionOut));
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::ToolProbeFailed);
    if (not StringView(cVersionOut.view()).containsString("Fil-C"))
        return Result::Error(PackageResultCategory, PackageError::ToolIdentityMismatch);
    SC_TRY(extractVersionLineSuffix(cVersionOut.view(), "Target:"_a8, cTargetTriple));
    if (cTargetTriple != targetTriple)
        return Result::Error(PackageResultCategory, PackageError::ToolTargetMismatch);

    if (detectedVersion)
    {
        SC_TRY(detectedVersion->assign(version.view()));
    }
    if (detectedTarget)
    {
        SC_TRY(detectedTarget->assign(targetTriple.view()));
    }
    return Result(true);
}

Result installFilCToolchain(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package,
                            StringView importDirectory)
{

    if (HostInstructionSet != InstructionSet::Intel64 and HostInstructionSet != InstructionSet::ARM64)
        return Result::Error(PackageResultCategory, PackageError::ToolTargetUnsupported);
    static constexpr StringView packageVersion = "0.687";
    static constexpr StringView packageFlavor  = "pizfix";
    const bool                  arm64          = HostInstructionSet == InstructionSet::ARM64;
    const StringView            architecture   = arm64 ? "aarch64"_a8 : "x86_64"_a8;
    const StringView            packageURL =
        arm64 ? "https://github.com/pizlonator/fil-c/releases/download/v0.687/filc-0.687-linux-aarch64.tar.xz"_a8
                         : "https://github.com/pizlonator/fil-c/releases/download/v0.687/filc-0.687-linux-x86_64.tar.xz"_a8;
    const StringView packageHash = arm64 ? "f1337799051664f93c7712141deaebe78571ae96ffcf05563d517b89440bcbc0"_a8
                                         : "aab538401f78a47ab261ee79afed8c6b99e1d4848e263ae159a75b03c1288da1"_a8;

    package.packageFullName  = format("filc-{}-linux-{}-pizfix", packageVersion, architecture);
    package.packageBaseName  = format("filc-{}-linux-{}.tar.xz", packageVersion, architecture);
    package.packageLocalFile = format("{}/filc/{}", packagesCacheDirectory, package.packageBaseName.view());
    package.packageLocalDirectory =
        format("{}/filc/pizfix-{}-linux-{}", packagesCacheDirectory, packageVersion, architecture);
    package.packageLocalTxt =
        format("{}/filc/pizfix-{}-linux-{}.txt", packagesCacheDirectory, packageVersion, architecture);
    package.installDirectoryLink = format("{}/filc_linux_{}", packagesInstallDirectory, architecture);

    FileSystem fs;
    SC_TRY(fs.init("."));
    SC_TRY(fs.makeDirectoryRecursive(packagesCacheDirectory));
    SC_TRY(fs.makeDirectoryRecursive(packagesInstallDirectory));
    SC_TRY(fs.makeDirectoryRecursive(Path::dirname(package.packageLocalFile.view(), Path::AsNative)));

    String resolvedImportDirectory = StringEncoding::Utf8;
    if (not importDirectory.isEmpty())
    {
        SC_TRY(resolvedImportDirectory.assign(importDirectory));
    }
    else if (fs.existsAndIsFile(package.packageLocalTxt.view()))
    {
        String metadata = StringEncoding::Utf8;
        SC_TRY(fs.read(package.packageLocalTxt.view(), metadata));

        StringView          urlValue;
        StringViewTokenizer lines(metadata.view());
        while (lines.tokenizeNextLine())
        {
            StringView line = lines.component.trimWhiteSpaces();
            if (line.startsWith("SC_PACKAGE_URL=import:"))
            {
                SC_TRY(line.splitAfter("SC_PACKAGE_URL=import:", urlValue));
                SC_TRY(resolvedImportDirectory.assign(urlValue));
                break;
            }
            if (line.startsWith("SC_PACKAGE_URL=/"))
            {
                SC_TRY(line.splitAfter("SC_PACKAGE_URL=", urlValue));
                SC_TRY(resolvedImportDirectory.assign(urlValue));
                break;
            }
        }
    }

    if (not importDirectory.isEmpty() and not fs.existsAndIsDirectory(resolvedImportDirectory.view()))
    {
        return Result::Error(PackageResultCategory, PackageError::ImportDirectoryMissing);
    }
    if (importDirectory.isEmpty() and not resolvedImportDirectory.isEmpty() and
        not fs.existsAndIsDirectory(resolvedImportDirectory.view()))
    {
        SC_TRY(resolvedImportDirectory.assign({}));
    }

    const bool importing        = not resolvedImportDirectory.isEmpty();
    String     sourceIdentifier = StringEncoding::Utf8;
    if (importing)
    {
        SC_TRY(StringBuilder::format(sourceIdentifier, "import:{}", resolvedImportDirectory.view()));
    }
    else
    {
        SC_TRY(sourceIdentifier.assign(packageURL));
    }

    String activePackageRoot = StringEncoding::Utf8;
    SC_TRY(activePackageRoot.assign(importing ? resolvedImportDirectory.view() : package.packageLocalDirectory.view()));

    auto metadataMatches = [&](bool& matches) -> Result
    {
        matches = false;
        if (not fs.existsAndIsFile(package.packageLocalTxt.view()))
        {
            return Result(true);
        }

        String metadata = StringEncoding::Utf8;
        SC_TRY(fs.read(package.packageLocalTxt.view(), metadata));

        StringView          urlValue;
        StringView          flavorValue;
        StringViewTokenizer lines(metadata.view());
        while (lines.tokenizeNextLine())
        {
            StringView line = lines.component.trimWhiteSpaces();
            if (line.startsWith("SC_PACKAGE_URL="))
            {
                SC_TRY(line.splitAfter("SC_PACKAGE_URL=", urlValue));
            }
            else if (line.startsWith("SC_PACKAGE_FLAVOR="))
            {
                SC_TRY(line.splitAfter("SC_PACKAGE_FLAVOR=", flavorValue));
            }
        }
        matches = flavorValue == packageFlavor and
                  (urlValue == sourceIdentifier.view() or (importing and urlValue == resolvedImportDirectory.view()));
        return Result(true);
    };

    bool needsInstall = true;
    if (fs.existsAndIsDirectory(activePackageRoot.view()))
    {
        SC_TRY(prepareFilCCompilerLaunchers(activePackageRoot.view()));
        SC_TRY(finalizeInstalledPackageFromRoot(activePackageRoot.view(), package));
        bool matches = false;
        SC_TRY(metadataMatches(matches));
        if (matches and testFilCToolchain(package))
        {
            needsInstall = false;
        }
    }

    if (needsInstall)
    {
        if (not importing and fs.existsAndIsDirectory(package.packageLocalDirectory.view()))
        {
            SC_TRY(fs.removeDirectoriesRecursive(package.packageLocalDirectory.view()));
        }

        if (importing)
        {
            if (not fs.existsAndIsDirectory(resolvedImportDirectory.view()))
                return Result::Error(PackageResultCategory, PackageError::ImportDirectoryMissing);
        }
        else
        {
            SC_TRY(downloadFileHash(packageURL, package.packageLocalFile.view(), Hashing::TypeSHA256, packageHash));
            SC_TRY(
                extractTarArchiveFlatteningRoot(package.packageLocalFile.view(), package.packageLocalDirectory.view()));
        }

        SC_TRY(ensureFilCPackagePrepared(activePackageRoot.view(), not importing));
        SC_TRY(prepareFilCCompilerLaunchers(activePackageRoot.view()));
        SC_TRY(finalizeInstalledPackageFromRoot(activePackageRoot.view(), package));

        String compilerC       = StringEncoding::Utf8;
        String compilerCpp     = StringEncoding::Utf8;
        String archiver        = StringEncoding::Utf8;
        String detectedVersion = StringEncoding::Utf8;
        String detectedTarget  = StringEncoding::Utf8;
        SC_TRY(resolveFilCCompilerPath(package.installDirectoryLink.view(), "clang", compilerC));
        SC_TRY(resolveFilCCompilerPath(package.installDirectoryLink.view(), "clang++", compilerCpp));
        SC_TRY(resolveHostCommandPath("ar", archiver));
        const Result filcValidation = testFilCToolchain(package, &detectedVersion, &detectedTarget);
        if (not filcValidation)
        {
            SC_TRY(removePackageInstallLink(fs, package));
            if (not importing and fs.existsAndIsDirectory(package.packageLocalDirectory.view()))
            {
                SC_TRY(fs.removeDirectoriesRecursive(package.packageLocalDirectory.view()));
            }
            return filcValidation;
        }
        SC_TRY(writeFilCPackageMetadata(activePackageRoot.view(), detectedVersion.view(), packageFlavor,
                                        compilerC.view(), compilerCpp.view(), compilerCpp.view(), archiver.view(),
                                        detectedTarget.view()));

        String metadata = StringEncoding::Utf8;
        auto   builder  = StringBuilder::create(metadata);
        SC_TRY(builder.append("SC_PACKAGE_URL={}\n", sourceIdentifier.view()));
        if (not importing)
        {
            SC_TRY(builder.append("SC_PACKAGE_HASH=sha256:{}\n", packageHash));
        }
        SC_TRY(builder.append("SC_PACKAGE_FLAVOR={}\n", packageFlavor));
        SC_TRY(builder.append("SC_PACKAGE_VERSION={}\n", detectedVersion.view()));
        SC_TRY(builder.append("SC_PACKAGE_TARGET={}\n", detectedTarget.view()));
        builder.finalize();
        SC_TRY(fs.makeDirectoryRecursive(Path::dirname(package.packageLocalTxt.view(), Path::AsNative)));
        SC_TRY(fs.writeString(package.packageLocalTxt.view(), metadata.view()));
    }

    const PackageReceiptExport exports[] = {
        {PackageExportKind::Tool, PackageExport::Clang, "sc-filc/bin/clang"},
        {PackageExportKind::Tool, PackageExport::ClangXX, "sc-filc/bin/clang++"},
        {PackageExportKind::Capability,
         arm64 ? PackageCapability::ToolchainFilCArm64 : PackageCapability::ToolchainFilCX86_64, "sc-filc/bin/clang"},
    };
    static constexpr StringView phases[] = {
        "resolveFilCSource",
        "prepareFilCCompilerLaunchers",
        "validateFilCToolchain",
        "writeReceipt",
    };
    String receiptHash = StringEncoding::Utf8;
    if (not importing)
    {
        SC_TRY(StringBuilder::format(receiptHash, "sha256:{}", packageHash));
    }
    SC_TRY(writeManualPackageReceipt(package, "filc", packageVersion, packageFlavor, sourceIdentifier.view(),
                                     receiptHash.view(), exports, phases));
    return Result(true);
}
#else
Result installFilCToolchain(StringView, StringView, Package&, StringView)
{
    return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
}
#endif

#if SC_PLATFORM_LINUX
static Result validateZLibSourceDirectory(StringView sourceDirectory)
{
    FileSystem fs;
    SC_TRY(fs.init("."));
    static constexpr StringView requiredFiles[] = {
        "zlib.h", "zconf.h", "deflate.c", "inflate.c", "zutil.c", "adler32.c", "crc32.c", "trees.c", "inftrees.c",
    };
    for (const StringView requiredFile : requiredFiles)
    {
        String path = StringEncoding::Utf8;
        SC_TRY(Path::join(path, {sourceDirectory, requiredFile}));
        if (not fs.existsAndIsFile(path.view()))
            return Result::Error(PackageResultCategory, PackageError::RequiredSourceMissing);
    }
    return Result(true);
}

static Result resolveRepositoryRoot(String& output)
{
    String sourcePath = StringEncoding::Utf8;
    SC_TRY(sourcePath.assign(__FILE__));
    String toolsPackageDirectory = StringEncoding::Utf8;
    SC_TRY(toolsPackageDirectory.assign(Path::dirname(sourcePath.view(), Path::AsNative)));
    String toolsDirectory = StringEncoding::Utf8;
    SC_TRY(toolsDirectory.assign(Path::dirname(toolsPackageDirectory.view(), Path::AsNative)));
    SC_TRY(output.assign(Path::dirname(toolsDirectory.view(), Path::AsNative)));
    return Result(true);
}

static Result runZLibFilCBuild(StringView repositoryRoot, StringView sourceDirectory, StringView outputDirectory,
                               StringView intermediateDirectory)
{
    String scriptPath = StringEncoding::Utf8;
    SC_TRY(Path::join(scriptPath, {repositoryRoot, "SC.sh"}));

    Process process;
    SC_TRY(process.setWorkingDirectory(repositoryRoot));
    SC_TRY(process.setEnvironment("SC_ZLIB_FILC_SOURCE_DIR", sourceDirectory));
    SC_TRY(process.setEnvironment("SC_ZLIB_FILC_OUTPUT_DIR", outputDirectory));
    SC_TRY(process.setEnvironment("SC_ZLIB_FILC_INTERMEDIATE_DIR", intermediateDirectory));
    SC_TRY(process.exec(
        {scriptPath.view(), "build", "compile", "ZLibFilC", "Release", "--toolchain", "filc", "--output", "quiet"}));
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::PackageBuildFailed);
    return Result(true);
}

static Result runZLibFilCSmoke(StringView compiler, StringView includeDirectory, StringView libraryDirectory,
                               StringView buildDirectory)
{
    FileSystem fs;
    SC_TRY(fs.init("."));
    SC_TRY(fs.makeDirectoryRecursive(buildDirectory));

    String smokeSource = StringEncoding::Utf8;
    String smokeBinary = StringEncoding::Utf8;
    SC_TRY(Path::join(smokeSource, {buildDirectory, "zlib-filc-smoke.c"}));
    SC_TRY(Path::join(smokeBinary, {buildDirectory, "zlib-filc-smoke"}));

    static constexpr StringView smokeCode = R"sczlib(
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include "zlib.h"

typedef const char* (*zlibVersionFn)(void);
typedef int (*deflateFn)(z_streamp, int);
typedef int (*deflateEndFn)(z_streamp);
typedef int (*inflateFn)(z_streamp, int);
typedef int (*inflateEndFn)(z_streamp);
typedef int (*deflateInit2Fn)(z_streamp, int, int, int, int, int, const char*, int);
typedef int (*inflateInit2Fn)(z_streamp, int, const char*, int);

int main(void)
{
    void* library = dlopen("libz.so.1", RTLD_NOW);
    if (!library)
    {
        return 2;
    }

    zlibVersionFn pZlibVersion = (zlibVersionFn)dlsym(library, "zlibVersion");
    deflateFn pDeflate = (deflateFn)dlsym(library, "deflate");
    deflateEndFn pDeflateEnd = (deflateEndFn)dlsym(library, "deflateEnd");
    inflateFn pInflate = (inflateFn)dlsym(library, "inflate");
    inflateEndFn pInflateEnd = (inflateEndFn)dlsym(library, "inflateEnd");
    deflateInit2Fn pDeflateInit2 = (deflateInit2Fn)dlsym(library, "deflateInit2_");
    inflateInit2Fn pInflateInit2 = (inflateInit2Fn)dlsym(library, "inflateInit2_");
    if (!pZlibVersion || !pDeflate || !pDeflateEnd || !pInflate || !pInflateEnd || !pDeflateInit2 || !pInflateInit2)
    {
        return 3;
    }

    const char* version = pZlibVersion();
    const unsigned char input[] = "filc-zlib-smoke";
    unsigned char compressed[128];
    unsigned char output[128];
    z_stream compressor;
    memset(&compressor, 0, sizeof(compressor));
    compressor.next_in = (Bytef*)input;
    compressor.avail_in = sizeof(input);
    compressor.next_out = compressed;
    compressor.avail_out = sizeof(compressed);
    if (pDeflateInit2(&compressor, Z_DEFAULT_COMPRESSION, Z_DEFLATED, MAX_WBITS, 8, Z_DEFAULT_STRATEGY, version,
                      sizeof(z_stream)) != Z_OK)
    {
        return 4;
    }
    if (pDeflate(&compressor, Z_FINISH) != Z_STREAM_END)
    {
        return 5;
    }
    unsigned long compressedSize = compressor.total_out;
    if (pDeflateEnd(&compressor) != Z_OK)
    {
        return 6;
    }

    z_stream decompressor;
    memset(&decompressor, 0, sizeof(decompressor));
    decompressor.next_in = compressed;
    decompressor.avail_in = (uInt)compressedSize;
    decompressor.next_out = output;
    decompressor.avail_out = sizeof(output);
    if (pInflateInit2(&decompressor, MAX_WBITS, version, sizeof(z_stream)) != Z_OK)
    {
        return 7;
    }
    if (pInflate(&decompressor, Z_FINISH) != Z_STREAM_END)
    {
        return 8;
    }
    if (pInflateEnd(&decompressor) != Z_OK)
    {
        return 9;
    }
    if (decompressor.total_out != sizeof(input) || memcmp(output, input, sizeof(input)) != 0)
    {
        return 10;
    }
    dlclose(library);
    return 0;
}
)sczlib";

    SC_TRY(fs.writeString(smokeSource.view(), smokeCode));

    String includeFlag = StringEncoding::Utf8;
    SC_TRY(StringBuilder::format(includeFlag, "-I{}", includeDirectory));

    Process compile;
    SC_TRY(compile.exec({compiler, smokeSource.view(), includeFlag.view(), "-ldl", "-o", smokeBinary.view()}));
    if (compile.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::ToolchainCompileFailed);

    Process run;
    SC_TRY(run.setEnvironment("LD_LIBRARY_PATH", libraryDirectory));
    SC_TRY(run.exec({smokeBinary.view()}));
    if (run.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::ToolchainRunFailed);
    return Result(true);
}

static Result probeFilCRuntimeDependencyCompiler(StringView compiler, String& version);
static Result filcRuntimeDependencyReceiptMatches(StringView packageRoot, StringView receiptName, StringView version,
                                                  StringView variant, StringView source, StringView sourceHash,
                                                  Span<const PackageReceiptExport> exports, bool& matches);

Result installZLibFilC(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package,
                       StringView importDirectory)
{
    static constexpr StringView packageVersion = "1.3.1";
    static constexpr StringView packageURL =
        "https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz";
    static constexpr StringView packageHash = "9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23";

    package.packageFullName       = "zlib-filc-1.3.1";
    package.packageBaseName       = "zlib-1.3.1.tar.gz";
    package.packageLocalFile      = format("{}/zlib-filc/{}", packagesCacheDirectory, package.packageBaseName.view());
    package.packageLocalDirectory = format("{}/zlib-filc/source-{}", packagesCacheDirectory, packageVersion);
    package.packageLocalTxt       = format("{}/zlib-filc/zlib-filc-{}.txt", packagesCacheDirectory, packageVersion);
    package.installDirectoryLink  = format("{}/zlib_filc", packagesInstallDirectory);

    FileSystem fs;
    SC_TRY(fs.init("."));
    SC_TRY(fs.makeDirectoryRecursive(packagesCacheDirectory));
    SC_TRY(fs.makeDirectoryRecursive(packagesInstallDirectory));
    SC_TRY(fs.makeDirectoryRecursive(Path::dirname(package.packageLocalFile.view(), Path::AsNative)));

    Package filCPackage;
    SC_TRY(installFilCToolchain(packagesCacheDirectory, packagesInstallDirectory, filCPackage));

    String compiler = StringEncoding::Utf8;
    SC_TRY(resolveFilCCompilerPath(filCPackage.installDirectoryLink.view(), "clang", compiler));
    String compilerVersion = StringEncoding::Utf8;
    SC_TRY(probeFilCRuntimeDependencyCompiler(compiler.view(), compilerVersion));
    const StringView variant = HostInstructionSet == InstructionSet::ARM64 ? "linux-arm64"_a8 : "linux-x86_64"_a8;

    String buildRoot = StringEncoding::Utf8;
    String sourceDir = StringEncoding::Utf8;
    String outputDir = StringEncoding::Utf8;
    String intermDir = StringEncoding::Utf8;
    String libDir    = StringEncoding::Utf8;
    String incDir    = StringEncoding::Utf8;
    SC_TRY(StringBuilder::format(buildRoot, "{}-build", package.installDirectoryLink.view()));
    SC_TRY(Path::join(sourceDir, {buildRoot.view(), "source"}));
    SC_TRY(Path::join(outputDir, {buildRoot.view(), "out"}));
    SC_TRY(Path::join(intermDir, {buildRoot.view(), "intermediate"}));
    SC_TRY(Path::join(libDir, {package.installDirectoryLink.view(), "lib"}));
    SC_TRY(Path::join(incDir, {package.installDirectoryLink.view(), "include"}));

    String sourceIdentifier = StringEncoding::Utf8;
    String sourceHash       = StringEncoding::Utf8;
    if (not importDirectory.isEmpty())
    {
        SC_TRY(validateZLibSourceDirectory(importDirectory));
        SC_TRY(StringBuilder::format(sourceIdentifier, "import:{}", importDirectory));
    }
    else
    {
        SC_TRY(sourceIdentifier.assign(packageURL));
        SC_TRY(StringBuilder::format(sourceHash, "sha256:{}", packageHash));
    }

    String metadata = StringEncoding::Utf8;
    auto   builder  = StringBuilder::create(metadata);
    SC_TRY(builder.append("SC_PACKAGE_URL={}\n", sourceIdentifier.view()));
    if (not sourceHash.isEmpty())
    {
        SC_TRY(builder.append("SC_PACKAGE_HASH={}\n", sourceHash.view()));
    }
    SC_TRY(builder.append("SC_PACKAGE_VERSION={}\n", packageVersion));
    SC_TRY(builder.append("SC_PACKAGE_VARIANT={}\n", variant));
    SC_TRY(builder.append("SC_PACKAGE_BUILD_PROFILE=sc-build-filc-release-v1\n"));
    SC_TRY(builder.append("SC_PACKAGE_COMPILER={}\n", compilerVersion.view()));
    builder.finalize();

    const PackageReceiptExport exports[] = {
        {PackageExportKind::Library, PackageExport::ZLibShared, "lib/libz.so.1"},
        {PackageExportKind::Library, PackageExport::ZLibSharedLink, "lib/libz.so"},
        {PackageExportKind::LibraryDir, PackageExport::ZLibLibraryDir, "lib"},
        {PackageExportKind::IncludeDir, PackageExport::ZLibIncludeDir, "include"},
        {PackageExportKind::Capability,
         HostInstructionSet == InstructionSet::ARM64 ? PackageCapability::LibraryZLibFilCArm64
                                                     : PackageCapability::LibraryZLibFilCX86_64,
         "lib/libz.so.1"},
    };
    String libzSo1           = format("{}/libz.so.1", libDir.view());
    String libzSo            = format("{}/libz.so", libDir.view());
    String zlibOut           = format("{}/zlib.h", incDir.view());
    String zconfOut          = format("{}/zconf.h", incDir.view());
    String identityPath      = format("{}/sc-zlib-filc-build.txt", package.installDirectoryLink.view());
    String installedIdentity = StringEncoding::Utf8;
    String previous          = StringEncoding::Utf8;
    bool   cacheMatch        = false;
    // Imported sources can change in place; only the pinned, hashed archive is eligible for reuse.
    if (importDirectory.isEmpty() and fs.existsAndIsFile(libzSo1.view()) and fs.existsAndIsFile(libzSo.view()) and
        fs.existsAndIsFile(zlibOut.view()) and fs.existsAndIsFile(zconfOut.view()) and
        readFileIntoString(package.packageLocalTxt.view(), previous) and previous.view() == metadata.view() and
        readFileIntoString(identityPath.view(), installedIdentity) and installedIdentity.view() == metadata.view())
    {
        SC_TRY(filcRuntimeDependencyReceiptMatches(package.installDirectoryLink.view(), "zlib_filc", packageVersion,
                                                   variant, sourceIdentifier.view(), sourceHash.view(), exports,
                                                   cacheMatch));
    }
    if (cacheMatch)
    {
        return runZLibFilCSmoke(compiler.view(), incDir.view(), libDir.view(), buildRoot.view());
    }

    if (fs.existsAndIsDirectory(buildRoot.view()))
    {
        SC_TRY(fs.removeDirectoriesRecursive(buildRoot.view()));
    }
    SC_TRY(removePackageInstallLink(fs, package));
    SC_TRY(fs.makeDirectoryRecursive(buildRoot.view()));
    SC_TRY(fs.makeDirectoryRecursive(libDir.view()));
    SC_TRY(fs.makeDirectoryRecursive(incDir.view()));

    if (not importDirectory.isEmpty())
    {
        SC_TRY(sourceDir.assign(importDirectory));
    }
    else
    {
        SC_TRY(downloadFileHash(packageURL, package.packageLocalFile.view(), Hashing::TypeSHA256, packageHash));
        SC_TRY(extractTarArchiveFlatteningRoot(package.packageLocalFile.view(), sourceDir.view()));
        SC_TRY(validateZLibSourceDirectory(sourceDir.view()));
    }

    String repositoryRoot = StringEncoding::Utf8;
    SC_TRY(resolveRepositoryRoot(repositoryRoot));
    SC_TRY(runZLibFilCBuild(repositoryRoot.view(), sourceDir.view(), outputDir.view(), intermDir.view()));

    String builtLibrary = StringEncoding::Utf8;
    SC_TRY(Path::join(builtLibrary, {outputDir.view(), "libz.so"}));
    if (not fs.existsAndIsFile(builtLibrary.view()))
        return Result::Error(PackageResultCategory, PackageError::PackageBuildArtifactMissing);
    SC_TRY(fs.copyFile(builtLibrary.view(), libzSo1.view(), FileSystem::CopyFlags().setOverwrite(true)));
    SC_TRY(fs.removeLinkIfExists(libzSo.view()));
    // Keep the installed link relative to the library directory when the package moves.
    SC_TRY(FileSystem::Operations::createSymbolicLink("libz.so.1", libzSo.view()));

    String zlibHeader  = StringEncoding::Utf8;
    String zconfHeader = StringEncoding::Utf8;
    SC_TRY(Path::join(zlibHeader, {sourceDir.view(), "zlib.h"}));
    SC_TRY(Path::join(zconfHeader, {sourceDir.view(), "zconf.h"}));
    SC_TRY(fs.copyFile(zlibHeader.view(), zlibOut.view(), FileSystem::CopyFlags().setOverwrite(true)));
    SC_TRY(fs.copyFile(zconfHeader.view(), zconfOut.view(), FileSystem::CopyFlags().setOverwrite(true)));

    SC_TRY(runZLibFilCSmoke(compiler.view(), incDir.view(), libDir.view(), buildRoot.view()));

    SC_TRY(fs.writeString(package.packageLocalTxt.view(), metadata.view()));

    static constexpr StringView phases[] = {
        "resolveZLibSource",
        "buildZLibWithSCBuildFilC",
        "validateZLibRuntime",
        "writeReceipt",
    };
    SC_TRY(writeManualPackageReceipt(package, "zlib_filc", packageVersion, variant, sourceIdentifier.view(),
                                     sourceHash.view(), exports, phases));
    SC_TRY(fs.writeString(identityPath.view(), metadata.view()));

    if (fs.existsAndIsDirectory(buildRoot.view()))
    {
        SC_TRY(fs.removeDirectoriesRecursive(buildRoot.view()));
    }
    return Result(true);
}
#else
Result installZLibFilC(StringView, StringView, Package&, StringView)
{
    return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
}
#endif

#include "FilCRuntimeDependencies.inl"

#if SC_PLATFORM_LINUX
static Result runCurlFilCSmoke(StringView compiler, StringView packageRoot, StringView buildRoot,
                               StringView dependencyLibraries)
{
    String source  = StringEncoding::Utf8;
    String binary  = StringEncoding::Utf8;
    String include = StringEncoding::Utf8;
    String library = StringEncoding::Utf8;
    SC_TRY(resolveToolSupportPath("CurlFilCSmoke.c", source));
    SC_TRY(Path::join(binary, {buildRoot, "curl-filc-smoke"}));
    SC_TRY(StringBuilder::format(include, "-I{}/include", packageRoot));
    SC_TRY(StringBuilder::format(library, "{}/lib:{}", packageRoot, dependencyLibraries));
    Process compile;
    SC_TRY(compile.exec({compiler, source.view(), include.view(), "-ldl", "-o", binary.view()}));
    if (compile.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::ToolchainCompileFailed);
    Process run;
    SC_TRY(run.setEnvironment("LD_LIBRARY_PATH", library.view()));
    SC_TRY(run.exec({binary.view()}));
    if (run.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::ToolchainRunFailed);
    return Result(true);
}

Result installCurlFilC(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package)
{
    if (HostInstructionSet != InstructionSet::ARM64 and HostInstructionSet != InstructionSet::Intel64)
        return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
    static constexpr StringView version = "8.22.0";
    static constexpr StringView url     = "https://curl.se/download/curl-8.22.0.tar.xz";
    static constexpr StringView hash    = "f7ef3ae8a22e521f289803fe93543eb64c329b58aa73a9e224dfd915a2a5f4f7";
    const StringView            flavor =
        HostInstructionSet == InstructionSet::ARM64 ? "linux-arm64-https-http2"_a8 : "linux-x86_64-https-http2"_a8;
    package.packageFullName       = "curl-filc-8.22.0";
    package.packageBaseName       = "curl-8.22.0.tar.xz";
    package.packageLocalFile      = format("{}/curl-filc/{}", packagesCacheDirectory, package.packageBaseName.view());
    package.packageLocalDirectory = format("{}/curl-filc/source-{}", packagesCacheDirectory, version);
    package.packageLocalTxt       = format("{}/curl-filc/{}.txt", packagesCacheDirectory, flavor);
    package.installDirectoryLink  = format("{}/curl_filc", packagesInstallDirectory);

    Package filc;
    SC_TRY(installFilCToolchain(packagesCacheDirectory, packagesInstallDirectory, filc));
    Package openssl;
    Package nghttp2;
    Package zlib;
    SC_TRY(installOpenSSLFilC(packagesCacheDirectory, packagesInstallDirectory, openssl));
    SC_TRY(installNGHTTP2FilC(packagesCacheDirectory, packagesInstallDirectory, nghttp2));
    SC_TRY(installZLibFilC(packagesCacheDirectory, packagesInstallDirectory, zlib));
    String dependencyLibraries = format("{}/lib:{}/lib:{}/lib", openssl.installDirectoryLink.view(),
                                        nghttp2.installDirectoryLink.view(), zlib.installDirectoryLink.view());
    String compiler            = StringEncoding::Utf8;
    // Autoconf passes relative conftest paths; the SC launcher changes cwd for SC's absolute-path builds.
    SC_TRY(resolveFilCRawCompilerPath(filc.installDirectoryLink.view(), "clang", compiler));
    String  compilerVersion = StringEncoding::Utf8;
    Process identify;
    SC_TRY(identify.exec({compiler.view(), "--version"}, compilerVersion));
    if (identify.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::ToolchainCompileFailed);

    FileSystem fs;
    SC_TRY(fs.init("."));
    String buildRoot = format("{}-build", package.installDirectoryLink.view());
    String build     = format("{}/build", buildRoot.view());
    String library   = format("{}/lib/libcurl.so.4", package.installDirectoryLink.view());
    String header    = format("{}/include/curl/curl.h", package.installDirectoryLink.view());
    String receipt   = StringEncoding::Utf8;
    SC_TRY(packageReceiptPath(package.installDirectoryLink.view(), receipt));
    String identity        = StringEncoding::Utf8;
    String opensslIdentity = StringEncoding::Utf8;
    String nghttp2Identity = StringEncoding::Utf8;
    SC_TRY(readFileIntoString(openssl.packageLocalTxt.view(), opensslIdentity));
    SC_TRY(readFileIntoString(nghttp2.packageLocalTxt.view(), nghttp2Identity));
    SC_TRY(StringBuilder::format(identity, "{}\nsha256:{}\n{}\n{}\nprofile=2\n{}\n{}\n", url, hash, flavor,
                                 compilerVersion.view(), opensslIdentity.view(), nghttp2Identity.view()));
    String previous = StringEncoding::Utf8;
    if (fs.existsAndIsFile(library.view()) and fs.existsAndIsFile(header.view()) and
        fs.existsAndIsFile(receipt.view()) and readFileIntoString(package.packageLocalTxt.view(), previous) and
        previous.view() == identity.view())
    {
        SC_TRY(fs.makeDirectoryRecursive(buildRoot.view()));
        return runCurlFilCSmoke(compiler.view(), package.installDirectoryLink.view(), buildRoot.view(),
                                dependencyLibraries.view());
    }

    SC_TRY(fs.makeDirectoryRecursive(Path::dirname(package.packageLocalFile.view(), Path::AsNative)));
    SC_TRY(fs.makeDirectoryRecursive(packagesInstallDirectory));
    SC_TRY(downloadFileHash(url, package.packageLocalFile.view(), Hashing::TypeSHA256, hash));
    SC_TRY(extractTarArchiveFlatteningRoot(package.packageLocalFile.view(), package.packageLocalDirectory.view()));
    if (fs.existsAndIsDirectory(buildRoot.view()))
        SC_TRY(fs.removeDirectoriesRecursive(buildRoot.view()));
    SC_TRY(removePackageInstallLink(fs, package));
    SC_TRY(fs.makeDirectoryRecursive(build.view()));
    String  configure = format("{}/configure", package.packageLocalDirectory.view());
    String  prefix    = format("--prefix={}", package.installDirectoryLink.view());
    Process config;
    SC_TRY(config.setWorkingDirectory(build.view()));
    SC_TRY(config.setEnvironment("CC", compiler.view()));
    SC_TRY(config.setEnvironment("CFLAGS", "-O2 -fPIC"));
    SC_TRY(config.setEnvironment("PKG_CONFIG", "false"));
    String sslOption   = format("--with-openssl={}", openssl.installDirectoryLink.view());
    String http2Option = format("--with-nghttp2={}", nghttp2.installDirectoryLink.view());
    // Configure executes Fil-C probes; keep their dependencies local without changing host tools' loader paths.
    String linkFlags =
        format("-L{}/lib -L{}/lib -L{}/lib -Wl,-rpath,{}", openssl.installDirectoryLink.view(),
               nghttp2.installDirectoryLink.view(), zlib.installDirectoryLink.view(), dependencyLibraries.view());
    SC_TRY(config.setEnvironment("LDFLAGS", linkFlags.view()));
    SC_TRY(config.setEnvironment("LIBS", "-lz"));
    SC_TRY(config.exec({"sh",
                        configure.view(),
                        prefix.view(),
                        "--enable-http",
                        "--enable-shared",
                        "--disable-static",
                        "--enable-threaded-resolver",
                        "--disable-websockets",
                        "--disable-ftp",
                        "--disable-file",
                        "--disable-ipfs",
                        "--disable-ldap",
                        "--disable-ldaps",
                        "--disable-rtsp",
                        "--disable-dict",
                        "--disable-telnet",
                        "--disable-tftp",
                        "--disable-pop3",
                        "--disable-imap",
                        "--disable-smb",
                        "--disable-smtp",
                        "--disable-gopher",
                        "--disable-mqtt",
                        "--disable-manual",
                        "--disable-docs",
                        "--disable-libcurl-option",
                        sslOption.view(),
                        "--with-ca-bundle=/etc/ssl/certs/ca-certificates.crt",
                        "--without-ca-path",
                        "--without-zlib",
                        "--without-brotli",
                        "--without-zstd",
                        "--without-libidn2",
                        "--without-libpsl",
                        http2Option.view(),
                        "--without-ngtcp2",
                        "--without-nghttp3",
                        "--without-libssh"}));
    if (config.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::PackageBuildFailed);

    String makeDirectory = format("{}/lib", build.view());
    // curl 8.22.0's export-regex step misparses Fil-C's renamed nm symbols. Keep SONAME/version metadata.
    Process make;
    SC_TRY(make.exec({"make", "-C", makeDirectory.view(), "-j2", "am__append_7=", "libcurl.la"}));
    if (make.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::PackageBuildFailed);
    Process install;
    SC_TRY(install.exec({"make", "-C", makeDirectory.view(), "am__append_7=", "install-libLTLIBRARIES"}));
    if (install.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::PackageBuildFailed);
    String  includeDirectory = format("{}/include/curl", build.view());
    Process headers;
    SC_TRY(headers.exec({"make", "-C", includeDirectory.view(), "install-pkgincludeHEADERS"}));
    if (headers.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::PackageBuildFailed);
    if (not fs.existsAndIsFile(library.view()) or not fs.existsAndIsFile(header.view()))
        return Result::Error(PackageResultCategory, PackageError::PackageBuildArtifactMissing);
    SC_TRY(runCurlFilCSmoke(compiler.view(), package.installDirectoryLink.view(), buildRoot.view(),
                            dependencyLibraries.view()));

    const PackageReceiptExport exports[] = {
        {PackageExportKind::Library, PackageExport::CurlShared, "lib/libcurl.so.4"},
        {PackageExportKind::LibraryDir, PackageExport::CurlLibraryDir, "lib"},
        {PackageExportKind::IncludeDir, PackageExport::CurlIncludeDir, "include"},
        {PackageExportKind::Capability,
         HostInstructionSet == InstructionSet::ARM64 ? PackageCapability::LibraryCurlFilCArm64
                                                     : PackageCapability::LibraryCurlFilCX86_64,
         "lib/libcurl.so.4"},
    };
    static constexpr StringView phases[] = {
        "resolveCurlSource",
        "buildCurlWithFilC",
        "validateCurlRuntime",
        "writeReceipt",
    };
    String sourceHash = format("sha256:{}", hash);
    SC_TRY(writeManualPackageReceipt(package, "curl_filc", version, flavor, url, sourceHash.view(), exports, phases));
    SC_TRY(fs.writeString(package.packageLocalTxt.view(), identity.view()));
    return Result(true);
}
#else
Result installCurlFilC(StringView, StringView, Package&)
{
    return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
}
#endif

Result installLLVMMingwToolchain(StringView packagesCacheDirectory, StringView packagesInstallDirectory,
                                 Package& package)
{
    static constexpr StringView packageVersion = "20260324";
    static constexpr StringView llvmVersion    = "22.1.2";

    PackageRecipe recipe;
    recipe.functions.keepDownloadedArchive   = false;
    recipe.download.packagesCacheDirectory   = packagesCacheDirectory;
    recipe.download.packagesInstallDirectory = packagesInstallDirectory;
    recipe.download.packageName              = "llvm-mingw";
    recipe.download.packageVersion           = packageVersion;
    recipe.download.hashType                 = Hashing::TypeSHA256;

    switch (HostPlatform)
    {
    case Platform::Apple:
        recipe.download.packagePlatform = "macos_universal";
        recipe.download.url             = "https://github.com/mstorsjo/llvm-mingw/releases/download/20260324/"
                                          "llvm-mingw-20260324-ucrt-macos-universal.tar.xz";
        recipe.download.expectedHash    = "1834ad45eb1a26c8bf3aa6137bc79db12fa1ef368af3ed0bbfba7c60adbe2fa6";
        recipe.package.packageBaseName  = "llvm-mingw-20260324-ucrt-macos-universal.tar.xz";
        break;
    case Platform::Linux:
        switch (HostInstructionSet)
        {
        case InstructionSet::ARM64:
            recipe.download.packagePlatform = "linux_arm64";
            recipe.download.url             = "https://github.com/mstorsjo/llvm-mingw/releases/download/20260324/"
                                              "llvm-mingw-20260324-ucrt-ubuntu-22.04-aarch64.tar.xz";
            recipe.download.expectedHash    = "d28db713552e9d92699081b573a5b7c543d1d8095ed0d1c15dba184bf6e51440";
            recipe.package.packageBaseName  = "llvm-mingw-20260324-ucrt-ubuntu-22.04-aarch64.tar.xz";
            break;
        case InstructionSet::Intel64:
            recipe.download.packagePlatform = "linux_intel64";
            recipe.download.url             = "https://github.com/mstorsjo/llvm-mingw/releases/download/20260324/"
                                              "llvm-mingw-20260324-ucrt-ubuntu-22.04-x86_64.tar.xz";
            recipe.download.expectedHash    = "f92b02c4f835470deb5ac5fb92ddb458239e80ddff9ce8867155679ee5f57ffc";
            recipe.package.packageBaseName  = "llvm-mingw-20260324-ucrt-ubuntu-22.04-x86_64.tar.xz";
            break;
        case InstructionSet::Intel32:
            return Result::Error(PackageResultCategory, PackageError::InstallerArchitectureUnsupported);
        }
        break;
    case Platform::Windows:
    case Platform::NetBSD:
    case Platform::OpenBSD:
    case Platform::FreeBSD:
    case Platform::Emscripten: return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
    }

    recipe.functions.extractFunction = [](StringView sourceFile, StringView destinationDirectory)
    { return extractTarArchiveFlatteningRoot(sourceFile, destinationDirectory); };

    recipe.functions.testFunction = [](const Download&, const Package& package)
    {
        String  result;
        String  compilerExecutable;
        Process process;
        compilerExecutable = format("{}/bin/x86_64-w64-mingw32-clang++", package.installDirectoryLink);
        SC_TRY(process.exec({compilerExecutable.view(), "--version"}, result).toResult());
        if (process.getExitStatus() != 0)
            return Result::Error(PackageResultCategory, PackageError::ToolProbeFailed);
        if (not StringView(result.view()).containsString("clang version"))
            return Result::Error(PackageResultCategory, PackageError::ToolIdentityMismatch);
        if (not StringView(result.view()).containsString(llvmVersion))
            return Result::Error(PackageResultCategory, PackageError::ToolVersionMismatch);
        return Result(true);
    };

    String x64Compiler      = StringEncoding::Utf8;
    String x64CompilerCpp   = StringEncoding::Utf8;
    String arm64Compiler    = StringEncoding::Utf8;
    String arm64CompilerCpp = StringEncoding::Utf8;
    String archiver         = StringEncoding::Utf8;
    SC_TRY(Path::join(x64Compiler, {"bin", "x86_64-w64-mingw32-clang"}));
    SC_TRY(Path::join(x64CompilerCpp, {"bin", "x86_64-w64-mingw32-clang++"}));
    SC_TRY(Path::join(arm64Compiler, {"bin", "aarch64-w64-mingw32-clang"}));
    SC_TRY(Path::join(arm64CompilerCpp, {"bin", "aarch64-w64-mingw32-clang++"}));
    SC_TRY(Path::join(archiver, {"bin", "llvm-ar"}));
    const PackageReceiptExport exports[] = {
        {PackageExportKind::Tool, PackageExport::LLVMMinGWClang_X86_64, x64Compiler.view()},
        {PackageExportKind::Tool, PackageExport::LLVMMinGWClangXX_X86_64, x64CompilerCpp.view()},
        {PackageExportKind::Tool, PackageExport::LLVMMinGWClangArm64, arm64Compiler.view()},
        {PackageExportKind::Tool, PackageExport::LLVMMinGWClangXXArm64, arm64CompilerCpp.view()},
        {PackageExportKind::Tool, PackageExport::LLVMAr, archiver.view()},
        {PackageExportKind::Capability, PackageCapability::ToolchainWindowsGNUX86_64, x64Compiler.view()},
        {PackageExportKind::Capability, PackageCapability::ToolchainWindowsGNUArm64, arm64Compiler.view()},
    };
    static constexpr StringView phases[] = {
        "resolveLLVMMingwArchive",
        "extractLLVMMingwToolchain",
        "validateLLVMMingwToolchain",
        "writeReceipt",
    };
    recipe.exports = exports;
    recipe.phases  = phases;
    return installPackageRecipe(recipe, package);
}

static constexpr StringView linuxSysrootArchitectureName(InstructionSet architecture)
{
    switch (architecture)
    {
    case InstructionSet::Intel64: return "x86_64"_a8;
    case InstructionSet::ARM64: return "arm64"_a8;
    case InstructionSet::Intel32: return "intel32"_a8;
    }
    Assert::unreachable();
}

static constexpr StringView linuxSysrootAlpineArchitectureName(InstructionSet architecture)
{
    switch (architecture)
    {
    case InstructionSet::Intel64: return "x86_64"_a8;
    case InstructionSet::ARM64: return "aarch64"_a8;
    case InstructionSet::Intel32: return {};
    }
    Assert::unreachable();
}

static Result linuxSysrootPackagePathExists(StringView packageRoot, StringView relativePath)
{
    FileSystem fs;
    SC_TRY(fs.init("."));
    String absolutePath = StringEncoding::Utf8;
    SC_TRY(Path::join(absolutePath, {packageRoot, relativePath}));
    if (not fs.exists(absolutePath.view()))
        return Result::Error(PackageResultCategory, PackageError::PackageLayoutIncomplete);
    return Result(true);
}

static Result repairLinuxGlibcSysrootLayout(StringView packageRoot, InstructionSet architecture)
{
    if (architecture != InstructionSet::Intel64)
    {
        return Result(true);
    }

    FileSystem fs;
    SC_TRY(fs.init("."));

    String loaderDirectory = StringEncoding::Utf8;
    String loaderAlias     = StringEncoding::Utf8;
    SC_TRY(Path::join(loaderDirectory, {packageRoot, "lib64"}));
    SC_TRY(Path::join(loaderAlias, {loaderDirectory.view(), "ld-linux-x86-64.so.2"}));
    SC_TRY(fs.makeDirectoryRecursive(loaderDirectory.view()));
    SC_TRY(fs.removeLinkIfExists(loaderAlias.view()));
    if (not FileSystem::Operations::createSymbolicLink("../lib/x86_64-linux-gnu/ld-linux-x86-64.so.2",
                                                       loaderAlias.view()))
    {
        String targetLoader = StringEncoding::Utf8;
        SC_TRY(Path::join(targetLoader, {packageRoot, "lib", "x86_64-linux-gnu", "ld-linux-x86-64.so.2"}));
        if (fs.existsAndIsFile(targetLoader.view()))
        {
            SC_TRY(fs.copyFile(targetLoader.view(), loaderAlias.view(), FileSystem::CopyFlags().setOverwrite(true)));
        }
    }
    return Result(true);
}

static Result repairLinuxSysrootLayout(StringView packageRoot, const Tools::LinuxSysrootSpec& spec)
{
    if (spec.environment == Tools::LinuxSysrootSpec::Glibc)
    {
        SC_TRY(repairLinuxGlibcSysrootLayout(packageRoot, spec.architecture));
    }
    return Result(true);
}

static Result validateLinuxSysrootPackage(StringView packageRoot, const Tools::LinuxSysrootSpec& spec)
{
    switch (spec.environment)
    {
    case Tools::LinuxSysrootSpec::Glibc:
        if (spec.architecture == InstructionSet::Intel64)
        {
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/include/stdio.h"));
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/lib/x86_64-linux-gnu/Scrt1.o"));
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "lib64/ld-linux-x86-64.so.2"));
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/lib/gcc/x86_64-linux-gnu/11/crtbeginS.o"));
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/lib/gcc/x86_64-linux-gnu/11/libgcc.a"));
        }
        else if (spec.architecture == InstructionSet::ARM64)
        {
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/aarch64-linux-gnu/include/stdio.h"));
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/aarch64-linux-gnu/lib/ld-linux-aarch64.so.1"));
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/lib/gcc-cross/aarch64-linux-gnu/11/crtbeginS.o"));
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/lib/gcc-cross/aarch64-linux-gnu/11/libgcc.a"));
        }
        else
        {
            return Result::Error(PackageResultCategory, PackageError::InstallerArchitectureUnsupported);
        }
        break;
    case Tools::LinuxSysrootSpec::Musl:
        if (spec.architecture == InstructionSet::Intel64)
        {
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "lib/ld-musl-x86_64.so.1"));
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/include/stdio.h"));
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/include/linux/io_uring.h"));
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/lib/crt1.o"));
            SC_TRY(
                linuxSysrootPackagePathExists(packageRoot, "usr/lib/gcc/x86_64-alpine-linux-musl/15.2.0/crtbeginS.o"));
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/lib/gcc/x86_64-alpine-linux-musl/15.2.0/libgcc.a"));
        }
        else if (spec.architecture == InstructionSet::ARM64)
        {
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "lib/ld-musl-aarch64.so.1"));
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/include/stdio.h"));
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/include/linux/io_uring.h"));
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/lib/crt1.o"));
            SC_TRY(
                linuxSysrootPackagePathExists(packageRoot, "usr/lib/gcc/aarch64-alpine-linux-musl/15.2.0/crtbeginS.o"));
            SC_TRY(linuxSysrootPackagePathExists(packageRoot, "usr/lib/gcc/aarch64-alpine-linux-musl/15.2.0/libgcc.a"));
        }
        else
        {
            return Result::Error(PackageResultCategory, PackageError::InstallerArchitectureUnsupported);
        }
        break;
    }
    return Result(true);
}

static Result writeLinuxSysrootReceipt(const Package& package, const Tools::LinuxSysrootSpec& spec, StringView source)
{
    const StringView environment  = spec.environment == Tools::LinuxSysrootSpec::Glibc ? "glibc"_a8 : "musl"_a8;
    const StringView architecture = linuxSysrootArchitectureName(spec.architecture);
    String           packageName  = StringEncoding::Utf8;
    String           capability   = StringEncoding::Utf8;
    String           includeDir   = StringEncoding::Utf8;
    String           libraryDir   = StringEncoding::Utf8;
    SC_TRY(StringBuilder::format(packageName, "linux-sysroot-{}-{}", environment, architecture));
    SC_TRY(StringBuilder::format(capability, "sysroot.linux.{}.{}", environment, architecture));
    if (spec.environment == Tools::LinuxSysrootSpec::Glibc and spec.architecture == InstructionSet::ARM64)
    {
        SC_TRY(includeDir.assign("usr/aarch64-linux-gnu/include"));
        SC_TRY(libraryDir.assign("usr/aarch64-linux-gnu/lib"));
    }
    else
    {
        SC_TRY(includeDir.assign("usr/include"));
        SC_TRY(libraryDir.assign("usr/lib"));
    }
    const PackageReceiptExport exports[] = {
        {PackageExportKind::Sysroot, PackageExport::Sysroot, "."},
        {PackageExportKind::IncludeDir, "sysroot.include", includeDir.view()},
        {PackageExportKind::LibraryDir, "sysroot.lib", libraryDir.view()},
        {PackageExportKind::Capability, capability.view(), "."},
    };
    static constexpr StringView phases[] = {
        "resolveLinuxSysrootPackages",
        "extractLinuxSysrootPackages",
        "repairLinuxSysrootLayout",
        "validateLinuxSysroot",
        "writeReceipt",
    };
    return writeManualPackageReceipt(package, packageName.view(), "system", architecture, source, StringView(), exports,
                                     phases);
}

static Result resolveUbuntuPackagesIndex(StringView downloadsDirectory, StringView indexURL, String& output)
{
    String packageIndexPath = StringEncoding::Utf8;
    SC_TRY(Path::join(packageIndexPath, {downloadsDirectory, "ubuntu-packages.txt"}));
    SC_TRY(downloadGzipTextFile(indexURL, packageIndexPath.view()));

    FileSystem fs;
    SC_TRY(fs.init("."));
    SC_TRY(fs.read(packageIndexPath.view(), output));
    return Result(true);
}

static Result resolveAlpinePackagesIndex(StringView downloadsDirectory, StringView architecture, String& output)
{
    String indexPath = StringEncoding::Utf8;
    String indexURL  = format("https://dl-cdn.alpinelinux.org/alpine/v3.23/main/{}/APKINDEX.tar.gz", architecture);
    SC_TRY(Path::join(indexPath, {downloadsDirectory, "APKINDEX.tar.gz"}));
    SC_TRY(downloadTextFile(indexURL.view(), indexPath.view()));

    Process process;
    String  indexContents = StringEncoding::Utf8;
    SC_TRY(process.exec({"tar", "-xOzf", indexPath.view(), "APKINDEX"}, indexContents));
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::ArchiveExtractionFailed);
    SC_TRY(output.assign(indexContents.view()));
    return Result(true);
}

static Result installLinuxGlibcSysroot(StringView packagesCacheDirectory, StringView packagesInstallDirectory,
                                       const Tools::LinuxSysrootSpec& spec, Package& package)
{
    if (spec.architecture != InstructionSet::Intel64 and spec.architecture != InstructionSet::ARM64)
        return Result::Error(PackageResultCategory, PackageError::InstallerArchitectureUnsupported);
    if (not supportsAutomaticLinuxSysrootInstall())
        return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);

    const StringView targetArchitecture = linuxSysrootArchitectureName(spec.architecture);
    package.packageFullName             = format("linux-sysroot-glibc-{}", targetArchitecture);
    package.packageLocalDirectory = format("{}/linux-sysroot/glibc-{}", packagesCacheDirectory, targetArchitecture);
    package.packageLocalTxt       = format("{}/linux-sysroot/glibc-{}.txt", packagesCacheDirectory, targetArchitecture);
    package.installDirectoryLink  = format("{}/linux-sysroot_glibc_{}", packagesInstallDirectory, targetArchitecture);

    auto finalizePackage = [&](FileSystem& fs) -> Result
    {
        SC_TRY(fs.removeLinkIfExists(package.installDirectoryLink.view()));
        if (not createLink(package.packageLocalDirectory.view(), package.installDirectoryLink.view()))
        {
            if (fs.existsAndIsDirectory(package.installDirectoryLink.view()))
            {
                SC_TRY(fs.removeDirectoriesRecursive(package.installDirectoryLink.view()));
            }
            SC_TRY(fs.copyDirectory(package.packageLocalDirectory.view(), package.installDirectoryLink.view()));
        }
        return Result(true);
    };

    auto testPackage = [&](const Package& installedPackage) -> Result
    {
        SC_TRY(repairLinuxSysrootLayout(installedPackage.installDirectoryLink.view(), spec));
        return validateLinuxSysrootPackage(installedPackage.installDirectoryLink.view(), spec);
    };

    FileSystem fs;
    SC_TRY(fs.init("."));
    SC_TRY(fs.makeDirectoryRecursive(packagesCacheDirectory));
    SC_TRY(fs.makeDirectoryRecursive(packagesInstallDirectory));

    if (fs.existsAndIsDirectory(package.packageLocalDirectory.view()))
    {
        if (repairLinuxSysrootLayout(package.packageLocalDirectory.view(), spec) and finalizePackage(fs) and
            testPackage(package))
        {
            SC_TRY(writeLinuxSysrootReceipt(package, spec, "cached"));
            return Result(true);
        }
    }

    if (fs.existsAndIsDirectory(package.packageLocalDirectory.view()))
    {
        SC_TRY(fs.removeDirectoriesRecursive(package.packageLocalDirectory.view()));
    }
    SC_TRY(fs.makeDirectoryRecursive(package.packageLocalDirectory.view()));

    String downloadsDirectory = StringEncoding::Utf8;
    String downloadsLeaf      = format("glibc-{}", targetArchitecture);
    SC_TRY(
        Path::join(downloadsDirectory, {packagesCacheDirectory, "linux-sysroot", "downloads", downloadsLeaf.view()}));
    SC_TRY(fs.makeDirectoryRecursive(downloadsDirectory.view()));

    const StringView packageBaseURL = spec.architecture == InstructionSet::Intel64
                                          ? "https://archive.ubuntu.com/ubuntu"_a8
                                          : "https://ports.ubuntu.com/ubuntu-ports"_a8;
    const StringView packageIndexURL =
        spec.architecture == InstructionSet::Intel64
            ? "https://archive.ubuntu.com/ubuntu/dists/jammy/main/binary-amd64/Packages.gz"_a8
            : "https://ports.ubuntu.com/ubuntu-ports/dists/jammy/main/binary-arm64/Packages.gz"_a8;

    String packagesIndex = StringEncoding::Utf8;
    SC_TRY(resolveUbuntuPackagesIndex(downloadsDirectory.view(), packageIndexURL, packagesIndex));

    static constexpr StringView x64PackageNames[] = {
        "libc6"_a8,         "libc6-dev"_a8,  "linux-libc-dev"_a8,   "libgcc-s1"_a8,
        "libgcc-11-dev"_a8, "libstdc++6"_a8, "libstdc++-11-dev"_a8,
    };
    static constexpr StringView arm64PackageNames[] = {
        "libc6-arm64-cross"_a8,
        "libc6-dev-arm64-cross"_a8,
        "linux-libc-dev-arm64-cross"_a8,
        "libgcc-s1-arm64-cross"_a8,
        "libgcc-11-dev-arm64-cross"_a8,
        "libstdc++6-arm64-cross"_a8,
        "libstdc++-11-dev-arm64-cross"_a8,
    };

    const Span<const StringView> packageNames = spec.architecture == InstructionSet::Intel64
                                                    ? Span<const StringView>(x64PackageNames)
                                                    : Span<const StringView>(arm64PackageNames);

    String packageTxt      = StringEncoding::Utf8;
    auto   metadataBuilder = StringBuilder::create(packageTxt);
    for (size_t idx = 0; idx < packageNames.sizeInElements(); ++idx)
    {
        UbuntuPackageMetadata metadata;
        SC_TRY(resolveUbuntuPackageMetadata(packagesIndex.view(), packageNames[idx], metadata));

        String packageURL  = StringEncoding::Utf8;
        String packageFile = StringEncoding::Utf8;
        SC_TRY(StringBuilder::format(packageURL, "{}/{}", packageBaseURL, metadata.filename.view()));
        SC_TRY(Path::join(packageFile,
                          {downloadsDirectory.view(), Path::basename(metadata.filename.view(), Path::AsPosix)}));
        SC_TRY(downloadFileHash(packageURL.view(), packageFile.view(), Hashing::TypeSHA256, metadata.sha256.view()));
        SC_TRY(extractDebArchive(packageFile.view(), package.packageLocalDirectory.view()));
        SC_TRY(metadataBuilder.append("SC_PACKAGE_URL_{}={}\n", idx, packageURL.view()));
    }
    metadataBuilder.finalize();

    SC_TRY(repairLinuxSysrootLayout(package.packageLocalDirectory.view(), spec));
    SC_TRY(finalizePackage(fs));
    SC_TRY(testPackage(package));
    SC_TRY(fs.writeString(package.packageLocalTxt.view(), packageTxt.view()));
    SC_TRY(writeLinuxSysrootReceipt(package, spec, packageIndexURL));
    return Result(true);
}

static Result installLinuxMuslSysroot(StringView packagesCacheDirectory, StringView packagesInstallDirectory,
                                      const Tools::LinuxSysrootSpec& spec, Package& package)
{
    if (spec.architecture != InstructionSet::Intel64 and spec.architecture != InstructionSet::ARM64)
        return Result::Error(PackageResultCategory, PackageError::InstallerArchitectureUnsupported);
    if (not supportsAutomaticLinuxSysrootInstall())
        return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);

    const StringView targetArchitecture = linuxSysrootArchitectureName(spec.architecture);
    const StringView alpineArchitecture = linuxSysrootAlpineArchitectureName(spec.architecture);
    package.packageFullName             = format("linux-sysroot-musl-{}", targetArchitecture);
    package.packageLocalDirectory = format("{}/linux-sysroot/musl-{}", packagesCacheDirectory, targetArchitecture);
    package.packageLocalTxt       = format("{}/linux-sysroot/musl-{}.txt", packagesCacheDirectory, targetArchitecture);
    package.installDirectoryLink  = format("{}/linux-sysroot_musl_{}", packagesInstallDirectory, targetArchitecture);

    auto finalizePackage = [&](FileSystem& fs) -> Result
    {
        SC_TRY(fs.removeLinkIfExists(package.installDirectoryLink.view()));
        if (not createLink(package.packageLocalDirectory.view(), package.installDirectoryLink.view()))
        {
            if (fs.existsAndIsDirectory(package.installDirectoryLink.view()))
            {
                SC_TRY(fs.removeDirectoriesRecursive(package.installDirectoryLink.view()));
            }
            SC_TRY(fs.copyDirectory(package.packageLocalDirectory.view(), package.installDirectoryLink.view()));
        }
        return Result(true);
    };

    auto testPackage = [&](const Package& installedPackage) -> Result
    {
        SC_TRY(repairLinuxSysrootLayout(installedPackage.installDirectoryLink.view(), spec));
        return validateLinuxSysrootPackage(installedPackage.installDirectoryLink.view(), spec);
    };

    FileSystem fs;
    SC_TRY(fs.init("."));
    SC_TRY(fs.makeDirectoryRecursive(packagesCacheDirectory));
    SC_TRY(fs.makeDirectoryRecursive(packagesInstallDirectory));

    if (fs.existsAndIsDirectory(package.packageLocalDirectory.view()))
    {
        if (repairLinuxSysrootLayout(package.packageLocalDirectory.view(), spec) and finalizePackage(fs) and
            testPackage(package))
        {
            SC_TRY(writeLinuxSysrootReceipt(package, spec, "cached"));
            return Result(true);
        }
    }

    if (fs.existsAndIsDirectory(package.packageLocalDirectory.view()))
    {
        SC_TRY(fs.removeDirectoriesRecursive(package.packageLocalDirectory.view()));
    }
    SC_TRY(fs.makeDirectoryRecursive(package.packageLocalDirectory.view()));

    String downloadsDirectory = StringEncoding::Utf8;
    String downloadsLeaf      = format("musl-{}", targetArchitecture);
    SC_TRY(
        Path::join(downloadsDirectory, {packagesCacheDirectory, "linux-sysroot", "downloads", downloadsLeaf.view()}));
    SC_TRY(fs.makeDirectoryRecursive(downloadsDirectory.view()));

    String packagesIndex = StringEncoding::Utf8;
    SC_TRY(resolveAlpinePackagesIndex(downloadsDirectory.view(), alpineArchitecture, packagesIndex));

    static constexpr StringView packageNames[] = {
        "musl"_a8, "musl-dev"_a8, "linux-headers"_a8, "libgcc"_a8, "gcc"_a8, "libstdc++"_a8, "libstdc++-dev"_a8,
    };

    String packageBaseURL = format("https://dl-cdn.alpinelinux.org/alpine/v3.23/main/{}", alpineArchitecture);

    String packageTxt      = StringEncoding::Utf8;
    auto   metadataBuilder = StringBuilder::create(packageTxt);
    for (size_t idx = 0; idx < Span<const StringView>(packageNames).sizeInElements(); ++idx)
    {
        AlpinePackageMetadata metadata;
        SC_TRY(resolveAlpinePackageMetadata(packagesIndex.view(), packageNames[idx], metadata));

        String packageURL  = StringEncoding::Utf8;
        String packageFile = StringEncoding::Utf8;
        SC_TRY(StringBuilder::format(packageURL, "{}/{}-{}.apk", packageBaseURL, packageNames[idx],
                                     metadata.version.view()));
        SC_TRY(Path::join(packageFile, {downloadsDirectory.view(), Path::basename(packageURL.view(), Path::AsPosix)}));
        SC_TRY(downloadTextFile(packageURL.view(), packageFile.view()));
        SC_TRY(extractApkArchive(packageFile.view(), package.packageLocalDirectory.view()));
        SC_TRY(metadataBuilder.append("SC_PACKAGE_URL_{}={}\n", idx, packageURL.view()));
    }
    metadataBuilder.finalize();

    SC_TRY(repairLinuxSysrootLayout(package.packageLocalDirectory.view(), spec));
    SC_TRY(finalizePackage(fs));
    SC_TRY(testPackage(package));
    SC_TRY(fs.writeString(package.packageLocalTxt.view(), packageTxt.view()));
    SC_TRY(writeLinuxSysrootReceipt(package, spec, packageBaseURL.view()));
    return Result(true);
}

Result installLinuxSysroot(StringView packagesCacheDirectory, StringView packagesInstallDirectory,
                           const Tools::LinuxSysrootSpec& spec, Package& package)
{
    switch (spec.environment)
    {
    case Tools::LinuxSysrootSpec::Glibc:
        return installLinuxGlibcSysroot(packagesCacheDirectory, packagesInstallDirectory, spec, package);
    case Tools::LinuxSysrootSpec::Musl:
        return installLinuxMuslSysroot(packagesCacheDirectory, packagesInstallDirectory, spec, package);
    }
    Assert::unreachable();
}

Result installLinuxWineRunner(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package)
{
#if SC_PLATFORM_LINUX
    static constexpr StringView libunwindURL =
        "https://archive.ubuntu.com/ubuntu/pool/main/libu/libunwind/libunwind8_1.6.2-3build1_amd64.deb";
    static constexpr StringView libunwindHash = "658977d18976149b75391850ba0ccacaf7bde3201f0284189da50cd634334d17";
    static constexpr StringView wineBinaryURL =
        "https://dl.winehq.org/wine-builds/ubuntu/pool/main/w/wine/wine-stable-amd64_11.0.0.0~noble-1_amd64.deb";
    static constexpr StringView wineBinaryHash = "6cb835e2171b5572b17f1c06729735c2c7e40178239d7fa6c29ef14bd9b40d16";
    static constexpr StringView wineSupportURL =
        "https://dl.winehq.org/wine-builds/ubuntu/pool/main/w/wine/wine-stable_11.0.0.0~noble-1_amd64.deb";
    static constexpr StringView wineSupportHash = "04e7b4b995262c734019099d93277d8f219f7d180ebb65b5ccb3df7f97be1078";

    switch (HostPlatform)
    {
    case Platform::Linux: break;
    case Platform::Apple:
    case Platform::Windows:
    case Platform::NetBSD:
    case Platform::OpenBSD:
    case Platform::FreeBSD:
    case Platform::Emscripten: return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
    }
    if (not isArm64HostInstructionSet())
        return Result::Error(PackageResultCategory, PackageError::InstallerArchitectureUnsupported);

    package.packageFullName       = "wine-stable-linux-arm64-box64";
    package.packageLocalDirectory = format("{}/wine-stable/linux-arm64-box64", packagesCacheDirectory);
    package.packageLocalTxt       = format("{}/wine-stable/linux-arm64-box64.txt", packagesCacheDirectory);
    package.installDirectoryLink  = format("{}/wine-stable_linux_arm64_box64", packagesInstallDirectory);

    auto finalizePackage = [&](FileSystem& fs) -> Result
    {
        SC_TRY(fs.removeLinkIfExists(package.installDirectoryLink.view()));
        if (not createLink(package.packageLocalDirectory.view(), package.installDirectoryLink.view()))
        {
            if (fs.existsAndIsDirectory(package.installDirectoryLink.view()))
            {
                SC_TRY(fs.removeDirectoriesRecursive(package.installDirectoryLink.view()));
            }
            SC_TRY(fs.copyDirectory(package.packageLocalDirectory.view(), package.installDirectoryLink.view()));
        }
        return Result(true);
    };

    auto testPackage = [&](const Package& installedPackage) -> Result
    {
        String executable = StringEncoding::Utf8;
        String version    = StringEncoding::Utf8;
        SC_TRY(Path::join(executable, {installedPackage.installDirectoryLink.view(), "bin", "wine"}));
        Process process;
        SC_TRY(process.exec({executable.view(), "--version"}, version).toResult());
        if (process.getExitStatus() != 0)
            return Result::Error(PackageResultCategory, PackageError::RunnerProbeFailed);
        if (not StringView(version.view()).containsString("wine-11.0"))
            return Result::Error(PackageResultCategory, PackageError::RunnerVersionMismatch);
        return Result(true);
    };

    FileSystem fs;
    SC_TRY(fs.init("."));
    SC_TRY(fs.makeDirectoryRecursive(packagesCacheDirectory));
    SC_TRY(fs.makeDirectoryRecursive(packagesInstallDirectory));

    if (fs.existsAndIsDirectory(package.packageLocalDirectory.view()))
    {
        SC_TRY(writeLinuxBox64WineScript(package.packageLocalDirectory.view(), "wine", "wine"));
        SC_TRY(writeLinuxBox64WineScript(package.packageLocalDirectory.view(), "wineconsole", "wineconsole"));
        SC_TRY(finalizePackage(fs));
        if (testPackage(package))
        {
            return Result(true);
        }
    }

    if (fs.existsAndIsDirectory(package.packageLocalDirectory.view()))
    {
        SC_TRY(fs.removeDirectoriesRecursive(package.packageLocalDirectory.view()));
    }
    SC_TRY(fs.makeDirectoryRecursive(package.packageLocalDirectory.view()));

    String downloadsDirectory = StringEncoding::Utf8;
    SC_TRY(Path::join(downloadsDirectory, {packagesCacheDirectory, "wine-stable", "downloads"}));
    SC_TRY(fs.makeDirectoryRecursive(downloadsDirectory.view()));

    LinuxBox64PackageMetadata box64Package;
    SC_TRY(resolveLinuxBox64PackageMetadata(downloadsDirectory.view(), box64Package));

    String box64Deb       = StringEncoding::Utf8;
    String libunwindDeb   = StringEncoding::Utf8;
    String wineBinaryDeb  = StringEncoding::Utf8;
    String wineSupportDeb = StringEncoding::Utf8;
    String box64Filename  = StringEncoding::Utf8;
    SC_TRY(StringBuilder::format(box64Filename, "box64-generic-arm_{}_arm64.deb", box64Package.version.view()));
    SC_TRY(Path::join(box64Deb, {downloadsDirectory.view(), box64Filename.view()}));
    SC_TRY(Path::join(libunwindDeb, {downloadsDirectory.view(), "libunwind8_1.6.2-3build1_amd64.deb"}));
    SC_TRY(Path::join(wineBinaryDeb, {downloadsDirectory.view(), "wine-stable-amd64_11.0.0.0~noble-1_amd64.deb"}));
    SC_TRY(Path::join(wineSupportDeb, {downloadsDirectory.view(), "wine-stable_11.0.0.0~noble-1_amd64.deb"}));

    SC_TRY(downloadFileHash(box64Package.url.view(), box64Deb.view(), Hashing::TypeSHA256, box64Package.sha256.view()));
    SC_TRY(downloadFileHash(libunwindURL, libunwindDeb.view(), Hashing::TypeSHA256, libunwindHash));
    SC_TRY(downloadFileHash(wineBinaryURL, wineBinaryDeb.view(), Hashing::TypeSHA256, wineBinaryHash));
    SC_TRY(downloadFileHash(wineSupportURL, wineSupportDeb.view(), Hashing::TypeSHA256, wineSupportHash));

    String box64Root    = StringEncoding::Utf8;
    String amd64LibRoot = StringEncoding::Utf8;
    String wineRoot     = StringEncoding::Utf8;
    SC_TRY(Path::join(box64Root, {package.packageLocalDirectory.view(), "box64"}));
    SC_TRY(Path::join(amd64LibRoot, {package.packageLocalDirectory.view(), "amd64-libs"}));
    SC_TRY(Path::join(wineRoot, {package.packageLocalDirectory.view(), "wine"}));
    SC_TRY(fs.makeDirectoryRecursive(box64Root.view()));
    SC_TRY(fs.makeDirectoryRecursive(amd64LibRoot.view()));
    SC_TRY(fs.makeDirectoryRecursive(wineRoot.view()));

    SC_TRY(extractDebArchive(box64Deb.view(), box64Root.view()));
    SC_TRY(extractDebArchive(libunwindDeb.view(), amd64LibRoot.view()));
    SC_TRY(extractDebArchive(wineBinaryDeb.view(), wineRoot.view()));
    SC_TRY(extractDebArchive(wineSupportDeb.view(), wineRoot.view()));

    SC_TRY(writeLinuxBox64WineScript(package.packageLocalDirectory.view(), "wine", "wine"));
    SC_TRY(writeLinuxBox64WineScript(package.packageLocalDirectory.view(), "wineconsole", "wineconsole"));

    SC_TRY(finalizePackage(fs));
    SC_TRY(testPackage(package));

    String packageTxt = StringEncoding::Utf8;
    auto   builder    = StringBuilder::create(packageTxt);
    SC_TRY(builder.append("SC_PACKAGE_URL={}\n", wineBinaryURL));
    SC_TRY(builder.append("SC_PACKAGE_URL_EXTRA={}\n", wineSupportURL));
    SC_TRY(builder.append("SC_PACKAGE_URL_BOX64={}\n", box64Package.url.view()));
    SC_TRY(builder.append("SC_PACKAGE_URL_LIBUNWIND={}\n", libunwindURL));
    builder.finalize();
    SC_TRY(fs.writeString(package.packageLocalTxt.view(), packageTxt.view()));
    const PackageReceiptExport exports[] = {
        {PackageExportKind::Runner, PackageExport::RunnerWine, "bin/wine"},
        {PackageExportKind::Capability, PackageCapability::RunnerWine, "bin/wine"},
    };
    static constexpr StringView phases[] = {
        "resolveLinuxWinePackages",
        "repairLinuxWineRunner",
        "validateWineRunner",
        "writeReceipt",
    };
    SC_TRY(writeManualPackageReceipt(package, "wine-stable", "system", "linux", wineBinaryURL, {}, exports, phases));

    return Result(true);
#else
    (void)packagesCacheDirectory;
    (void)packagesInstallDirectory;
    (void)package;
    return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
#endif
}

Result installLinuxNativeArm64WineRunner(StringView packagesCacheDirectory, StringView packagesInstallDirectory,
                                         Package& package)
{
#if SC_PLATFORM_LINUX
    static constexpr StringView wineURL    = "http://launchpadlibrarian.net/590592808/wine_6.0.3~repack-1_all.deb";
    static constexpr StringView wineHash   = "1d940593266e346700a0951b71808b2cc2a7a472c4bf00641fae26a39bb756cb";
    static constexpr StringView wine64URL  = "http://launchpadlibrarian.net/590597908/wine64_6.0.3~repack-1_arm64.deb";
    static constexpr StringView wine64Hash = "f064a30541673cf2f98e45cdc13dce56ca3c253267177af7e5aa5d4b724c6164";
    static constexpr StringView wine64PreloaderURL =
        "http://launchpadlibrarian.net/590597906/wine64-preloader_6.0.3~repack-1_arm64.deb";
    static constexpr StringView wine64PreloaderHash =
        "6c9feb4f657d1758e851708865ecbcef1cd171bf20c6f5165614b003cc1330bb";
    static constexpr StringView libwineURL = "http://launchpadlibrarian.net/590597905/libwine_6.0.3~repack-1_arm64.deb";
    static constexpr StringView libwineHash = "f66d74708c57f6f168400932e50ab3699161aa92d17e437154c755d775ad76c1";
    static constexpr StringView fontsWineURL =
        "http://launchpadlibrarian.net/590592798/fonts-wine_6.0.3~repack-1_all.deb";
    static constexpr StringView fontsWineHash = "9c14ea5e3cdaf1253165cfad3293c217620bd179c783b05426878c22cb221873";

    switch (HostPlatform)
    {
    case Platform::Linux: break;
    case Platform::Apple:
    case Platform::Windows:
    case Platform::NetBSD:
    case Platform::OpenBSD:
    case Platform::FreeBSD:
    case Platform::Emscripten: return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
    }
    if (not isArm64HostInstructionSet())
        return Result::Error(PackageResultCategory, PackageError::InstallerArchitectureUnsupported);

    package.packageFullName       = "wine-stable-linux-arm64-native";
    package.packageLocalDirectory = format("{}/wine-stable/linux-arm64-native", packagesCacheDirectory);
    package.packageLocalTxt       = format("{}/wine-stable/linux-arm64-native.txt", packagesCacheDirectory);
    package.installDirectoryLink  = format("{}/wine-stable_linux_arm64_native", packagesInstallDirectory);

    auto finalizePackage = [&](FileSystem& fs) -> Result
    {
        SC_TRY(fs.removeLinkIfExists(package.installDirectoryLink.view()));
        if (not createLink(package.packageLocalDirectory.view(), package.installDirectoryLink.view()))
        {
            if (fs.existsAndIsDirectory(package.installDirectoryLink.view()))
            {
                SC_TRY(fs.removeDirectoriesRecursive(package.installDirectoryLink.view()));
            }
            SC_TRY(fs.copyDirectory(package.packageLocalDirectory.view(), package.installDirectoryLink.view()));
        }
        return Result(true);
    };

    auto testPackage = [&](const Package& installedPackage) -> Result
    {
        String executable = StringEncoding::Utf8;
        String version    = StringEncoding::Utf8;
        SC_TRY(Path::join(executable, {installedPackage.installDirectoryLink.view(), "bin", "wine"}));
        Process process;
        SC_TRY(process.exec({executable.view(), "--version"}, version).toResult());
        if (process.getExitStatus() != 0)
            return Result::Error(PackageResultCategory, PackageError::RunnerProbeFailed);
        if (not StringView(version.view()).containsString("wine-6.0"))
            return Result::Error(PackageResultCategory, PackageError::RunnerVersionMismatch);
        return Result(true);
    };

    FileSystem fs;
    SC_TRY(fs.init("."));
    SC_TRY(fs.makeDirectoryRecursive(packagesCacheDirectory));
    SC_TRY(fs.makeDirectoryRecursive(packagesInstallDirectory));

    if (fs.existsAndIsDirectory(package.packageLocalDirectory.view()))
    {
        if (repairLinuxNativeWineRunnerLayout(package.packageLocalDirectory.view()) and finalizePackage(fs) and
            testPackage(package))
        {
            return Result(true);
        }
    }

    if (fs.existsAndIsDirectory(package.packageLocalDirectory.view()))
    {
        SC_TRY(fs.removeDirectoriesRecursive(package.packageLocalDirectory.view()));
    }
    SC_TRY(fs.makeDirectoryRecursive(package.packageLocalDirectory.view()));

    String downloadsDirectory = StringEncoding::Utf8;
    String extractRoot        = StringEncoding::Utf8;
    SC_TRY(Path::join(downloadsDirectory, {packagesCacheDirectory, "wine-stable", "downloads"}));
    SC_TRY(Path::join(extractRoot, {package.packageLocalDirectory.view(), "root"}));
    SC_TRY(fs.makeDirectoryRecursive(downloadsDirectory.view()));
    SC_TRY(fs.makeDirectoryRecursive(extractRoot.view()));

    String wineDeb            = StringEncoding::Utf8;
    String wine64Deb          = StringEncoding::Utf8;
    String wine64PreloaderDeb = StringEncoding::Utf8;
    String libwineDeb         = StringEncoding::Utf8;
    String fontsWineDeb       = StringEncoding::Utf8;
    SC_TRY(Path::join(wineDeb, {downloadsDirectory.view(), "wine_6.0.3~repack-1_all.deb"}));
    SC_TRY(Path::join(wine64Deb, {downloadsDirectory.view(), "wine64_6.0.3~repack-1_arm64.deb"}));
    SC_TRY(Path::join(wine64PreloaderDeb, {downloadsDirectory.view(), "wine64-preloader_6.0.3~repack-1_arm64.deb"}));
    SC_TRY(Path::join(libwineDeb, {downloadsDirectory.view(), "libwine_6.0.3~repack-1_arm64.deb"}));
    SC_TRY(Path::join(fontsWineDeb, {downloadsDirectory.view(), "fonts-wine_6.0.3~repack-1_all.deb"}));

    SC_TRY(downloadFileHash(wineURL, wineDeb.view(), Hashing::TypeSHA256, wineHash));
    SC_TRY(downloadFileHash(wine64URL, wine64Deb.view(), Hashing::TypeSHA256, wine64Hash));
    SC_TRY(downloadFileHash(wine64PreloaderURL, wine64PreloaderDeb.view(), Hashing::TypeSHA256, wine64PreloaderHash));
    SC_TRY(downloadFileHash(libwineURL, libwineDeb.view(), Hashing::TypeSHA256, libwineHash));
    SC_TRY(downloadFileHash(fontsWineURL, fontsWineDeb.view(), Hashing::TypeSHA256, fontsWineHash));

    SC_TRY(extractDebArchive(wineDeb.view(), extractRoot.view()));
    SC_TRY(extractDebArchive(wine64Deb.view(), extractRoot.view()));
    SC_TRY(extractDebArchive(wine64PreloaderDeb.view(), extractRoot.view()));
    SC_TRY(extractDebArchive(libwineDeb.view(), extractRoot.view()));
    SC_TRY(extractDebArchive(fontsWineDeb.view(), extractRoot.view()));
    SC_TRY(repairLinuxNativeWineRunnerLayout(package.packageLocalDirectory.view()));

    SC_TRY(finalizePackage(fs));
    SC_TRY(testPackage(package));

    String packageTxt = StringEncoding::Utf8;
    auto   builder    = StringBuilder::create(packageTxt);
    SC_TRY(builder.append("SC_PACKAGE_URL={}\n", wine64URL));
    SC_TRY(builder.append("SC_PACKAGE_URL_EXTRA={}\n", wineURL));
    SC_TRY(builder.append("SC_PACKAGE_URL_EXTRA2={}\n", wine64PreloaderURL));
    SC_TRY(builder.append("SC_PACKAGE_URL_EXTRA3={}\n", libwineURL));
    SC_TRY(builder.append("SC_PACKAGE_URL_EXTRA4={}\n", fontsWineURL));
    builder.finalize();
    SC_TRY(fs.writeString(package.packageLocalTxt.view(), packageTxt.view()));
    const PackageReceiptExport exports[] = {
        {PackageExportKind::Runner, PackageExport::RunnerWine, "bin/wine"},
        {PackageExportKind::Capability, PackageCapability::RunnerWine, "bin/wine"},
    };
    static constexpr StringView phases[] = {
        "resolveLinuxArm64WinePackages",
        "repairLinuxWineRunner",
        "validateWineRunner",
        "writeReceipt",
    };
    SC_TRY(writeManualPackageReceipt(package, "wine-stable", "6.0.3", "linux_arm64_native", wine64URL, {}, exports,
                                     phases));

    return Result(true);
#else
    (void)packagesCacheDirectory;
    (void)packagesInstallDirectory;
    (void)package;
    return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
#endif
}

Result installWineStableRunner(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package)
{
    static constexpr StringView packageVersion = "11.0";
    static constexpr StringView packageURL =
        "https://github.com/Gcenx/macOS_Wine_builds/releases/download/11.0/wine-stable-11.0-osx64.tar.xz";
    static constexpr StringView packageHash = "573d43fc4618521148d98ad9c74e63387831827395c014925fdfdc52fe55cb5a";

    switch (HostPlatform)
    {
    case Platform::Apple: break;
    case Platform::Linux: return installLinuxWineRunner(packagesCacheDirectory, packagesInstallDirectory, package);
    case Platform::Windows:
    case Platform::NetBSD:
    case Platform::OpenBSD:
    case Platform::FreeBSD:
    case Platform::Emscripten: return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
    }

    Download download;
    download.packagesCacheDirectory   = packagesCacheDirectory;
    download.packagesInstallDirectory = packagesInstallDirectory;
    download.packageName              = "wine-stable";
    download.packageVersion           = packageVersion;
    download.packagePlatform          = "macos_universal";
    download.url                      = packageURL;
    download.expectedHash             = packageHash;
    download.hashType                 = Hashing::TypeSHA256;
    package.packageBaseName           = "wine-stable-11.0-osx64.tar.xz";

    CustomFunctions functions;
    functions.testFunction = [](const Download&, const Package& package)
    {
        String executable = StringEncoding::Utf8;
        String version    = StringEncoding::Utf8;
        SC_TRY(StringBuilder::format(executable, "{}/Wine Stable.app/Contents/Resources/wine/bin/wine",
                                     package.installDirectoryLink));

        Process process;
        SC_TRY(process.exec({executable.view(), "--version"}, version).toResult());
        if (process.getExitStatus() != 0)
            return Result::Error(PackageResultCategory, PackageError::RunnerProbeFailed);
        if (not StringView(version.view()).containsString("wine-11.0"))
            return Result::Error(PackageResultCategory, PackageError::RunnerVersionMismatch);
        return Result(true);
    };

    SC_TRY(packageInstall(download, package, functions));
    const PackageReceiptExport exports[] = {
        {PackageExportKind::Runner, PackageExport::RunnerWine, "Wine Stable.app/Contents/Resources/wine/bin/wine"},
        {PackageExportKind::Capability, PackageCapability::RunnerWine,
         "Wine Stable.app/Contents/Resources/wine/bin/wine"},
    };
    static constexpr StringView phases[] = {
        "extractWineStableRunner",
        "validateWineRunner",
        "writeReceipt",
    };
    SC_TRY(writeDownloadPackageReceipt(download, package, exports, phases));
    return Result(true);
}

Result installMSVCToolchain(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package,
                            StringView importDirectory, StringView wineExecutableOverride)
{
    switch (HostPlatform)
    {
    case Platform::NetBSD:
    case Platform::OpenBSD:
    case Platform::FreeBSD: return Result::Error(PackageResultCategory, PackageError::InstallerHostUnsupported);
    default: break;
    }

    package.packageFullName       = format("msvc-portable-{}", HostPlatform == Platform::Apple   ? "macos"
                                                               : HostPlatform == Platform::Linux ? "linux"
                                                                                                 : "host");
    package.packageLocalDirectory = format("{}/msvc/{}", packagesCacheDirectory, portableMSVCCacheLeafName());
    package.packageLocalTxt       = format("{}/msvc/{}.txt", packagesCacheDirectory, portableMSVCCacheLeafName());
    package.installDirectoryLink  = format("{}/msvc_{}", packagesInstallDirectory,
                                          HostPlatform == Platform::Apple   ? "macos"
                                           : HostPlatform == Platform::Linux ? "linux"
                                                                             : "host");

    String resolvedImportDirectory = StringEncoding::Utf8;
    if (not importDirectory.isEmpty())
    {
        SC_TRY(resolvedImportDirectory.assign(importDirectory));
    }
    else
    {
        bool hasImportedDirectory = false;
        SC_TRY(readEnvironmentVariable("SC_MSVC_IMPORT_DIRECTORY", resolvedImportDirectory, hasImportedDirectory));
    }

    String resolvedWine = StringEncoding::Utf8;
    SC_TRY(resolveMSVCWineExecutable(packagesCacheDirectory, packagesInstallDirectory, wineExecutableOverride,
                                     resolvedWine));

    FileSystem fs;
    SC_TRY(fs.init("."));
    SC_TRY(fs.makeDirectoryRecursive(packagesCacheDirectory));
    SC_TRY(fs.makeDirectoryRecursive(packagesInstallDirectory));

    bool needsInstall = true;
    if (fs.existsAndIsDirectory(package.packageLocalDirectory.view()))
    {
        if (repairMSVCPackageLayout(package.packageLocalDirectory.view(), resolvedWine.view()))
        {
            SC_TRY(finalizeInstalledPackage(package));
            String packageWinePrefix = StringEncoding::Utf8;
            SC_TRY(Path::join(packageWinePrefix, {package.installDirectoryLink.view(), ".wine-prefix"}));
            if (fs.existsAndIsDirectory(packageWinePrefix.view()))
            {
                SC_TRY(prepareMSVCWinePrefixHeadless(resolvedWine.view(), packageWinePrefix.view()));
            }
            if (testMSVCToolchain(package))
            {
                needsInstall = false;
            }
        }
    }

    if (needsInstall)
    {
        if (fs.existsAndIsDirectory(package.packageLocalDirectory.view()))
        {
            SC_TRY(fs.removeDirectoriesRecursive(package.packageLocalDirectory.view()));
        }

        auto installPortableMSVC = [&]() -> Result
        {
            if (not resolvedImportDirectory.isEmpty())
            {
                SC_TRY(fs.makeDirectoryRecursive(Path::dirname(package.packageLocalDirectory.view(), Path::AsNative)));
                Process copyProcess;
                SC_TRY(copyProcess.exec(
                    {"cp", "-R", resolvedImportDirectory.view(), package.packageLocalDirectory.view()}));
                if (copyProcess.getExitStatus() != 0)
                    return Result::Error(PackageResultCategory, PackageError::PackageCopyFailed);
                SC_TRY(repairMSVCPackageLayout(package.packageLocalDirectory.view(), resolvedWine.view()));
            }
            else
            {
                String downloaderScript = StringEncoding::Utf8;
                SC_TRY(resolveToolSupportPath("PortableMSVCDownloader.py", downloaderScript));

                String downloadCache = StringEncoding::Utf8;
                String winePrefix    = StringEncoding::Utf8;
                SC_TRY(Path::join(downloadCache, {packagesCacheDirectory, "msvc", "downloads"}));
                SC_TRY(Path::join(winePrefix, {packagesCacheDirectory, "msvc", "wine-prefix"}));
                SC_TRY(fs.makeDirectoryRecursive(downloadCache.view()));
                SC_TRY(fs.makeDirectoryRecursive(winePrefix.view()));

                Process process;
                SC_TRY(process.exec({"python3", downloaderScript.view(), "--dest", package.packageLocalDirectory.view(),
                                     "--cache-dir", downloadCache.view(), "--wine", resolvedWine.view(),
                                     "--wine-prefix", winePrefix.view(), "--accept-license"}));
                if (process.getExitStatus() != 0)
                    return Result::Error(PackageResultCategory, PackageError::PackageDownloadFailed);

                String packageWinePrefix = StringEncoding::Utf8;
                SC_TRY(Path::join(packageWinePrefix, {package.packageLocalDirectory.view(), ".wine-prefix"}));
                if (fs.existsAndIsDirectory(packageWinePrefix.view()))
                {
                    SC_TRY(fs.removeDirectoriesRecursive(packageWinePrefix.view()));
                }
                Process copyPrefixProcess;
                SC_TRY(copyPrefixProcess.exec({"cp", "-R", winePrefix.view(), packageWinePrefix.view()}));
                if (copyPrefixProcess.getExitStatus() != 0)
                    return Result::Error(PackageResultCategory, PackageError::PackageSetupFailed);
            }

            SC_TRY(writeMSVCWrapperScripts(package.packageLocalDirectory.view()));
            SC_TRY(finalizeInstalledPackage(package));
            String packageWinePrefix = StringEncoding::Utf8;
            SC_TRY(Path::join(packageWinePrefix, {package.installDirectoryLink.view(), ".wine-prefix"}));
            if (fs.existsAndIsDirectory(packageWinePrefix.view()))
            {
                SC_TRY(prepareMSVCWinePrefixHeadless(resolvedWine.view(), packageWinePrefix.view()));
            }
            SC_TRY(testMSVCToolchain(package));
            return Result(true);
        };

        const Result installResult = installPortableMSVC();
        if (not installResult)
        {
            SC_TRY(removePackageInstallLink(fs, package));
            if (fs.existsAndIsDirectory(package.packageLocalDirectory.view()))
            {
                SC_TRY(fs.removeDirectoriesRecursive(package.packageLocalDirectory.view()));
            }
            return installResult;
        }

        String packageTxt = StringEncoding::Utf8;
        auto   builder    = StringBuilder::create(packageTxt);
        if (not resolvedImportDirectory.isEmpty())
        {
            SC_TRY(builder.append("SC_PACKAGE_URL=import:{}\n", resolvedImportDirectory.view()));
        }
        else
        {
            SC_TRY(builder.append("SC_PACKAGE_URL=https://aka.ms/vs/17/release/channel\n"));
        }
        SC_TRY(builder.append("SC_PACKAGE_WINE={}\n", resolvedWine.view()));
        builder.finalize();
        SC_TRY(fs.makeDirectoryRecursive(Path::dirname(package.packageLocalTxt.view(), Path::AsNative)));
        SC_TRY(fs.writeString(package.packageLocalTxt.view(), packageTxt.view()));
    }

    const PackageReceiptExport exports[] = {
        {PackageExportKind::Tool, PackageExport::MSVCClX64, "bin/x64/cl"},
        {PackageExportKind::Tool, PackageExport::MSVCLinkX64, "bin/x64/link"},
        {PackageExportKind::Tool, PackageExport::MSVCLibX64, "bin/x64/lib"},
        {PackageExportKind::Tool, PackageExport::MSVCClArm64, "bin/arm64/cl"},
        {PackageExportKind::Tool, PackageExport::MSVCLinkArm64, "bin/arm64/link"},
        {PackageExportKind::Tool, PackageExport::MSVCLibArm64, "bin/arm64/lib"},
        {PackageExportKind::Capability, PackageCapability::ToolchainWindowsMSVCX64, "bin/x64/cl"},
        {PackageExportKind::Capability, PackageCapability::ToolchainWindowsMSVCArm64, "bin/arm64/cl"},
    };
    static constexpr StringView phases[] = {
        "fetchPortableMSVC", "repairMSVCLayout", "prepareMSVCWinePrefix", "validateMSVCLayout", "writeReceipt",
    };
    String source = StringEncoding::Utf8;
    if (not resolvedImportDirectory.isEmpty())
    {
        SC_TRY(StringBuilder::format(source, "import:{}", resolvedImportDirectory.view()));
    }
    else
    {
        SC_TRY(source.assign("https://aka.ms/vs/17/release/channel"));
    }
    SC_TRY(writeManualPackageReceipt(package, "msvc", "portable", package.packageFullName.view(), source.view(),
                                     StringView(), exports, phases));
    return Result(true);
}
