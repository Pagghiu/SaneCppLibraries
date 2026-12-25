// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "SC-package/BuiltinCatalog.h"
#include "SC-package/PackageManager.h"
#include "Tools.h"

#include "../Libraries/Common/Function.h"
#include "../Libraries/Common/PlatformType.h"
#include "../Libraries/File/File.h"
#include "../Libraries/FileSystem/FileSystem.h"
#include "../Libraries/Hashing/Hashing.h"
#include "../Libraries/Process/Process.h"
#include "../Libraries/Strings/Console.h"
#include "../Libraries/Strings/Path.h"
#include "../Libraries/Strings/StringBuilder.h"

namespace SC
{
namespace Tools
{
// Package Git commands use the native Git executable. Fil-C runtime libraries
// belong to this process and can shadow Git's native dependencies.
[[nodiscard]] inline Result configurePackageGitProcess(Process& process)
{
#if SC_COMPILER_FILC
    return process.setEnvironment("LD_LIBRARY_PATH", "").toResult();
#else
    (void)process;
    return Result(true);
#endif
}

[[nodiscard]] inline Result createLink(StringView sourceFileOrDirectory, StringView linkFile)
{
    FileSystem fs;
    SC_TRY(fs.init("."));
    return fs.createSymbolicLink(sourceFileOrDirectory, linkFile);
}

[[nodiscard]] inline Result removeQuarantineAttribute(StringView directory)
{
    Process process;
    switch (HostPlatform)
    {
    case Platform::Apple:
        SC_TRY(process.exec({"xattr", "-r", "-d", "com.apple.quarantine", directory}));
        if (process.getExitStatus() != 0)
            return Result::Error(PackageResultCategory, PackageError::HostCommandFailed);
        break;
    case Platform::Linux:
    case Platform::NetBSD:
    case Platform::OpenBSD:
    case Platform::FreeBSD:
    case Platform::Windows:
    case Platform::Emscripten:
        // Nothing to do
        break;
    }
    return Result(true);
}

[[nodiscard]] inline StringView packageHashName(Hashing::Type hashType)
{
    switch (hashType)
    {
    case Hashing::TypeMD5: return "md5";
    case Hashing::TypeSHA1: return "sha1";
    case Hashing::TypeSHA256: return "sha256";
    }
    Assert::unreachable();
}

[[nodiscard]] inline Result checkFileHash(StringView fileName, Hashing::Type hashType, StringView wantedHash)
{
    FileDescriptor fd;
    SC_TRY(fd.open(fileName, FileOpen::Read));
    Hashing hashing;
    SC_TRY(hashing.setType(hashType));
    for (;;)
    {
        uint8_t       data[4096];
        Span<uint8_t> actuallyRead;
        SC_TRY(fd.read({data, sizeof(data)}, actuallyRead));
        if (actuallyRead.sizeInBytes() > 0)
        {
            SC_TRY(hashing.add(actuallyRead));
        }
        else
        {
            SC_TRY(fd.close());
            Hashing::Result res;
            SC_TRY(hashing.getHash(res));
            SmallString<64> result;
            SC_TRY(StringBuilder::create(result).appendHex(res.toBytesSpan(), StringBuilder::AppendHexCase::LowerCase));
            if (result.view() != wantedHash)
                return Result::Error(PackageResultCategory, PackageError::SourceHashMismatch);
            return Result(true);
        }
    }
}

[[nodiscard]] inline Result downloadFileHash(StringView remoteURL, StringView localFile, Hashing::Type hashType,
                                             StringView expectedHash)
{
    FileSystem fs;
    SC_TRY(fs.init("."));
    if (not fs.existsAndIsFile(localFile) or not checkFileHash(localFile, hashType, expectedHash))
    {
        Process process;
        String  output;
        Result  res = process.exec({"curl", "-L", "-o", localFile, remoteURL}, output);
        if (res)
        {
            if (process.getExitStatus() != 0)
                return Result::Error(PackageResultCategory, PackageError::PackageDownloadFailed);
        }
        Process process2;
        if (not res)
        {
            res = process2.exec({"wget", "-O", localFile, remoteURL}, output);
            if (res)
            {
                if (process2.getExitStatus() != 0)
                    return Result::Error(PackageResultCategory, PackageError::PackageDownloadFailed);
            }
        }
#if SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD
        if (not res)
        {
            Process nativeDownload;
#if SC_PLATFORM_NETBSD
            res = nativeDownload.exec({"ftp", "-V", "-o", localFile, remoteURL}, output);
#else
            res = nativeDownload.exec({"fetch", "-q", "-o", localFile, remoteURL}, output);
#endif
            if (res and nativeDownload.getExitStatus() != 0)
                return Result::Error(PackageResultCategory, PackageError::PackageDownloadFailed);
        }
#endif
        if (not res)
        {
            return Result::Error(PackageResultCategory, PackageError::HostCommandUnavailable);
        }
        SC_TRY(checkFileHash(localFile, hashType, expectedHash));
    }
    return Result(true);
}

[[nodiscard]] inline Result readFileIntoString(StringSpan path, String& output)
{
    FileDescriptor file;
    SC_TRY(file.open(path, FileOpen::Read));
    return file.readUntilEOF(output);
}

[[nodiscard]] inline Result packageMetadataMatches(const Download& download, const Package& package, bool& matches)
{
    matches = false;
    if (download.isGitClone)
    {
        matches = true;
        return Result(true);
    }

    FileSystem fs;
    SC_TRY(fs.init("."));
    if (not fs.existsAndIsFile(package.packageLocalTxt.view()))
    {
        return Result(true);
    }

    String metadata;
    SC_TRY(readFileIntoString(package.packageLocalTxt.view(), metadata));
    StringView metadataView = metadata.view();

    // Old sidecars are MD5-only and should trigger a fresh install.
    if (metadataView.containsString("SC_PACKAGE_MD5="))
    {
        return Result(true);
    }

    StringView          urlValue;
    StringView          hashValue;
    StringViewTokenizer lines(metadataView);
    while (lines.tokenizeNextLine())
    {
        StringView line = lines.component.trimWhiteSpaces();
        if (line.startsWith("SC_PACKAGE_URL="))
        {
            SC_TRY(line.splitAfter("SC_PACKAGE_URL=", urlValue));
        }
        else if (line.startsWith("SC_PACKAGE_HASH="))
        {
            SC_TRY(line.splitAfter("SC_PACKAGE_HASH=", hashValue));
        }
    }

    if (urlValue != download.url.view())
    {
        return Result(true);
    }

    if (download.expectedHash.isEmpty())
    {
        matches = hashValue.isEmpty();
        return Result(true);
    }

    SmallString<80> expectedMetadataHash;
    auto            builder = StringBuilder::create(expectedMetadataHash);
    SC_TRY(builder.append("{}:{}", packageHashName(download.hashType), download.expectedHash.view()));
    builder.finalize();
    matches = hashValue == expectedMetadataHash.view();
    return Result(true);
}

[[nodiscard]] inline Result tarExpandTo(StringView fileName, StringView directory, int stripComponents = 0)
{
    Process          process;
    SmallString<255> stripString;
    SC_TRY(StringBuilder::format(stripString, "--strip-components={}", stripComponents));
    SC_TRY(process.exec({"tar", "-xf", fileName, "-C", directory, stripString.view()}));
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::ArchiveExtractionFailed);
    return Result(true);
}

[[nodiscard]] inline Result tarExpandSingleFileTo(StringView fileName, StringView directory, StringView singleFilePath,
                                                  int stripComponents)
{
    Process          process;
    SmallString<255> stripString;
    SC_TRY(StringBuilder::format(stripString, "--strip-components={}", stripComponents));
    SC_TRY(process.exec({"tar", "-xf", fileName, "-C", directory, stripString.view(), singleFilePath}));
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::ArchiveExtractionFailed);
    return Result(true);
}

[[nodiscard]] inline Result packageInstall(const Download& download, Package& package, CustomFunctions functions)
{
    if (download.packageName.isEmpty())
        return Result::Error(PackageResultCategory, PackageError::PackageNameRequired);
    if (download.packageVersion.isEmpty())
        return Result::Error(PackageResultCategory, PackageError::DownloadVersionMissing);
    if (download.packagePlatform.isEmpty())
        return Result::Error(PackageResultCategory, PackageError::DownloadPlatformMissing);
    if (download.url.isEmpty())
        return Result::Error(PackageResultCategory, PackageError::DownloadURLMissing);
    if (not download.isGitClone)
    {
        if (download.expectedHash.isEmpty())
            return Result::Error(PackageResultCategory, PackageError::DownloadHashMissing);
    }
    FileSystem fs;
    package.packageFullName =
        format("{0}-{1}-{2}", download.packageName, download.packageVersion, download.packagePlatform);
    if (package.packageBaseName.isEmpty())
    {
        package.packageBaseName = Path::basename(download.url.view(), Path::Type::AsPosix);
    }

    package.packageLocalFile =
        format("{0}/{1}/{2}", download.packagesCacheDirectory, download.packageName, package.packageBaseName);
    package.packageLocalTxt = format("{0}.txt", package.packageLocalFile);
    if (download.isGitClone)
    {
        package.packageLocalDirectory = format("{0}_{1}", package.packageLocalFile, download.packageVersion);
    }
    else
    {
        package.packageLocalDirectory = format("{0}_extracted", package.packageLocalFile);
    }

    SC_TRY(fs.init("."));
    SC_TRY(fs.makeDirectoryRecursive(download.packagesCacheDirectory.view()));
    SC_TRY(fs.makeDirectoryRecursive(download.packagesInstallDirectory.view()));
    SC_TRY(fs.makeDirectoryRecursive(package.packageLocalDirectory.view())); // Creates packages/packageName

    package.installDirectoryLink =
        format("{0}/{1}_{2}", download.packagesInstallDirectory, download.packageName, download.packagePlatform);

    // Test if the tool works
    Result testSucceeded = functions.testFunction(download, package);

    // If test failed just try recreating the link
    if (not testSucceeded and download.createLink and fs.existsAndIsFile(package.packageLocalTxt.view()))
    {
        bool metadataMatchesCurrent = false;
        SC_TRY(packageMetadataMatches(download, package, metadataMatchesCurrent));
        if (metadataMatchesCurrent)
        {
            SC_TRY(fs.removeLinkIfExists(package.installDirectoryLink.view()));
            if (createLink(package.packageLocalDirectory.view(), package.installDirectoryLink.view()))
            {
                testSucceeded = functions.testFunction(download, package);
            }
        }
    }

    auto pruneDownloadedArchiveIfNeeded = [&]() -> Result
    {
        if (functions.keepDownloadedArchive or download.isGitClone)
        {
            return Result(true);
        }
        if (fs.existsAndIsFile(package.packageLocalFile.view()))
        {
            SC_TRY(fs.removeFile(package.packageLocalFile.view()));
        }
        return Result(true);
    };

    // If it's still failed let's re-download and extract + link everything
    if (not testSucceeded)
    {
        if (not download.isGitClone)
        {
            SC_TRY(downloadFileHash(download.url.view(), package.packageLocalFile.view(), download.hashType,
                                    download.expectedHash.view()));
        }
        if (fs.existsAndIsDirectory(package.packageLocalDirectory.view()))
        {
            SC_TRY(fs.removeDirectoriesRecursive(package.packageLocalDirectory.view()));
        }
        SC_TRY(fs.makeDirectoryRecursive(package.packageLocalDirectory.view()));

        if (download.isGitClone)
        {
            Process process[4];
            for (Process& gitProcess : process)
            {
                SC_TRY(configurePackageGitProcess(gitProcess));
            }
            StringView params[10];
            size_t     numParams;

            if (download.shallowClone.isEmpty())
            {
                SC_TRY(process[0].exec({"git", "clone", download.url.view(), package.packageLocalDirectory.view()}));
                if (process[0].getExitStatus() != 0)
                    return Result::Error(PackageResultCategory, PackageError::SourceCloneFailed);
                SC_TRY(process[1].setWorkingDirectory(package.packageLocalDirectory.view()));

                SC_TRY(process[3].setWorkingDirectory(package.packageLocalDirectory.view()));
                SC_TRY(process[3].exec({"git", "checkout", download.packageVersion.view()}));
                if (process[3].getExitStatus() != 0)
                    return Result::Error(PackageResultCategory, PackageError::SourceRevisionCheckoutFailed);
            }
            else
            {

                // git init
                // git remote add origin <url>
                // git fetch --depth 1 origin <sha1>
                // git checkout FETCH_HEAD
                SC_TRY(process[0].setWorkingDirectory(package.packageLocalDirectory.view()));
                SC_TRY(process[0].exec({"git", "init"}));
                if (process[0].getExitStatus() != 0)
                    return Result::Error(PackageResultCategory, PackageError::SourceRepositoryInitFailed);
                numParams           = 0;
                params[numParams++] = "git";
                params[numParams++] = "remote";
                params[numParams++] = "add";
                params[numParams++] = "origin";
                params[numParams++] = download.url.view();
                SC_TRY(process[1].setWorkingDirectory(package.packageLocalDirectory.view()));
                SC_TRY(process[1].exec({params, numParams}));
                if (process[1].getExitStatus() != 0)
                    return Result::Error(PackageResultCategory, PackageError::SourceRemoteConfigurationFailed);

                numParams           = 0;
                params[numParams++] = "git";
                params[numParams++] = "fetch";
                params[numParams++] = "--depth=1";
                params[numParams++] = "origin";
                params[numParams++] = download.shallowClone.view(); // Needs the entire Hash
                SC_TRY(process[2].setWorkingDirectory(package.packageLocalDirectory.view()));
                SC_TRY(process[2].exec({params, numParams}));
                if (process[2].getExitStatus() != 0)
                    return Result::Error(PackageResultCategory, PackageError::SourceFetchFailed);

                SC_TRY(process[3].setWorkingDirectory(package.packageLocalDirectory.view()));
                SC_TRY(process[3].exec({"git", "checkout", "FETCH_HEAD"}));
                if (process[3].getExitStatus() != 0)
                    return Result::Error(PackageResultCategory, PackageError::SourceRevisionCheckoutFailed);
            }
        }
        else
        {
            if (functions.extractFunction.isValid())
            {
                SC_TRY(
                    functions.extractFunction(package.packageLocalFile.view(), package.packageLocalDirectory.view()));
            }
            else
            {
                SC_TRY(tarExpandTo(package.packageLocalFile.view(), package.packageLocalDirectory.view(), 0));
            }
            SC_TRY(removeQuarantineAttribute(package.packageLocalDirectory.view()));
        }
        bool createPackageFile = true;
        if (download.createLink)
        {
            SC_TRY(fs.removeLinkIfExists(package.installDirectoryLink.view()));
            if (not createLink(package.packageLocalDirectory.view(), package.installDirectoryLink.view()))
            {
                if (fs.existsAndIsDirectory(package.installDirectoryLink.view()))
                {
                    SC_TRY(fs.removeDirectoriesRecursive(package.installDirectoryLink.view()));
                }
                SC_TRY(fs.copyDirectory(package.packageLocalDirectory.view(), package.installDirectoryLink.view()));
                createPackageFile = false;
            }
        }
        SC_TRY(functions.testFunction(download, package));
        if (createPackageFile)
        {
            String packageTxt = format("SC_PACKAGE_URL={0}\n", download.url.view());
            if (not download.expectedHash.isEmpty())
            {
                auto builder = StringBuilder::createForAppendingTo(packageTxt);
                SC_TRY(builder.append("SC_PACKAGE_HASH={}:{}\n", packageHashName(download.hashType),
                                      download.expectedHash.view()));
                builder.finalize();
            }
            SC_TRY(fs.writeString(package.packageLocalTxt.view(), packageTxt.view()));
        }
    }
    else
    {
        SC_TRY(pruneDownloadedArchiveIfNeeded());
        return Result(true);
    }

    SC_TRY(pruneDownloadedArchiveIfNeeded());
    return Result(true);
}

inline Result verifyGitCommitForDirectory(const Download& download, StringView sourceDirectory)
{
    String  result;
    Process process;
    SC_TRY(configurePackageGitProcess(process));
    SC_TRY(process.setWorkingDirectory(sourceDirectory));
    SC_TRY(process.exec({"git", "rev-parse", "HEAD"}, result).toResult());
    if (process.getExitStatus() != 0)
        return Result::Error(PackageResultCategory, PackageError::SourceRevisionProbeFailed);
    const StringView revision = StringView(result.view()).trimWhiteSpaces();
    if (download.shallowClone.isEmpty() ? not revision.startsWith(download.packageVersion.view())
                                        : revision != download.shallowClone.view())
        return Result::Error(PackageResultCategory, PackageError::SourceRevisionMismatch);
    return Result(true);
}

inline Result verifyGitCommitHashCache(const Download& download, const Package& package)
{
    return verifyGitCommitForDirectory(download, package.packageLocalDirectory.view());
}
inline Result verifyGitCommitHashInstall(const Download& download, const Package& package)
{
    return verifyGitCommitForDirectory(download, package.installDirectoryLink.view());
}

struct LinuxSysrootSpec
{
    enum Environment
    {
        Glibc,
        Musl,
    };

    Environment    environment  = Glibc;
    InstructionSet architecture = InstructionSet::Intel64;
};

Result installWineStableRunner(StringView packagesCacheDirectory, StringView packagesInstallDirectory,
                               Package& package);
Result installLinuxWineRunner(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package);
Result installLinuxNativeArm64WineRunner(StringView packagesCacheDirectory, StringView packagesInstallDirectory,
                                         Package& package);
Result installTaskflowBenchmarks(StringView packagesCacheDirectory, StringView packagesInstallDirectory,
                                 Package& package);
Result installJsonTestSuite(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package);
Result installQEMURunner(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package,
                         StringView importDirectory = {});
Result installLLVMToolchain(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package);
Result installFilCToolchain(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package,
                            StringView importDirectory = {});
Result installZLibFilC(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package,
                       StringView importDirectory = {});
Result installCurlFilC(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package);
Result installOpenSSLFilC(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package);
Result installNGHTTP2FilC(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package);
Result installLLVMMingwToolchain(StringView packagesCacheDirectory, StringView packagesInstallDirectory,
                                 Package& package);
Result installLinuxSysroot(StringView packagesCacheDirectory, StringView packagesInstallDirectory,
                           const LinuxSysrootSpec& spec, Package& package);
Result installMSVCToolchain(StringView packagesCacheDirectory, StringView packagesInstallDirectory, Package& package,
                            StringView importDirectory = {}, StringView wineExecutableOverride = {});
Result resolveQEMURunnerExecutable(StringView packageRoot, InstructionSet architecture, String& output);

} // namespace Tools
} // namespace SC
