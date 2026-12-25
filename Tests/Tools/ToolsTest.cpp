// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Tools/Tools.h"
#include "Libraries/Memory/String.h"
#include "Libraries/Strings/StringBuilder.h"
#include "Libraries/Strings/StringFormat.h"
#include "Libraries/Testing/Testing.h"
#include "Libraries/Time/Time.h"
#include "Tools/SC-build.h"
#include "Tools/SC-build/BuildCLI.h"
#include "Tools/SC-build/BuildErrorFormatter.h"
#include "Tools/SC-package.h"
#include "Tools/ToolsErrorFormatter.h"

extern SC::Console* globalConsole;

#if SC_PLATFORM_WINDOWS
#define SC_TOOLS_TEST_NO_INLINE __declspec(noinline)
#else
#define SC_TOOLS_TEST_NO_INLINE __attribute__((noinline))
#endif

namespace SC
{
namespace Build
{
namespace detail
{
Result findTaskflowBenchmarks(const Parameters& parameters, String& root, bool& found);
Result addOptionalJsonTestSuiteDefine(Project& project, const Parameters& parameters);
} // namespace detail
} // namespace Build

static bool writeBuildHelpAddendumToString(Build::Action::Type actionType, String& text)
{
    GrowableBuffer<String> growable(text);
    StringFormatOutput     output(StringEncoding::Utf8, growable);
    const bool             result = Tools::detail::appendBuildActionHelpAddendum(output, actionType);
    growable.finalize();
    return result;
}

static bool shouldRunHeavySupportToolsTests()
{
    ProcessEnvironment environment;
    StringSpan         value;
    return environment.get("SC_RUN_HEAVY_SUPPORT_TOOLS_TESTS", value) and not value.isEmpty() and value != "0";
}

// Only exclusive creation establishes ownership; candidate labels may collide across processes or VMs.
static ResultFileSystem claimSupportToolsScratch(FileSystem& fs, StringView parent, uint64_t seed, StringPath& owned)
{
    owned = {};
    SC_TRY(fs.makeDirectoryRecursive(parent));
    ResultFileSystem lastCollision = FileSystemError::EntryAlreadyExists;
    for (uint32_t attempt = 0; attempt != 128; ++attempt)
    {
        StringPath candidate;
        SC_TRY(StringBuilder::format(candidate, "{0}/SupportToolsTest-{1}-{2}", parent, seed, attempt));
        const ResultFileSystem created = fs.makeDirectory(candidate.view());
        if (created)
        {
            owned = candidate;
            return created;
        }
        if (not created.isError(FileSystemError::EntryAlreadyExists))
            return created;
        lastCollision = created;
    }
    return lastCollision;
}

static Result configureEmptyBuildDefinition(Build::Definition&, const Build::Parameters&) { return Result(true); }

static Result installFakeRegistryPackage(StringView, StringView packagesInstallDirectory, Tools::Package& package,
                                         Span<const StringView>)
{
    FileSystem fs;
    SC_TRY(fs.init("."));

    String packageRoot = StringEncoding::Utf8;
    String binRoot     = StringEncoding::Utf8;
    String toolPath    = StringEncoding::Utf8;
    SC_TRY(Path::join(packageRoot, {packagesInstallDirectory, "external-fake"}));
    SC_TRY(Path::join(binRoot, {packageRoot.view(), "bin"}));
    SC_TRY(Path::join(toolPath, {binRoot.view(), "fake-tool"}));
    if (fs.existsAndIsDirectory(packageRoot.view()))
    {
        SC_TRY(fs.removeDirectoriesRecursive(packageRoot.view()));
    }
    SC_TRY(fs.makeDirectoryRecursive(binRoot.view()));
    SC_TRY(fs.writeString(toolPath.view(), "fake"));

    package.installDirectoryLink = packageRoot.view();
    Tools::PackageReceiptInfo info;
    info.packageName                            = "external-fake";
    info.packageVersion                         = "1";
    info.recipeVersion                          = "1";
    info.hostPlatform                           = "test";
    info.packageVariant                         = "host";
    info.source                                 = "test";
    info.sourceHash                             = "";
    info.validation                             = "passed";
    const StringView phases[]                   = {"installFakeRegistryPackage", "writeReceipt"};
    info.phases                                 = phases;
    const Tools::PackageReceiptExport exports[] = {
        {Tools::PackageExportKind::Tool, "fake-tool", "bin/fake-tool"},
        {Tools::PackageExportKind::Capability, "tool.fake", "bin/fake-tool"},
    };
    return Tools::writePackageReceipt(package, info, exports);
}

static Result writePackageReceiptFixture(StringView packageRoot, StringView packageName,
                                         Span<const Tools::PackageReceiptExport> exports)
{
    FileSystem fs;
    SC_TRY(fs.init("."));
    if (fs.existsAndIsDirectory(packageRoot))
    {
        SC_TRY(fs.removeDirectoriesRecursive(packageRoot));
    }
    SC_TRY(fs.makeDirectoryRecursive(packageRoot));

    for (const Tools::PackageReceiptExport& packageExport : exports)
    {
        if (packageExport.relativePath == "."_a8)
        {
            continue;
        }

        String exportedPath = StringEncoding::Utf8;
        SC_TRY(Path::join(exportedPath, {packageRoot, packageExport.relativePath}));
        SC_TRY(fs.makeDirectoryRecursive(Path::dirname(exportedPath.view(), Path::AsNative)));
        SC_TRY(fs.writeString(exportedPath.view(), "fake"));
    }

    Tools::Package package;
    package.installDirectoryLink = packageRoot;

    Tools::PackageReceiptInfo info;
    info.packageName          = packageName;
    info.packageVersion       = "1";
    info.recipeVersion        = "1";
    info.hostPlatform         = "test";
    info.packageVariant       = "host";
    info.source               = "test";
    info.sourceHash           = "";
    info.validation           = "passed";
    const StringView phases[] = {"writeReceipt"};
    info.phases               = phases;
    return Tools::writePackageReceipt(package, info, exports);
}

#if !SC_PLATFORM_WINDOWS
static Result writeFakeQEMURunner(FileSystem& fs, StringView path, StringView name)
{
    String script  = StringEncoding::Utf8;
    auto   builder = StringBuilder::create(script);
    SC_TRY(builder.append("#!/bin/sh\n"));
    SC_TRY(builder.append("echo \"{} version 10.0.0\"\n", name));
    builder.finalize();
    SC_TRY(fs.writeString(path, script.view()));
    return fs.chmod(path, 0755u);
}
#endif

static StringView qemuPackageDirectory()
{
    switch (HostPlatform)
    {
    case Platform::Apple:
        switch (HostInstructionSet)
        {
        case InstructionSet::ARM64: return "qemu_macos_arm64";
        case InstructionSet::Intel64: return "qemu_macos_intel64";
        case InstructionSet::Intel32: return {};
        }
        break;
    case Platform::Linux:
        switch (HostInstructionSet)
        {
        case InstructionSet::ARM64: return "qemu_linux_arm64";
        case InstructionSet::Intel64: return "qemu_linux_intel64";
        case InstructionSet::Intel32: return {};
        }
        break;
    case Platform::Windows:
        switch (HostInstructionSet)
        {
        case InstructionSet::ARM64: return "qemu_windows_arm64";
        case InstructionSet::Intel64: return "qemu_windows_intel64";
        case InstructionSet::Intel32: return {};
        }
        break;
    case Platform::NetBSD:
    case Platform::OpenBSD:
    case Platform::FreeBSD:
    case Platform::Emscripten: return {};
    }
    return {};
}

struct SupportToolsTest : public TestCase
{
    SupportToolsTest(SC::TestReport& report) : TestCase(report, "SupportToolsTest")
    {
        if (not report.isTestEnabled("SupportToolsTest"))
            return;

        using namespace SC::Tools;
        using namespace SC::Tools::detail;
        StringPath outputDirectory;
        {
            FileSystem   fs;
            StringPath   parent;
            const Result initialized = fs.init(".");
            SC_TEST_EXPECT(initialized);
            if (not initialized)
                return;
            const bool formatted =
                StringBuilder::format(parent, "{0}/_Build/_TestScratch", report.libraryRootDirectory);
            SC_TEST_EXPECT(formatted);
            if (not formatted)
                return;
            const ResultFileSystem claimed = claimSupportToolsScratch(
                fs, parent.view(), static_cast<uint64_t>(Time::Realtime::now().milliseconds), outputDirectory);
            SC_TEST_EXPECT(claimed);
            if (not claimed)
                return;
            if (not report.quietMode)
                report.console.print("SupportToolsTest scratch: {}\n", outputDirectory.view());
        }
        Tool::Arguments arguments{*globalConsole,
                                  report.libraryRootDirectory,
                                  report.libraryRootDirectory,
                                  outputDirectory,
                                  report.libraryRootDirectory,
                                  StringView(),
                                  StringView(),
                                  {}};

        const bool runHeavySections = shouldRunHeavySupportToolsTests();
        StringView args[10];

        testValidation(arguments);
        testBuildCLIParsing(arguments, args);
        testBuildCLIRejection(arguments, args);
        testHeavyTools(arguments, args, runHeavySections);
        testPackageInputs(arguments, args, outputDirectory);
        testPackageHostIdentity(outputDirectory);
        testPackageCommands(arguments, args, outputDirectory);
        testPackageReceipts(arguments, args, outputDirectory);
        testPackageOutput(arguments, args, outputDirectory, runHeavySections);
        testFilCZLibCache(outputDirectory, runHeavySections);
        testScratchIsolation(outputDirectory);
    }

    SC_TOOLS_TEST_NO_INLINE void testPackageHostIdentity(StringPath& outputDirectory)
    {
        if (not test_section("package host identity and receipt"))
            return;

        using namespace SC::Tools;
        StringView expected;
        switch (HostPlatform)
        {
        case Platform::Apple: expected = "macos"; break;
        case Platform::Linux: expected = "linux"; break;
        case Platform::Windows: expected = "windows"; break;
        case Platform::Emscripten: expected = "emscripten"; break;
        case Platform::NetBSD: expected = "netbsd"; break;
        case Platform::FreeBSD: expected = "freebsd"; break;
        case Platform::OpenBSD: expected = "openbsd"; break;
        }
        const Download download;
        SC_TEST_EXPECT(download.packagePlatform.view() == expected);

        FileSystem fs;
        SC_TEST_EXPECT(fs.init("."));
        String packageRoot = format("{}/host-identity", outputDirectory);
        SC_TEST_EXPECT(fs.makeDirectoryIfNotExists(packageRoot.view()));
        Package package;
        package.installDirectoryLink = packageRoot.view();
        PackageReceiptInfo info;
        info.packageName = "host-identity";
        SC_TEST_EXPECT(writePackageReceipt(package, info, {}));

        String receiptPath = StringEncoding::Utf8;
        SC_TEST_EXPECT(Path::join(receiptPath, {packageRoot.view(), PackageReceiptFileName}));
        String receipt = StringEncoding::Utf8;
        SC_TEST_EXPECT(fs.read(receiptPath.view(), receipt));
        StringView afterKey;
        StringView afterColon;
        SC_TEST_EXPECT(StringView(receipt.view()).splitAfter("\"hostPlatform\"", afterKey));
        SC_TEST_EXPECT(afterKey.splitAfter(":", afterColon));
        const String expectedValue = format("\"{}\"", expected);
        SC_TEST_EXPECT(afterColon.trimWhiteSpaces().startsWith(expectedValue.view()));

        switch (HostPlatform)
        {
        case Platform::NetBSD:
        case Platform::OpenBSD:
        case Platform::FreeBSD: {
            String               cache   = format("{}/unsupported-cache", outputDirectory);
            String               install = format("{}/unsupported-install", outputDirectory);
            constexpr StringView names[] = {
                "doxygen",
                "clang",
                "llvm",
                "qemu",
                "filc",
                "zlib-filc",
                "curl-filc",
                "openssl-filc",
                "nghttp2-filc",
                "llvm-mingw",
                "linux-sysroot-glibc-x86_64",
                "linux-sysroot-glibc-arm64",
                "linux-sysroot-musl-x86_64",
                "linux-sysroot-musl-arm64",
                "wine",
                "msvc",
            };
            const PackageRegistry registry = builtinPackageRegistry();
            for (StringView name : names)
            {
                const auto* entry = registry.find(name);
                SC_TEST_EXPECT(entry != nullptr);
                if (entry == nullptr)
                    continue;
                Package candidate;
                SC_TEST_EXPECT(entry->install(cache.view(), install.view(), candidate, {&name, 1})
                                   .isError(PackageResultCategory, PackageError::InstallerHostUnsupported));
            }
            SC_TEST_EXPECT(not fs.exists(cache.view()));
            SC_TEST_EXPECT(not fs.exists(install.view()));
            break;
        }
        default: break;
        }
    }

    SC_TOOLS_TEST_NO_INLINE void testScratchIsolation(StringPath& outputDirectory)
    {
        if (not test_section("scratch claims isolate package fixtures"))
            return;

        // Setup errors retain fixtures for inspection under this run's owned root.
        const auto regression = [&]() -> Result
        {
            using namespace SC::Tools;
            FileSystem fs;
            SC_TRY(fs.init("."));
            StringPath parent;
            SC_TRY(StringBuilder::format(parent, "{}/scratch-claims", outputDirectory));
            SC_TRY(fs.makeDirectory(parent.view()));

            StringPath first;
            StringPath second;
            SC_TRY(claimSupportToolsScratch(fs, parent.view(), 42, first));
            String packageRoot = StringEncoding::Utf8;
            String sentinel    = StringEncoding::Utf8;
            SC_TRY(Path::join(packageRoot, {first.view(), "package"}));
            SC_TRY(Path::join(sentinel, {packageRoot.view(), "bin", "fake-tool"}));
            const PackageReceiptExport exports[] = {{PackageExportKind::Tool, "fake-tool", "bin/fake-tool"}};
            SC_TRY(writePackageReceiptFixture(packageRoot.view(), "scratch-sentinel", exports));
            SC_TRY(claimSupportToolsScratch(fs, parent.view(), 42, second));
            SC_TEST_EXPECT(first.view() != second.view());
            String bytes = StringEncoding::Utf8;
            SC_TRY(fs.read(sentinel.view(), bytes));
            SC_TEST_EXPECT(bytes.view() == "fake");
            SC_TRY(fs.removeDirectoriesRecursive(second.view()));
            String resolved = StringEncoding::Utf8;
            SC_TRY(resolvePackageExportPath(packageRoot.view(), "fake-tool", resolved));
            SC_TEST_EXPECT(resolved.view() == sentinel.view());
            SC_TRY(fs.read(resolved.view(), bytes));
            SC_TEST_EXPECT(bytes.view() == "fake");

            StringPath collision;
            StringPath third;
            SC_TRY(StringBuilder::format(collision, "{}/SupportToolsTest-43-0", parent));
            SC_TRY(fs.writeString(collision.view(), "foreign"));
            SC_TRY(claimSupportToolsScratch(fs, parent.view(), 43, third));
            SC_TEST_EXPECT(third.view() != collision.view());
            SC_TRY(fs.read(collision.view(), bytes));
            SC_TEST_EXPECT(bytes.view() == "foreign");

            StringPath fileParent;
            StringPath unclaimed;
            SC_TRY(StringBuilder::format(fileParent, "{}/file-parent", parent));
            SC_TRY(fs.writeString(fileParent.view(), "parent sentinel"));
            SC_TRY(unclaimed.assign("stale candidate"));
            const ResultFileSystem failed = claimSupportToolsScratch(fs, fileParent.view(), 44, unclaimed);
            SC_TEST_EXPECT(not failed);
            SC_TEST_EXPECT(not failed.isError(FileSystemError::EntryAlreadyExists));
            SC_TEST_EXPECT(unclaimed.isEmpty());
            SC_TRY(fs.read(fileParent.view(), bytes));
            SC_TEST_EXPECT(bytes.view() == "parent sentinel");
            SC_TRY(fs.removeDirectoriesRecursive(parent.view()));
            return Result(true);
        };
        SC_TEST_EXPECT(regression());
    }

    SC_TOOLS_TEST_NO_INLINE void testFilCZLibCache(StringPath& outputDirectory, bool runHeavySections)
    {
#if SC_PLATFORM_LINUX
        if (not runHeavySections or not test_section("Fil-C zlib warm cache"))
            return;

        using namespace SC::Tools;
        FileSystem fs;
        SC_TEST_EXPECT(fs.init("."));
        String cache   = StringEncoding::Utf8;
        String install = StringEncoding::Utf8;
        SC_TEST_EXPECT(Path::join(cache, {report.libraryRootDirectory.view(), "_Build/_PackagesCache"}));
        SC_TEST_EXPECT(Path::join(install, {outputDirectory.view(), "filc-zlib-cache"}));

        Package      package;
        const Result installed = installZLibFilC(cache.view(), install.view(), package);
        SC_TEST_EXPECT(installed);
        if (not installed)
            return;

        String library  = StringEncoding::Utf8;
        String header   = StringEncoding::Utf8;
        String receipt  = StringEncoding::Utf8;
        String metadata = StringEncoding::Utf8;
        SC_TEST_EXPECT(Path::join(library, {package.installDirectoryLink.view(), "lib/libz.so.1"}));
        SC_TEST_EXPECT(Path::join(header, {package.installDirectoryLink.view(), "include/zconf.h"}));
        SC_TEST_EXPECT(Path::join(receipt, {package.installDirectoryLink.view(), PackageReceiptFileName}));
        SC_TEST_EXPECT(fs.read(package.packageLocalTxt.view(), metadata));

        StringPath link;
        StringPath target;
        SC_TEST_EXPECT(link.assign(package.installDirectoryLink.view()));
        SC_TEST_EXPECT(link.append("/lib/libz.so"));
        SC_TEST_EXPECT(fs.readSymbolicLink(link.view(), target));
        SC_TEST_EXPECT(target.view() == "libz.so.1");

        // A fixed old timestamp makes a rebuild distinguishable even on coarse/shared filesystems.
        const TimeMs         sentinel{1000};
        FileSystem::FileStat fileStat;
        SC_TEST_EXPECT(fs.setLastModifiedTime(library.view(), sentinel));
        SC_TEST_EXPECT(installZLibFilC(cache.view(), install.view(), package));
        SC_TEST_EXPECT(fs.stat(library.view(), fileStat));
        SC_TEST_EXPECT(fileStat.modifiedTime.milliseconds == sentinel.milliseconds);

        String identityPath = StringEncoding::Utf8;
        SC_TEST_EXPECT(Path::join(identityPath, {package.installDirectoryLink.view(), "sc-zlib-filc-build.txt"}));
        SC_TEST_EXPECT(fs.writeString(identityPath.view(), "different compiler at another prefix"));
        SC_TEST_EXPECT(installZLibFilC(cache.view(), install.view(), package));
        SC_TEST_EXPECT(fs.stat(library.view(), fileStat));
        SC_TEST_EXPECT(fileStat.modifiedTime.milliseconds != sentinel.milliseconds);

        SC_TEST_EXPECT(fs.setLastModifiedTime(library.view(), sentinel));
        SC_TEST_EXPECT(fs.removeFile(header.view()));
        SC_TEST_EXPECT(installZLibFilC(cache.view(), install.view(), package));
        SC_TEST_EXPECT(fs.existsAndIsFile(header.view()));
        SC_TEST_EXPECT(fs.stat(library.view(), fileStat));
        SC_TEST_EXPECT(fileStat.modifiedTime.milliseconds != sentinel.milliseconds);

        SC_TEST_EXPECT(fs.setLastModifiedTime(library.view(), sentinel));
        SC_TEST_EXPECT(fs.writeString(receipt.view(), "{}"));
        SC_TEST_EXPECT(installZLibFilC(cache.view(), install.view(), package));
        SC_TEST_EXPECT(fs.stat(library.view(), fileStat));
        SC_TEST_EXPECT(fileStat.modifiedTime.milliseconds != sentinel.milliseconds);

        SC_TEST_EXPECT(fs.setLastModifiedTime(library.view(), sentinel));
        SC_TEST_EXPECT(fs.writeString(package.packageLocalTxt.view(), "wrong compiler identity"));
        SC_TEST_EXPECT(installZLibFilC(cache.view(), install.view(), package));
        SC_TEST_EXPECT(fs.stat(library.view(), fileStat));
        SC_TEST_EXPECT(fileStat.modifiedTime.milliseconds != sentinel.milliseconds);

        String backup = StringEncoding::Utf8;
        SC_TEST_EXPECT(Path::join(backup, {install.view(), "saved-libz.so.1"}));
        SC_TEST_EXPECT(fs.rename(library.view(), backup.view()));
        SC_TEST_EXPECT(fs.writeString(library.view(), "not an ELF library"));
        SC_TEST_EXPECT(not installZLibFilC(cache.view(), install.view(), package));
        SC_TEST_EXPECT(fs.removeFile(library.view()));
        SC_TEST_EXPECT(fs.rename(backup.view(), library.view()));

        SC_TEST_EXPECT(fs.removeFile(library.view()));
        SC_TEST_EXPECT(installZLibFilC(cache.view(), install.view(), package));
        SC_TEST_EXPECT(fs.existsAndIsFile(library.view()));

        String imported = StringEncoding::Utf8;
        SC_TEST_EXPECT(Path::join(imported, {install.view(), "imported-source"}));
        SC_TEST_EXPECT(fs.makeDirectoryRecursive(imported.view()));
        Process extract;
        SC_TEST_EXPECT(extract.exec(
            {"tar", "-xf", package.packageLocalFile.view(), "--strip-components=1", "-C", imported.view()}));
        SC_TEST_EXPECT(extract.getExitStatus() == 0);
        SC_TEST_EXPECT(installZLibFilC(cache.view(), install.view(), package, imported.view()));
        SC_TEST_EXPECT(fs.setLastModifiedTime(library.view(), sentinel));
        String importedHeader = StringEncoding::Utf8;
        String changedHeader  = StringEncoding::Utf8;
        SC_TEST_EXPECT(Path::join(importedHeader, {imported.view(), "zconf.h"}));
        SC_TEST_EXPECT(fs.read(importedHeader.view(), changedHeader));
        SC_TEST_EXPECT(StringBuilder::createForAppendingTo(changedHeader).append("\n/* changed import */\n"));
        SC_TEST_EXPECT(fs.writeString(importedHeader.view(), changedHeader.view()));
        SC_TEST_EXPECT(installZLibFilC(cache.view(), install.view(), package, imported.view()));
        SC_TEST_EXPECT(fs.stat(library.view(), fileStat));
        SC_TEST_EXPECT(fileStat.modifiedTime.milliseconds != sentinel.milliseconds);
        String installedHeader = StringEncoding::Utf8;
        SC_TEST_EXPECT(fs.read(header.view(), installedHeader));
        SC_TEST_EXPECT(StringView(installedHeader.view()).containsString("changed import"));

        // Restore archive metadata in the shared download cache after the imported-source checks.
        SC_TEST_EXPECT(installZLibFilC(cache.view(), install.view(), package));
        String restored = StringEncoding::Utf8;
        SC_TEST_EXPECT(fs.read(package.packageLocalTxt.view(), restored));
        SC_TEST_EXPECT(restored.view() == metadata.view());
#else
        (void)outputDirectory;
        (void)runHeavySections;
#endif
    }

    // Keep assertion-heavy groups separate: Fil-C compilation scales poorly with one large test function.
    SC_TOOLS_TEST_NO_INLINE void testValidation(Tools::Tool::Arguments& arguments)
    {
        using namespace SC::Tools;
        using namespace SC::Tools::detail;

        if (test_section("tool structured errors"))
        {
            const Result unsupported = Result::Error(ToolsResultCategory, ToolsError::UnsupportedFormatAction);

            char message[64];
            SC_TEST_EXPECT(formatToolsError(unsupported, message));
            SC_TEST_EXPECT(formatToolsError(Result(true), message).status == ResultErrorFormatStatus::NotAnError);
            SC_TEST_EXPECT(
                formatToolsError(Result::Error(ProcessResultCategory, ProcessError::LaunchFailed), message).status ==
                ResultErrorFormatStatus::ForeignCategory);
            SC_TEST_EXPECT(formatToolsError(Result::Error(ToolsResultCategory, 9999), message).status ==
                           ResultErrorFormatStatus::UnknownError);
        }
        if (test_section("build cli structured errors"))
        {
            arguments.tool           = "build";
            arguments.action         = "unknown";
            const Result unsupported = runBuildTool(arguments);
            SC_TEST_EXPECT(unsupported.isError(BuildResultCategory, BuildError::UnsupportedAction));

            char message[64];
            SC_TEST_EXPECT(formatBuildError(unsupported, message));
            SC_TEST_EXPECT(
                formatBuildError(Result::Error(ToolsResultCategory, ToolsError::UnsupportedFormatAction), message)
                    .status == ResultErrorFormatStatus::ForeignCategory);
        }
        if (test_section("build project validation identities"))
        {
            Build::Project project;
            SC_TEST_EXPECT(project.validate().isError(BuildResultCategory, BuildError::ProjectNameMissing));
            project.name = "fixture";
            SC_TEST_EXPECT(project.validate().isError(BuildResultCategory, BuildError::ProjectTargetNameMissing));
            project.targetName = "fixture";
            SC_TEST_EXPECT(project.validate().isError(BuildResultCategory, BuildError::ProjectDirectoryMissing));
            project.rootDirectory = ".";
            SC_TEST_EXPECT(project.validate().isError(BuildResultCategory, BuildError::ProjectConfigurationMissing));

            Build::Configuration config;
            SC_TEST_EXPECT(project.configurations.push_back(config));
            SC_TEST_EXPECT(project.validate().isError(BuildResultCategory, BuildError::ConfigurationNameMissing));
            project.configurations[0].name       = "Debug";
            project.configurations[0].outputPath = "";
            SC_TEST_EXPECT(project.validate().isError(BuildResultCategory, BuildError::ConfigurationOutputPathMissing));
            project.configurations[0].outputPath        = "output";
            project.configurations[0].intermediatesPath = "";
            SC_TEST_EXPECT(
                project.validate().isError(BuildResultCategory, BuildError::ConfigurationIntermediatePathMissing));
            project.configurations[0].intermediatesPath = "intermediates";
            SC_TEST_EXPECT(project.validate());

            project.targetType            = Build::TargetType::StaticLibrary;
            project.windows.longPathAware = true;
            SC_TEST_EXPECT(
                project.validate().isError(BuildResultCategory, BuildError::LongPathPolicyUnsupportedTarget));
            project.windows.longPathAware                   = false;
            project.configurations[0].windows.longPathAware = true;
            SC_TEST_EXPECT(
                project.validate().isError(BuildResultCategory, BuildError::LongPathPolicyUnsupportedTarget));

            Build::SaneCppFlags saneCpp;
            saneCpp.enabled                = true;
            saneCpp.provideCppRuntimeShims = true;
            Build::CompileFlags compileFlags;
            Build::LinkFlags    linkFlags;
            SC_TEST_EXPECT(saneCpp.applyTo(compileFlags, linkFlags)
                               .isError(BuildResultCategory, BuildError::RuntimeShimLinkConflict));

            Build::Project    libraryProject;
            Build::Parameters parameters;
            SC_TEST_EXPECT(addSaneCppLibraries(libraryProject, parameters)
                               .isError(BuildResultCategory, BuildError::ProjectRootMissing));
            parameters.directories.projectDirectory = ".";
            SC_TEST_EXPECT(addSaneCppLibraries(libraryProject, parameters)
                               .isError(BuildResultCategory, BuildError::LibraryDirectoryMissing));
        }
        if (test_section("build action validation identities"))
        {
            Build::Action action;
            SC_TEST_EXPECT(Build::Action::execute(action, configureEmptyBuildDefinition)
                               .isError(BuildResultCategory, BuildError::NoWorkspacesDefined));
        }
        if (test_section("build rejects cross compilation involving BSD"))
        {
            const bool bsdHost = HostPlatform == Platform::NetBSD or HostPlatform == Platform::FreeBSD or
                                 HostPlatform == Platform::OpenBSD;
            Build::Action action;
            action.action               = Build::Action::Compile;
            action.parameters.generator = Build::Generator::Native;
            action.parameters.platform  = bsdHost ? Build::Platform::Linux : Build::Platform::NetBSD;
            const auto configure        = [](Build::Definition& definition, const Build::Parameters&) -> Result
            { return Result(definition.workspaces.push_back({"Workspace"})); };
            const BuildError error =
                bsdHost ? BuildError::ToolchainHostUnsupported : BuildError::ToolchainTargetUnsupported;
            SC_TEST_EXPECT(Build::Action::execute(action, configure).isError(BuildResultCategory, error));

            Build::Definition definition;
            action.parameters.platform  = Build::Platform::NetBSD;
            action.parameters.generator = Build::Generator::Make;
            SC_TEST_EXPECT(definition.configure("Workspace", action.parameters)
                               .isError(BuildResultCategory, BuildError::UnsupportedPlatform));
        }
        if (test_section("all library exports include Https"))
        {
            Build::Project project;
            SC_TEST_EXPECT(project.setRootDirectory(report.libraryRootDirectory.view()));
            SC_TEST_EXPECT(project.addExportAllLibraries());
            SC_TEST_EXPECT(
                project.exportLibraries.find([](const String& library) { return library.view() == "Https"; }));
            SC_TEST_EXPECT(project.files.compile.defines.find(
                [](const String& define) { return define.view() == "SC_EXPORT_LIBRARY_HTTPS=1"; }));
        }
    }

    SC_TOOLS_TEST_NO_INLINE void testBuildCLIParsing(Tools::Tool::Arguments& arguments, StringView (&args)[10])
    {
        using namespace SC::Tools;
        using namespace SC::Tools::detail;

        if (test_section("build cli parses objects-only source selection"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile-objects";
            args[0]             = "SCTest";
            args[1]             = "--exclude-sources";
            args[2]             = "Libraries/*";
            arguments.arguments = {args, 3};
            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::CompileObjects, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.action == Build::Action::CompileObjects);
            SC_TEST_EXPECT(action.projectName == "SCTest");
            SC_TEST_EXPECT(action.excludedSources == "Libraries/*");
        }
        if (test_section("build cli parses legacy positional arguments"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "Release";
            args[2]             = "native";
            args[3]             = "arm64";
            args[4]             = "quiet";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.projectName == "SCTest");
            SC_TEST_EXPECT(action.configurationName == "Release");
            SC_TEST_EXPECT(action.parameters.generator == Build::Generator::Native);
            SC_TEST_EXPECT(action.parameters.architecture == Build::Architecture::Arm64);
            SC_TEST_EXPECT(action.parameters.execution.outputMode.hasBeenSet());
            SC_TEST_EXPECT(action.parameters.execution.outputMode == Build::OutputMode::Quiet);
        }
        if (test_section("build cli parses named options and config aliases"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "-c";
            args[2]             = "d";
            args[3]             = "-g";
            args[4]             = "n";
            args[5]             = "--arch";
            args[6]             = "arm";
            args[7]             = "--quiet";
            arguments.arguments = {args, 8};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.projectName == "SCTest");
            SC_TEST_EXPECT(action.configurationName == "Debug");
            SC_TEST_EXPECT(action.parameters.generator == Build::Generator::Native);
            SC_TEST_EXPECT(action.parameters.architecture == Build::Architecture::Arm64);
            SC_TEST_EXPECT(action.parameters.execution.outputMode == Build::OutputMode::Quiet);
        }
        if (test_section("build cli defaults omitted generator to native"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            arguments.arguments = {args, 1};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.parameters.generator == Build::Generator::Native);
        }
        if (test_section("build cli maps generator default to native"))
        {
            arguments.tool      = "build";
            arguments.action    = "run";
            args[0]             = "SCTest";
            args[1]             = "--generator";
            args[2]             = "default";
            arguments.arguments = {args, 3};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Run, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.parameters.generator == Build::Generator::Native);
        }
        if (test_section("build cli selects native filc host architecture"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--toolchain";
            args[2]             = "filc";
            arguments.arguments = {args, 3};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
#if SC_PLATFORM_LINUX
            const Build::Architecture::Type hostArchitecture =
                HostInstructionSet == InstructionSet::ARM64 ? Build::Architecture::Arm64 : Build::Architecture::Intel64;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.parameters.toolchain.family == Build::Toolchain::FilC);
            SC_TEST_EXPECT(action.parameters.architecture == hostArchitecture);
            SC_TEST_EXPECT(action.parameters.toolchain.architecture == hostArchitecture);
            SC_TEST_EXPECT(action.parameters.targetMachine.architecture == hostArchitecture);
#else
            SC_TEST_EXPECT(not prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
#endif
        }
        if (test_section("build cli rejects filc architecture mismatch"))
        {
#if SC_PLATFORM_LINUX
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--toolchain";
            args[2]             = "filc";
            args[3]             = "--arch";
            args[4]             = HostInstructionSet == InstructionSet::ARM64 ? "intel64"_a8 : "arm64"_a8;
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(not prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
#endif
        }
        if (test_section("build cli parses Windows GNU target profiles"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--generator";
            args[2]             = "native";
            args[3]             = "--target";
            args[4]             = "windows-gnu-x86_64";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.parameters.generator == Build::Generator::Native);
            SC_TEST_EXPECT(action.parameters.platform == Build::Platform::Windows);
            SC_TEST_EXPECT(action.parameters.architecture == Build::Architecture::Intel64);
            SC_TEST_EXPECT(action.parameters.toolchain.family == Build::Toolchain::LLVMMingw);
            SC_TEST_EXPECT(action.parameters.targetMachine.platform == Build::Platform::Windows);
            SC_TEST_EXPECT(action.parameters.targetMachine.architecture == Build::Architecture::Intel64);
            SC_TEST_EXPECT(action.parameters.targetMachine.environment == Build::TargetEnvironment::WindowsGNU);
            SC_TEST_EXPECT(action.parameters.toolchain.targetTriple == "x86_64-w64-windows-gnu");
        }
        if (test_section("build cli parses Windows GNU arm64 target profiles"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--generator";
            args[2]             = "native";
            args[3]             = "--target";
            args[4]             = "windows-gnu-arm64";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.parameters.generator == Build::Generator::Native);
            SC_TEST_EXPECT(action.parameters.platform == Build::Platform::Windows);
            SC_TEST_EXPECT(action.parameters.architecture == Build::Architecture::Arm64);
            SC_TEST_EXPECT(action.parameters.toolchain.family == Build::Toolchain::LLVMMingw);
            SC_TEST_EXPECT(action.parameters.targetMachine.platform == Build::Platform::Windows);
            SC_TEST_EXPECT(action.parameters.targetMachine.architecture == Build::Architecture::Arm64);
            SC_TEST_EXPECT(action.parameters.targetMachine.environment == Build::TargetEnvironment::WindowsGNU);
            SC_TEST_EXPECT(action.parameters.toolchain.targetTriple == "aarch64-w64-windows-gnu");
        }
        if (test_section("build cli parses Linux glibc target profiles"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--generator";
            args[2]             = "native";
            args[3]             = "--target";
            args[4]             = "linux-glibc-x86_64";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.parameters.generator == Build::Generator::Native);
            SC_TEST_EXPECT(action.parameters.platform == Build::Platform::Linux);
            SC_TEST_EXPECT(action.parameters.architecture == Build::Architecture::Intel64);
            SC_TEST_EXPECT(action.parameters.toolchain.family == Build::Toolchain::Clang);
            SC_TEST_EXPECT(action.parameters.targetMachine.platform == Build::Platform::Linux);
            SC_TEST_EXPECT(action.parameters.targetMachine.architecture == Build::Architecture::Intel64);
            SC_TEST_EXPECT(action.parameters.targetMachine.environment == Build::TargetEnvironment::LinuxGlibc);
            SC_TEST_EXPECT(action.parameters.toolchain.targetTriple == "x86_64-unknown-linux-gnu");
        }
        if (test_section("build cli parses Linux musl arm64 target profiles"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--generator";
            args[2]             = "native";
            args[3]             = "--target";
            args[4]             = "linux-musl-arm64";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.parameters.generator == Build::Generator::Native);
            SC_TEST_EXPECT(action.parameters.platform == Build::Platform::Linux);
            SC_TEST_EXPECT(action.parameters.architecture == Build::Architecture::Arm64);
            SC_TEST_EXPECT(action.parameters.toolchain.family == Build::Toolchain::Clang);
            SC_TEST_EXPECT(action.parameters.targetMachine.platform == Build::Platform::Linux);
            SC_TEST_EXPECT(action.parameters.targetMachine.architecture == Build::Architecture::Arm64);
            SC_TEST_EXPECT(action.parameters.targetMachine.environment == Build::TargetEnvironment::LinuxMusl);
            SC_TEST_EXPECT(action.parameters.toolchain.targetTriple == "aarch64-unknown-linux-musl");
        }
        if (test_section("build cli parses Windows MSVC target profiles"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--generator";
            args[2]             = "native";
            args[3]             = "--target";
            args[4]             = "windows-msvc-x86_64";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.parameters.generator == Build::Generator::Native);
            SC_TEST_EXPECT(action.parameters.platform == Build::Platform::Windows);
            SC_TEST_EXPECT(action.parameters.architecture == Build::Architecture::Intel64);
            SC_TEST_EXPECT(action.parameters.toolchain.family == Build::Toolchain::MSVC);
            SC_TEST_EXPECT(action.parameters.targetMachine.platform == Build::Platform::Windows);
            SC_TEST_EXPECT(action.parameters.targetMachine.architecture == Build::Architecture::Intel64);
            SC_TEST_EXPECT(action.parameters.targetMachine.environment == Build::TargetEnvironment::WindowsMSVC);
        }
        if (test_section("build cli parses Windows MSVC arm64 target profiles"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--generator";
            args[2]             = "native";
            args[3]             = "--target";
            args[4]             = "windows-msvc-arm64";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.parameters.generator == Build::Generator::Native);
            SC_TEST_EXPECT(action.parameters.platform == Build::Platform::Windows);
            SC_TEST_EXPECT(action.parameters.architecture == Build::Architecture::Arm64);
            SC_TEST_EXPECT(action.parameters.toolchain.family == Build::Toolchain::MSVC);
            SC_TEST_EXPECT(action.parameters.targetMachine.platform == Build::Platform::Windows);
            SC_TEST_EXPECT(action.parameters.targetMachine.architecture == Build::Architecture::Arm64);
            SC_TEST_EXPECT(action.parameters.targetMachine.environment == Build::TargetEnvironment::WindowsMSVC);
        }
        if (test_section("build run parses runner selection"))
        {
            arguments.tool      = "build";
            arguments.action    = "run";
            args[0]             = "SCTest";
            args[1]             = "--target";
            args[2]             = "windows-gnu-x86_64";
            args[3]             = "--runner";
            args[4]             = "wine";
            args[5]             = "--runner-path";
            args[6]             = "/tmp/fake-wine";
            arguments.arguments = {args, 7};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Run, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.parameters.runner.type == Build::RunnerSpec::Wine);
            SC_TEST_EXPECT(action.parameters.runner.executable == "/tmp/fake-wine");
            SC_TEST_EXPECT(action.parameters.targetMachine.platform == Build::Platform::Windows);
        }
        if (test_section("build run parses qemu runner selection"))
        {
            arguments.tool      = "build";
            arguments.action    = "run";
            args[0]             = "SCTest";
            args[1]             = "--target";
            args[2]             = "linux-glibc-arm64";
            args[3]             = "--runner";
            args[4]             = "qemu";
            args[5]             = "--runner-path";
            args[6]             = "/tmp/fake-qemu-aarch64";
            arguments.arguments = {args, 7};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Run, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.parameters.runner.type == Build::RunnerSpec::QEMU);
            SC_TEST_EXPECT(action.parameters.runner.executable == "/tmp/fake-qemu-aarch64");
            SC_TEST_EXPECT(action.parameters.targetMachine.platform == Build::Platform::Linux);
            SC_TEST_EXPECT(action.parameters.targetMachine.environment == Build::TargetEnvironment::LinuxGlibc);
        }
        if (test_section("build cli parses raw target triple and sysroot overrides"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--triple";
            args[2]             = "aarch64-linux-musl";
            args[3]             = "--sysroot";
            args[4]             = "/opt/sysroots/linux-musl";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.parameters.toolchain.targetTriple == "aarch64-linux-musl");
            SC_TEST_EXPECT(action.parameters.toolchain.sysroot == "/opt/sysroots/linux-musl");
        }
        if (test_section("build cli raw triple override wins over target profile"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--target";
            args[2]             = "windows-gnu-x86_64";
            args[3]             = "--triple";
            args[4]             = "x86_64-custom-windows-gnu";
            args[5]             = "--sysroot";
            args[6]             = "/tmp/custom-windows-sysroot";
            arguments.arguments = {args, 7};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.parameters.toolchain.family == Build::Toolchain::LLVMMingw);
            SC_TEST_EXPECT(action.parameters.targetMachine.platform == Build::Platform::Windows);
            SC_TEST_EXPECT(action.parameters.targetMachine.environment == Build::TargetEnvironment::WindowsGNU);
            SC_TEST_EXPECT(action.parameters.toolchain.targetTriple == "x86_64-custom-windows-gnu");
            SC_TEST_EXPECT(action.parameters.toolchain.sysroot == "/tmp/custom-windows-sysroot");
        }
    }

    SC_TOOLS_TEST_NO_INLINE void testBuildCLIRejection(Tools::Tool::Arguments& arguments, StringView (&args)[10])
    {
        using namespace SC::Tools;
        using namespace SC::Tools::detail;

        if (test_section("build cli rejects incompatible generator for Windows GNU target profiles"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--generator";
            args[2]             = "make";
            args[3]             = "--target";
            args[4]             = "windows-gnu-x86_64";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(not prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
        }
        if (test_section("build cli rejects incompatible arch for Windows GNU target profiles"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--target";
            args[2]             = "windows-gnu-arm64";
            args[3]             = "--arch";
            args[4]             = "intel64";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(not prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
        }
        if (test_section("build cli rejects sysroot overrides for Windows MSVC target profiles"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--target";
            args[2]             = "windows-msvc-x86_64";
            args[3]             = "--sysroot";
            args[4]             = "/tmp/msvc";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(not prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
        }
        if (test_section("build cli rejects contradictory triples for Windows GNU target profiles"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--target";
            args[2]             = "windows-gnu-x86_64";
            args[3]             = "--triple";
            args[4]             = "aarch64-linux-musl";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(not prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
        }
        if (test_section("build cli rejects contradictory triples for Linux musl target profiles"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--target";
            args[2]             = "linux-musl-arm64";
            args[3]             = "--triple";
            args[4]             = "aarch64-unknown-linux-gnu";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(not prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
        }
        if (test_section("build cli rejects reserved abi selector"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--target";
            args[2]             = "linux-glibc-x86_64";
            args[3]             = "--abi";
            args[4]             = "gnu";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(not prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
        }
        if (test_section("build target profile selects native backend automatically"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--target";
            args[2]             = "windows-gnu-x86_64";
            arguments.arguments = {args, 3};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.parameters.generator == Build::Generator::Native);
            SC_TEST_EXPECT(action.parameters.toolchain.family == Build::Toolchain::LLVMMingw);
        }
        if (test_section("build cli parses utf16 legacy generator values"))
        {
            arguments.tool               = "build";
            arguments.action             = "compile";
            args[0]                      = "SCTest";
            args[1]                      = "Debug";
            const uint16_t vs2022Utf16[] = {'v', 's', '2', '0', '2', '2'};
            args[2]             = StringView({reinterpret_cast<const char*>(vs2022Utf16), sizeof(vs2022Utf16)}, false,
                                             StringEncoding::Utf16);
            arguments.arguments = {args, 3};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            const Result result = prepareBuildAction(Build::Action::Compile, arguments, action, storage, status);
            SC_TEST_EXPECT(action.parameters.generator == Build::Generator::VisualStudio2022);
            switch (HostPlatform)
            {
            case Platform::NetBSD:
            case Platform::OpenBSD:
            case Platform::FreeBSD:
                SC_TEST_EXPECT(result.isError(BuildResultCategory, BuildError::InvalidOptionCombination));
                break;
            default:
                SC_TEST_EXPECT(result);
                SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
                break;
            }
        }
        if (test_section("build cli named options override legacy positional values"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "Release";
            args[2]             = "make";
            args[3]             = "arm64";
            args[4]             = "quiet";
            args[5]             = "--config";
            args[6]             = "Debug";
            args[7]             = "--generator";
            args[8]             = "native";
            args[9]             = "-v";
            arguments.arguments = {args, 10};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.configurationName == "Debug");
            SC_TEST_EXPECT(action.parameters.generator == Build::Generator::Native);
            SC_TEST_EXPECT(action.parameters.architecture == Build::Architecture::Arm64);
            SC_TEST_EXPECT(action.parameters.execution.outputMode == Build::OutputMode::Verbose);
        }
        if (test_section("build cli keeps run forwarding after terminator"))
        {
            arguments.tool      = "build";
            arguments.action    = "run";
            args[0]             = "SCTest";
            args[1]             = "--config";
            args[2]             = "Release";
            args[3]             = "--";
            args[4]             = "--test";
            args[5]             = "BuildTest";
            arguments.arguments = {args, 6};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Error;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Run, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.configurationName == "Release");
            SC_TEST_EXPECT(action.additionalArguments.sizeInElements() == 2);
            SC_TEST_EXPECT(action.additionalArguments[0] == "--test");
            SC_TEST_EXPECT(action.additionalArguments[1] == "BuildTest");
        }
        if (test_section("build run rejects Wine for native targets"))
        {
            arguments.tool      = "build";
            arguments.action    = "run";
            args[0]             = "SCTest";
            args[1]             = "--runner";
            args[2]             = "wine";
            arguments.arguments = {args, 3};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(not prepareBuildAction(Build::Action::Run, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
        }
#if SC_PLATFORM_LINUX
        if (test_section("build run accepts direct Linux native architecture translation"))
        {
            arguments.tool      = "build";
            arguments.action    = "run";
            args[0]             = "SCTest";
            args[1]             = "--arch";
            args[2]             = "intel64";
            args[3]             = "--runner";
            args[4]             = "none";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Run, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.parameters.targetMachine.platform == Build::Platform::Linux);
            SC_TEST_EXPECT(action.parameters.targetMachine.environment == Build::TargetEnvironment::Native);
            SC_TEST_EXPECT(action.parameters.targetMachine.architecture == Build::Architecture::Intel64);
        }
#endif
        if (test_section("build run accepts auto-run for Windows GNU arm64"))
        {
            arguments.tool      = "build";
            arguments.action    = "run";
            args[0]             = "SCTest";
            args[1]             = "--target";
            args[2]             = "windows-gnu-arm64";
            arguments.arguments = {args, 3};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Run, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
        }
        if (test_section("build run accepts qemu for Linux arm64 targets"))
        {
            arguments.tool      = "build";
            arguments.action    = "run";
            args[0]             = "SCTest";
            args[1]             = "--target";
            args[2]             = "linux-musl-arm64";
            args[3]             = "--runner";
            args[4]             = "qemu";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Run, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
        }
        if (test_section("build run rejects qemu for Windows targets"))
        {
            arguments.tool      = "build";
            arguments.action    = "run";
            args[0]             = "SCTest";
            args[1]             = "--target";
            args[2]             = "windows-gnu-x86_64";
            args[3]             = "--runner";
            args[4]             = "qemu";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(not prepareBuildAction(Build::Action::Run, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
        }
        if (test_section("build run rejects runner none for foreign targets"))
        {
            arguments.tool      = "build";
            arguments.action    = "run";
            args[0]             = "SCTest";
            args[1]             = "--target";
            args[2]             = "windows-gnu-x86_64";
            args[3]             = "--runner";
            args[4]             = "none";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(not prepareBuildAction(Build::Action::Run, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
        }
        if (test_section("build run rejects Wine for Linux targets"))
        {
            arguments.tool      = "build";
            arguments.action    = "run";
            args[0]             = "SCTest";
            args[1]             = "--target";
            args[2]             = "linux-glibc-x86_64";
            args[3]             = "--runner";
            args[4]             = "wine";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(not prepareBuildAction(Build::Action::Run, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
        }
        if (test_section("build run rejects custom runner without runner-path"))
        {
            arguments.tool      = "build";
            arguments.action    = "run";
            args[0]             = "SCTest";
            args[1]             = "--target";
            args[2]             = "windows-gnu-x86_64";
            args[3]             = "--runner";
            args[4]             = "custom";
            arguments.arguments = {args, 5};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(not prepareBuildAction(Build::Action::Run, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
        }
        if (test_section("build cli help is handled without executing builds"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "--help";
            arguments.arguments = {args, 1};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::HelpRequested);
        }
        if (test_section("build cli help addendum documents cross targets"))
        {
            String text = StringEncoding::Utf8;
            SC_TEST_EXPECT(writeBuildHelpAddendumToString(Build::Action::Run, text));
            SC_TEST_EXPECT(StringView(text.view()).containsString("windows-gnu-x86_64"));
            SC_TEST_EXPECT(StringView(text.view()).containsString("windows-gnu-arm64"));
            SC_TEST_EXPECT(StringView(text.view()).containsString("windows-msvc-x86_64"));
            SC_TEST_EXPECT(StringView(text.view()).containsString("windows-msvc-arm64"));
            SC_TEST_EXPECT(StringView(text.view()).containsString("linux-glibc-x86_64"));
            SC_TEST_EXPECT(StringView(text.view()).containsString("linux-musl-arm64"));
            SC_TEST_EXPECT(StringView(text.view()).containsString("Current native-backend support matrix"));
            SC_TEST_EXPECT(
                StringView(text.view()).containsString("macOS -> linux-glibc-arm64: build=supported, run=not-yet"));
            SC_TEST_EXPECT(
                StringView(text.view()).containsString("--abi is reserved for a future public ABI selector"));
            SC_TEST_EXPECT(
                StringView(text.view()).containsString("--triple overrides the resolved compiler target triple"));
            SC_TEST_EXPECT(StringView(text.view()).containsString("Fil-C is toolchain-only for now"));
            SC_TEST_EXPECT(StringView(text.view()).containsString("Arguments after -- are forwarded"));
        }
        if (test_section("build cli rejects unknown options"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "--wat";
            arguments.arguments = {args, 1};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            const Result            invalidArguments =
                prepareBuildAction(Build::Action::Compile, arguments, action, storage, status);
            SC_TEST_EXPECT(invalidArguments.isError(BuildResultCategory, BuildError::InvalidArguments));
            SC_TEST_EXPECT(status == BuildCLIStatus::Error);
        }
        if (test_section("build cli passes configuration names through unchanged"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "--config";
            args[2]             = "DebugCoverage";
            arguments.arguments = {args, 3};

            Build::Action           action;
            BuildCLIResolvedStorage storage;
            BuildCLIStatus          status = BuildCLIStatus::Ready;
            SC_TEST_EXPECT(prepareBuildAction(Build::Action::Compile, arguments, action, storage, status));
            SC_TEST_EXPECT(status == BuildCLIStatus::Ready);
            SC_TEST_EXPECT(action.configurationName == "DebugCoverage");
        }
    }

    SC_TOOLS_TEST_NO_INLINE void testHeavyTools(Tools::Tool::Arguments& arguments, StringView (&args)[10],
                                                bool                    runHeavySections)
    {
        using namespace SC::Tools;
        using namespace SC::Tools::detail;

        if (runHeavySections and test_section("coverage"))
        {
            arguments.tool      = "build";
            arguments.action    = "coverage";
            args[0]             = "SCTest";
            args[1]             = "DebugCoverage";
            arguments.arguments = {args, 2};
            SC_TEST_EXPECT(runBuildTool(arguments));
        }
        if (runHeavySections and test_section("compile"))
        {
            arguments.tool      = "build";
            arguments.action    = "compile";
            args[0]             = "SCTest";
            args[1]             = "Debug";
            arguments.arguments = {args, 2};
            SC_TEST_EXPECT(runBuildTool(arguments));
        }
        if (runHeavySections and test_section("run"))
        {
            arguments.tool      = "build";
            arguments.action    = "run";
            args[0]             = "SCTest";
            args[1]             = "Debug";
            arguments.arguments = {args, 2};
            SC_TEST_EXPECT(runBuildTool(arguments));
        }
        if (runHeavySections and test_section("build documentation"))
        {
            arguments.tool      = "build";
            arguments.action    = "documentation";
            arguments.arguments = {};
            SC_TEST_EXPECT(runBuildTool(arguments));
        }
        if (runHeavySections and test_section("install doxygen-awesome-css"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "doxygen-awesome-css";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments));
        }
        if (runHeavySections and test_section("install doxygen"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "doxygen";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments));
        }
#if SC_PLATFORM_LINUX
        if (HostInstructionSet == InstructionSet::ARM64 and
            test_section("install doxygen rejects unsupported architecture"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "doxygen";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments).isError(PackageResultCategory,
                                                             PackageError::InstallerArchitectureUnsupported));
        }
#endif
        if (runHeavySections and test_section("install clang"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "clang";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments));
        }
    }

    SC_TOOLS_TEST_NO_INLINE void testPackageInputs(Tools::Tool::Arguments& arguments, StringView (&args)[10],
                                                   StringPath&             outputDirectory)
    {
        using namespace SC::Tools;
        using namespace SC::Tools::detail;

        if (test_section("import package option errors"))
        {
            arguments.tool           = "package";
            arguments.action         = "install";
            const StringView names[] = {"qemu", "filc", "zlib-filc"};
            for (StringView name : names)
            {
                args[0]             = name;
                args[1]             = "--import-directory";
                arguments.arguments = {args, 2};
                SC_TEST_EXPECT(runPackageTool(arguments).isError(PackageResultCategory,
                                                                 PackageError::ImportDirectoryValueMissing));
                args[1] = "--unknown";
                SC_TEST_EXPECT(
                    runPackageTool(arguments).isError(PackageResultCategory, PackageError::UnknownInstallOption));
                args[1]             = "first-import";
                args[2]             = "extra-import";
                arguments.arguments = {args, 3};
                SC_TEST_EXPECT(
                    runPackageTool(arguments).isError(PackageResultCategory, PackageError::UnexpectedInstallArgument));
                args[1]             = "--import-directory";
                args[2]             = "first-import";
                args[3]             = "extra-import";
                arguments.arguments = {args, 4};
                SC_TEST_EXPECT(
                    runPackageTool(arguments).isError(PackageResultCategory, PackageError::UnexpectedInstallArgument));
            }
        }
        if (test_section("install filc rejects missing import-directory value"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "filc";
            args[1]             = "--import-directory";
            arguments.arguments = {args, 2};
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::ImportDirectoryValueMissing));
        }
#if SC_PLATFORM_LINUX
        if (test_section("install filc reports missing imported directory"))
        {
            String missingDirectory = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(missingDirectory, {outputDirectory.view(), "missing-filc-import"}));
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "filc";
            args[1]             = "--import-directory";
            args[2]             = missingDirectory.view();
            arguments.arguments = {args, 3};
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::ImportDirectoryMissing));
        }
#else
        if (test_section("install filc reports unsupported host"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "filc";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::InstallerHostUnsupported));
        }
        if (test_section("install zlib-filc reports unsupported host"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "zlib-filc";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::InstallerHostUnsupported));
        }
        if (test_section("install curl-filc reports unsupported host"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "curl-filc";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::InstallerHostUnsupported));
        }
        if (test_section("install Fil-C TLS dependencies reports unsupported host"))
        {
            const StringView names[] = {"openssl-filc", "nghttp2-filc"};
            for (StringView name : names)
            {
                arguments.tool      = "package";
                arguments.action    = "install";
                args[0]             = name;
                arguments.arguments = {args, 1};
                SC_TEST_EXPECT(
                    runPackageTool(arguments).isError(PackageResultCategory, PackageError::InstallerHostUnsupported));
            }
        }
#endif
        if (test_section("Fil-C TLS dependency registry and option validation"))
        {
            const StringView names[] = {"openssl-filc", "nghttp2-filc"};
            for (StringView name : names)
            {
                const PackageRegistryEntry* entry = builtinPackageRegistry().find(name);
                SC_TEST_EXPECT(entry != nullptr);
                if (entry)
                {
                    SC_TEST_EXPECT(entry->kind == PackageKind::Library);
                    SC_TEST_EXPECT(not entry->supportsImport);
                }
                arguments.tool      = "package";
                arguments.action    = "install";
                args[0]             = name;
                args[1]             = "--unknown";
                arguments.arguments = {args, 2};
                SC_TEST_EXPECT(
                    runPackageTool(arguments).isError(PackageResultCategory, PackageError::UnknownInstallOption));
            }
        }
        if (test_section("curl-filc registry exports runtime library"))
        {
            const PackageRegistryEntry* entry = builtinPackageRegistry().find("curl-filc");
            SC_TEST_EXPECT(entry != nullptr);
            if (entry)
            {
                SC_TEST_EXPECT(entry->kind == PackageKind::Library);
                SC_TEST_EXPECT(entry->installedName == "curl_filc"_a8);
            }
        }
        if (test_section("install curl-filc rejects unknown option"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "curl-filc";
            args[1]             = "--unknown";
            arguments.arguments = {args, 2};
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::UnknownInstallOption));
        }
        if (test_section("install filc rejects unknown option"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "filc";
            args[1]             = "--unknown";
            args[2]             = "value";
            arguments.arguments = {args, 3};
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::UnknownInstallOption));
        }
        if (test_section("install zlib-filc rejects missing import-directory value"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "zlib-filc";
            args[1]             = "--import-directory";
            arguments.arguments = {args, 2};
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::ImportDirectoryValueMissing));
        }
        if (test_section("install zlib-filc rejects unknown option"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "zlib-filc";
            args[1]             = "--unknown";
            args[2]             = "value";
            arguments.arguments = {args, 3};
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::UnknownInstallOption));
        }
        if (test_section("install msvc rejects missing wine option value"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "msvc";
            args[1]             = "--wine";
            arguments.arguments = {args, 2};
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::RunnerPathValueMissing));
        }
        if (test_section("install msvc rejects unknown option"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "msvc";
            args[1]             = "--unknown";
            args[2]             = "value";
            arguments.arguments = {args, 3};
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::UnknownInstallOption));
        }
        if (test_section("install qemu rejects missing import-directory value"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "qemu";
            args[1]             = "--import-directory";
            arguments.arguments = {args, 2};
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::ImportDirectoryValueMissing));
        }
        if (test_section("install qemu validates host and import directory"))
        {
            String missingDirectory = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(missingDirectory, {outputDirectory.view(), "missing-qemu-import"}));
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "qemu";
            args[1]             = "--import-directory";
            args[2]             = missingDirectory.view();
            arguments.arguments = {args, 3};
            const auto expected = qemuPackageDirectory().isEmpty() ? PackageError::InstallerHostUnsupported
                                                                   : PackageError::ImportDirectoryMissing;
            SC_TEST_EXPECT(runPackageTool(arguments).isError(PackageResultCategory, expected));
        }
        if (test_section("install qemu rejects unknown option"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "qemu";
            args[1]             = "--unknown";
            args[2]             = "value";
            arguments.arguments = {args, 3};
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::UnknownInstallOption));
        }
        if (test_section("install qemu rejects extra positional argument"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "qemu";
            args[1]             = "first-import";
            args[2]             = "second-import";
            arguments.arguments = {args, 3};
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::UnexpectedInstallArgument));
        }
        if (test_section("linux sysroot installers reject unsupported architecture"))
        {
            Package          package;
            LinuxSysrootSpec spec;
            spec.architecture = InstructionSet::Intel32;
            spec.environment  = LinuxSysrootSpec::Glibc;
            SC_TEST_EXPECT(installLinuxSysroot(outputDirectory.view(), outputDirectory.view(), spec, package)
                               .isError(PackageResultCategory, PackageError::InstallerArchitectureUnsupported));
            spec.environment = LinuxSysrootSpec::Musl;
            SC_TEST_EXPECT(installLinuxSysroot(outputDirectory.view(), outputDirectory.view(), spec, package)
                               .isError(PackageResultCategory, PackageError::InstallerArchitectureUnsupported));
        }
        if (test_section("package download validates required inputs"))
        {
            Download        download;
            Package         package;
            CustomFunctions functions;
            SC_TEST_EXPECT(packageInstall(download, package, functions)
                               .isError(PackageResultCategory, PackageError::PackageNameRequired));
            download.packageName = "fixture";
            SC_TEST_EXPECT(packageInstall(download, package, functions)
                               .isError(PackageResultCategory, PackageError::DownloadVersionMissing));
            download.packageVersion  = "1";
            download.packagePlatform = SmallString<255>();
            SC_TEST_EXPECT(packageInstall(download, package, functions)
                               .isError(PackageResultCategory, PackageError::DownloadPlatformMissing));
            download.packagePlatform = "test";
            SC_TEST_EXPECT(packageInstall(download, package, functions)
                               .isError(PackageResultCategory, PackageError::DownloadURLMissing));
            download.url = "unused";
            SC_TEST_EXPECT(packageInstall(download, package, functions)
                               .isError(PackageResultCategory, PackageError::DownloadHashMissing));
        }
        if (test_section("package source hash mismatch has identity"))
        {
            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));
            String sourcePath = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(sourcePath, {outputDirectory.view(), "hash-fixture.txt"}));
            SC_TEST_EXPECT(fs.writeString(sourcePath.view(), "fixture"));
            SC_TEST_EXPECT(checkFileHash(sourcePath.view(), Hashing::TypeSHA256, "invalid")
                               .isError(PackageResultCategory, PackageError::SourceHashMismatch));
        }
#if SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD
        if (test_section("package download validates fetched bytes"))
        {
            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));
            String source  = StringEncoding::Utf8;
            String fetched = StringEncoding::Utf8;
            String url     = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(source, {outputDirectory.view(), "download-source.txt"}));
            SC_TEST_EXPECT(Path::join(fetched, {outputDirectory.view(), "download-result.txt"}));
            SC_TEST_EXPECT(StringBuilder::format(url, "file://localhost{}", source.view()));
            SC_TEST_EXPECT(fs.writeString(source.view(), "abc"));
            const StringView hash = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
            SC_TEST_EXPECT(downloadFileHash(url.view(), fetched.view(), Hashing::TypeSHA256, hash));
            SC_TEST_EXPECT(fs.writeString(source.view(), "changed"));
            SC_TEST_EXPECT(downloadFileHash(url.view(), fetched.view(), Hashing::TypeSHA256, hash));
            SC_TEST_EXPECT(fs.removeFile(fetched.view()));
            SC_TEST_EXPECT(downloadFileHash(url.view(), fetched.view(), Hashing::TypeSHA256, hash)
                               .isError(PackageResultCategory, PackageError::SourceHashMismatch));
        }
#endif
        if (test_section("pinned Git package validates the full revision"))
        {
            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));
            String source = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(source, {outputDirectory.view(), "pinned-git-source"}));
            SC_TEST_EXPECT(fs.makeDirectory(source.view()));
            auto git = [&](Span<const StringSpan> command, String& output) -> Result
            {
                Process process;
                SC_TRY(configurePackageGitProcess(process));
                SC_TRY(process.setWorkingDirectory(source.view()));
                SC_TRY(process.exec(command, output).toResult());
                return Result(process.getExitStatus() == 0);
            };
            String           revision = StringEncoding::Utf8;
            const StringSpan init[]   = {"git", "init"};
            SC_TEST_EXPECT(git(init, revision));
            const StringSpan commit[] = {"git",
                                         "-c",
                                         "user.name=Package Test",
                                         "-c",
                                         "user.email=package-test@example.com",
                                         "-c",
                                         "commit.gpgsign=false",
                                         "commit",
                                         "--allow-empty",
                                         "-m",
                                         "Fixture"};
            SC_TEST_EXPECT(git(commit, revision));
            revision                = "";
            const StringSpan head[] = {"git", "rev-parse", "HEAD"};
            SC_TEST_EXPECT(git(head, revision));
            const auto hash = StringView(revision.view()).trimWhiteSpaces();
            SC_TEST_EXPECT(hash.sizeInBytes() > 7);
            if (hash.sizeInBytes() <= 7)
                return;
            const StringView prefix = hash.sliceStartLength(0, 7);
            Download         download;
            download.packageVersion = prefix;
            download.shallowClone   = hash;
            SC_TEST_EXPECT(verifyGitCommitForDirectory(download, source.view()));

            // The fake pin shares the display prefix with the installed revision.
            download.shallowClone =
                format("{}{}", hash.sliceStartLength(0, hash.sizeInBytes() - 1), hash.endsWith("0") ? "1" : "0");
            SC_TEST_EXPECT(verifyGitCommitForDirectory(download, source.view())
                               .isError(PackageResultCategory, PackageError::SourceRevisionMismatch));
        }
#if SC_PLATFORM_APPLE
        if (test_section("package source revision mismatch has identity"))
        {
            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));
            String gitPath = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(gitPath, {report.libraryRootDirectory.view(), ".git"}));
            if (fs.exists(gitPath.view()))
            {
                Download download;
                download.packageVersion = "nonmatching-revision";
                SC_TEST_EXPECT(verifyGitCommitForDirectory(download, report.libraryRootDirectory.view())
                                   .isError(PackageResultCategory, PackageError::SourceRevisionMismatch));
            }
        }
#endif
#if !SC_PLATFORM_LINUX
        if (test_section("linux wine installers reject unsupported host"))
        {
            Package package;
            SC_TEST_EXPECT(installLinuxWineRunner(outputDirectory.view(), outputDirectory.view(), package)
                               .isError(PackageResultCategory, PackageError::InstallerHostUnsupported));
            SC_TEST_EXPECT(installLinuxNativeArm64WineRunner(outputDirectory.view(), outputDirectory.view(), package)
                               .isError(PackageResultCategory, PackageError::InstallerHostUnsupported));
        }
#endif
#if SC_PLATFORM_WINDOWS
        if (test_section("wine installer rejects unsupported host"))
        {
            Package package;
            SC_TEST_EXPECT(installWineStableRunner(outputDirectory.view(), outputDirectory.view(), package)
                               .isError(PackageResultCategory, PackageError::InstallerHostUnsupported));
        }
        if (test_section("install llvm-mingw reports unsupported host"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "llvm-mingw";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::InstallerHostUnsupported));
        }
#endif
    }

    SC_TOOLS_TEST_NO_INLINE void testPackageCommands(Tools::Tool::Arguments& arguments, StringView (&args)[10],
                                                     StringPath&             outputDirectory)
    {
        using namespace SC::Tools;
        using namespace SC::Tools::detail;

        if (test_section("package list is available"))
        {
            arguments.tool      = "package";
            arguments.action    = "list";
            arguments.arguments = {};
            SC_TEST_EXPECT(runPackageTool(arguments));
        }
        if (test_section("package help is available"))
        {
            arguments.tool      = "package";
            arguments.action    = "help";
            arguments.arguments = {};
            SC_TEST_EXPECT(runPackageTool(arguments));
        }
        if (test_section("package install help is available"))
        {
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "--help";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments));
        }
        if (test_section("package info describes llvm"))
        {
            arguments.tool      = "package";
            arguments.action    = "info";
            args[0]             = "llvm";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments));
        }
        if (test_section("package info exposes custom adapter phases"))
        {
            arguments.tool      = "package";
            arguments.action    = "info";
            args[0]             = "msvc";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments));
        }
        if (test_section("package info describes Taskflow benchmarks"))
        {
            arguments.tool      = "package";
            arguments.action    = "info";
            args[0]             = "taskflow-benchmarks";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments));

            const PackageRegistryEntry* entry = builtinPackageRegistry().find("taskflow-benchmarks");
            SC_TEST_EXPECT(entry != nullptr);
            SC_TEST_EXPECT(entry->kind == PackageKind::Asset);
            SC_TEST_EXPECT(entry->exports.sizeInElements() == 1);
            SC_TEST_EXPECT(entry->exports[0].kind == PackageExportKind::Asset);
            SC_TEST_EXPECT(entry->exports[0].name == PackageExport::TaskflowBenchmarksRoot);
        }
        if (test_section("package info describes JSONTestSuite corpus"))
        {
            arguments.tool      = "package";
            arguments.action    = "info";
            args[0]             = "json-test-suite";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments));
        }
        if (test_section("package info rejects unknown package"))
        {
            arguments.tool      = "package";
            arguments.action    = "info";
            args[0]             = "no-such-package";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments).isError(PackageResultCategory, PackageError::UnknownPackage));
        }
        if (test_section("package registry enforces unique bounded entries"))
        {
            PackageRegistryEntry   storage[1];
            PackageRegistryBuilder builder = {{storage, 1}};
            PackageRegistryEntry   first   = {};
            first.name                     = "first";
            first.installedName            = "first";
            first.kind                     = PackageKind::Tool;
            first.description              = "fixture";
            first.variants                 = "host";
            first.source                   = "test";
            SC_TEST_EXPECT(builder.add(first));
            SC_TEST_EXPECT(builder.add(first).isError(PackageResultCategory, PackageError::DuplicateRegistryEntry));
            first.name = "second";
            SC_TEST_EXPECT(builder.add(first).isError(PackageResultCategory, PackageError::RegistryCapacityExceeded));
        }
        if (test_section("package cli reports required inputs and unsupported action"))
        {
            arguments.tool      = "package";
            arguments.action    = "repair";
            arguments.arguments = {};
            SC_TEST_EXPECT(runPackageTool(arguments).isError(PackageResultCategory, PackageError::PackageNameRequired));

            arguments.action = "not-an-action";
            SC_TEST_EXPECT(runPackageTool(arguments).isError(PackageResultCategory, PackageError::UnsupportedAction));
        }
        if (test_section("package commands accept external registry"))
        {
            static constexpr PackageRegistryExport fakeExports[] = {
                {PackageExportKind::Tool, "fake-tool"},
                {PackageExportKind::Capability, "tool.fake"},
            };
            static constexpr StringView fakePhases[] = {
                "installFakeRegistryPackage",
                "writeReceipt",
            };
            const PackageRegistryEntry fakeEntry = {
                "fake", "external-fake", PackageKind::Tool, "External package registry fixture", "host", "test fixture",
                false,  fakeExports,     fakePhases,        installFakeRegistryPackage};
            PackageRegistryEntry   registryStorage[32];
            PackageRegistryBuilder registryBuilder = {{registryStorage, 32}};
            SC_TEST_EXPECT(addBuiltinPackages(registryBuilder));
            SC_TEST_EXPECT(registryBuilder.add(fakeEntry));
            const PackageRegistry registry = registryBuilder.registry();
            Package               package;

            SC_TEST_EXPECT(registry.find("clang") != nullptr);
            SC_TEST_EXPECT(registry.find("fake") != nullptr);

            arguments.tool      = "package";
            arguments.action    = "list";
            arguments.arguments = {};
            SC_TEST_EXPECT(runPackageTool(arguments, registry));

            arguments.action    = "info";
            args[0]             = "fake";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments, registry));

            arguments.action    = "install";
            args[0]             = "fake";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments, registry, &package));

            String resolved = StringEncoding::Utf8;
            String expected = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(expected, {package.installDirectoryLink.view(), "bin", "fake-tool"}));
            SC_TEST_EXPECT(resolvePackageCapabilityPath(package.installDirectoryLink.view(), "tool.fake", resolved));
            SC_TEST_EXPECT(resolved.view() == expected.view());

            arguments.action    = "status";
            args[0]             = "fake";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments, registry));

            arguments.action    = "exports";
            args[0]             = "fake";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments, registry));

            arguments.action    = "receipt";
            args[0]             = "fake";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments, registry));

            arguments.action    = "verify";
            args[0]             = "fake";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments, registry));

            static constexpr PackageRegistryExport missingExports[] = {
                {PackageExportKind::Tool, "missing-tool"},
            };
            const PackageRegistryEntry badEntry    = {"fake-missing",
                                                      "external-fake",
                                                      PackageKind::Tool,
                                                      "External package registry fixture with a mismatched contract",
                                                      "host",
                                                      "test fixture",
                                                      false,
                                                      missingExports,
                                                      fakePhases,
                                                      installFakeRegistryPackage};
            const PackageRegistry      badRegistry = {{&badEntry, 1}};
            args[0]                                = "fake-missing";
            SC_TEST_EXPECT(runPackageTool(arguments, badRegistry)
                               .isError(PackageResultCategory, PackageError::RegistryExportMissing));

            arguments.action = "repair";
            args[0]          = "fake";
            SC_TEST_EXPECT(
                runPackageTool(arguments, registry).isError(PackageResultCategory, PackageError::RepairUnsupported));

            arguments.action = "doctor";
            args[0]          = "fake";
            SC_TEST_EXPECT(runPackageTool(arguments, registry));
            args[0] = "fake-missing";
            SC_TEST_EXPECT(runPackageTool(arguments, badRegistry));
        }
#if !SC_PLATFORM_WINDOWS
        testQEMURepair(arguments, args, outputDirectory);
#endif
        if (test_section("package repair migrates llvm-mingw compiler exports"))
        {
            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));

            String packagesRoot = StringEncoding::Utf8;
            String packageRoot  = StringEncoding::Utf8;
            String binRoot      = StringEncoding::Utf8;
            String x64C         = StringEncoding::Utf8;
            String x64CXX       = StringEncoding::Utf8;
            String arm64C       = StringEncoding::Utf8;
            String arm64CXX     = StringEncoding::Utf8;
            String ar           = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(packagesRoot, {outputDirectory.view(), PackagesInstallDirectory}));
            SC_TEST_EXPECT(Path::join(packageRoot, {packagesRoot.view(), "llvm-mingw"}));
            SC_TEST_EXPECT(Path::join(binRoot, {packageRoot.view(), "bin"}));
            SC_TEST_EXPECT(Path::join(x64C, {binRoot.view(), "x86_64-w64-mingw32-clang"}));
            SC_TEST_EXPECT(Path::join(x64CXX, {binRoot.view(), "x86_64-w64-mingw32-clang++"}));
            SC_TEST_EXPECT(Path::join(arm64C, {binRoot.view(), "aarch64-w64-mingw32-clang"}));
            SC_TEST_EXPECT(Path::join(arm64CXX, {binRoot.view(), "aarch64-w64-mingw32-clang++"}));
            SC_TEST_EXPECT(Path::join(ar, {binRoot.view(), "llvm-ar"}));
            if (fs.existsAndIsDirectory(packageRoot.view()))
            {
                SC_TEST_EXPECT(fs.removeDirectoriesRecursive(packageRoot.view()));
            }
            SC_TEST_EXPECT(fs.makeDirectoryRecursive(binRoot.view()));
            SC_TEST_EXPECT(fs.writeString(x64C.view(), "fake"));
            SC_TEST_EXPECT(fs.writeString(x64CXX.view(), "fake"));
            SC_TEST_EXPECT(fs.writeString(arm64C.view(), "fake"));
            SC_TEST_EXPECT(fs.writeString(arm64CXX.view(), "fake"));
            SC_TEST_EXPECT(fs.writeString(ar.view(), "fake"));

            Package package;
            package.installDirectoryLink = packageRoot.view();
            PackageReceiptInfo info;
            info.packageName                     = "llvm-mingw";
            info.packageVersion                  = "old";
            info.recipeVersion                   = "1";
            info.hostPlatform                    = "test";
            info.packageVariant                  = "host";
            info.source                          = "test";
            info.sourceHash                      = "";
            info.validation                      = "passed";
            const StringView phases[]            = {"writeReceipt"};
            info.phases                          = phases;
            const PackageReceiptExport exports[] = {
                {PackageExportKind::Tool, PackageExport::LLVMMinGWClang_X86_64, "bin/x86_64-w64-mingw32-clang"},
                {PackageExportKind::Tool, PackageExport::LLVMMinGWClangArm64, "bin/aarch64-w64-mingw32-clang"},
            };
            SC_TEST_EXPECT(writePackageReceipt(package, info, exports));

            arguments.tool      = "package";
            arguments.action    = "repair";
            args[0]             = "llvm-mingw";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments));

            String resolved = StringEncoding::Utf8;
            SC_TEST_EXPECT(
                resolvePackageExportPath(packageRoot.view(), PackageExport::LLVMMinGWClangXXArm64, resolved));
            SC_TEST_EXPECT(StringView(resolved.view()).endsWith("aarch64-w64-mingw32-clang++"));
            SC_TEST_EXPECT(resolvePackageCapabilityPath(packageRoot.view(), PackageCapability::ToolchainWindowsGNUArm64,
                                                        resolved));
            SC_TEST_EXPECT(StringView(resolved.view()).endsWith("aarch64-w64-mingw32-clang"));
        }
        ProcessEnvironment archiveEnvironment;
        StringSpan         archiveURL;
        if (archiveEnvironment.get("SC_TEST_PACKAGE_ARCHIVE_URL", archiveURL) and
            test_section("package commands install pinned archive"))
        {
            StringSpan digest;
            SC_TEST_EXPECT(archiveEnvironment.get("SC_TEST_PACKAGE_ARCHIVE_SHA256", digest) and
                           digest.sizeInBytes() == 64);
            if (digest.sizeInBytes() != 64)
                return;

            const PackageReceiptExport exports[] = {{PackageExportKind::Asset, "fixture", "payload.txt"}};
            PackageRecipe              recipe;
            recipe.download.url           = archiveURL;
            recipe.download.expectedHash  = digest;
            recipe.download.hashType      = Hashing::TypeSHA256;
            recipe.exports                = exports;
            recipe.functions.testFunction = [](const Download&, const Package& package) -> Result
            {
                FileSystem fs;
                SC_TRY(fs.init(package.installDirectoryLink.view()));
                String payload = StringEncoding::Utf8;
                SC_TRY(fs.read("payload.txt", payload));
                return Result(payload.view() == "archive fixture");
            };
            const PackageRegistryEntry entry    = {"archive-fixture",
                                                   "archive-fixture",
                                                   PackageKind::Asset,
                                                   "Pinned archive fixture",
                                                   "host",
                                                   "loopback fixture",
                                                   false,
                                                   {},
                                                   {},
                                                   nullptr,
                                                   &recipe};
            const PackageRegistry      registry = {{&entry, 1}};
            Package                    package;
            arguments.tool             = "package";
            args[0]                    = "archive-fixture";
            arguments.arguments        = {args, 1};
            const StringView actions[] = {"install", "verify", "doctor", "receipt", "exports", "install"};
            for (StringView action : actions)
            {
                arguments.action = action;
                SC_TEST_EXPECT(runPackageTool(arguments, registry, &package));
            }
            String resolved = StringEncoding::Utf8;
            SC_TEST_EXPECT(resolvePackageExportPath(package.installDirectoryLink.view(), "fixture", resolved));
            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));
            String payload = StringEncoding::Utf8;
            SC_TEST_EXPECT(fs.read(resolved.view(), payload));
            SC_TEST_EXPECT(payload.view() == "archive fixture");
        }
        if (test_section("package commands accept external copy recipe"))
        {
            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));

            String sourceRoot = StringEncoding::Utf8;
            String binRoot    = StringEncoding::Utf8;
            String toolPath   = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(sourceRoot, {outputDirectory.view(), "ExternalCopyRecipeSource"}));
            SC_TEST_EXPECT(Path::join(binRoot, {sourceRoot.view(), "bin"}));
            SC_TEST_EXPECT(Path::join(toolPath, {binRoot.view(), "fake-tool"}));
            if (fs.existsAndIsDirectory(sourceRoot.view()))
            {
                SC_TEST_EXPECT(fs.removeDirectoriesRecursive(sourceRoot.view()));
            }
            SC_TEST_EXPECT(fs.makeDirectoryRecursive(binRoot.view()));
            SC_TEST_EXPECT(fs.writeString(toolPath.view(), "fake"));

            static constexpr PackageRegistryExport registryExports[] = {
                {PackageExportKind::Tool, "fake-tool"},
            };
            static constexpr StringView phases[] = {
                "copyDirectory",
                "writeReceipt",
            };
            static constexpr PackageReceiptExport receiptExports[] = {
                {PackageExportKind::Tool, "fake-tool", "bin/fake-tool"},
            };
            PackageRecipe recipe;
            recipe.kind                    = PackageRecipeKind::CopyDirectory;
            recipe.copySourceDirectory     = sourceRoot.view();
            recipe.download.packageName    = "external-copy";
            recipe.download.packageVersion = "1";
            recipe.exports                 = receiptExports;
            recipe.phases                  = phases;
            recipe.phaseRegistry           = builtinPackagePhaseRegistry();

            const PackageRegistryEntry recipeEntry    = {"copy-fake",
                                                         "external-copy",
                                                         PackageKind::Tool,
                                                         "External copy recipe fixture",
                                                         "host",
                                                         "test fixture",
                                                         false,
                                                         registryExports,
                                                         phases,
                                                         nullptr,
                                                         &recipe};
            const PackageRegistry      recipeRegistry = {{&recipeEntry, 1}};

            Package package;
            arguments.tool      = "package";
            arguments.action    = "install";
            args[0]             = "copy-fake";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments, recipeRegistry, &package));
            SC_TEST_EXPECT(fs.existsAndIsDirectory(package.installDirectoryLink.view()));

            arguments.action = "verify";
            SC_TEST_EXPECT(runPackageTool(arguments, recipeRegistry));
            arguments.action = "exports";
            SC_TEST_EXPECT(runPackageTool(arguments, recipeRegistry));

            static constexpr StringView badPhases[] = {
                "missingPhase",
            };
            PackageRecipe badRecipe                      = recipe;
            badRecipe.phases                             = badPhases;
            const PackageRegistryEntry badRecipeEntry    = {"copy-fake-bad",
                                                            "external-copy-bad",
                                                            PackageKind::Tool,
                                                            "External copy recipe fixture with an unknown phase",
                                                            "host",
                                                            "test fixture",
                                                            false,
                                                            registryExports,
                                                            badPhases,
                                                            nullptr,
                                                            &badRecipe};
            const PackageRegistry      badRecipeRegistry = {{&badRecipeEntry, 1}};
            args[0]                                      = "copy-fake-bad";
            arguments.action                             = "install";
            SC_TEST_EXPECT(runPackageTool(arguments, badRecipeRegistry, &package)
                               .isError(PackageResultCategory, PackageError::RecipePhaseUnknown));
        }
    }

#if !SC_PLATFORM_WINDOWS
    SC_TOOLS_TEST_NO_INLINE void testQEMURepair(Tools::Tool::Arguments& arguments, StringView (&args)[10],
                                                StringPath&             outputDirectory)
    {
        using namespace SC::Tools;

        if (not test_section("package repair writes qemu receipt for existing layout"))
            return;

        arguments.tool      = "package";
        arguments.action    = "repair";
        args[0]             = "qemu";
        arguments.arguments = {args, 1};

        const StringView packageDirectory = qemuPackageDirectory();
        if (packageDirectory.isEmpty())
        {
            SC_TEST_EXPECT(
                runPackageTool(arguments).isError(PackageResultCategory, PackageError::RepairUnsupportedOnHost));
            return;
        }

        FileSystem fs;
        SC_TEST_EXPECT(fs.init("."));

        String packagesRoot = StringEncoding::Utf8;
        String packageRoot  = StringEncoding::Utf8;
        String binRoot      = StringEncoding::Utf8;
        String qemuX86_64   = StringEncoding::Utf8;
        String qemuArm64    = StringEncoding::Utf8;
        SC_TEST_EXPECT(Path::join(packagesRoot, {outputDirectory.view(), PackagesInstallDirectory}));
        SC_TEST_EXPECT(Path::join(packageRoot, {packagesRoot.view(), packageDirectory}));
        SC_TEST_EXPECT(Path::join(binRoot, {packageRoot.view(), "bin"}));
        SC_TEST_EXPECT(Path::join(qemuX86_64, {binRoot.view(), "qemu-x86_64"}));
        SC_TEST_EXPECT(Path::join(qemuArm64, {binRoot.view(), "qemu-aarch64"}));
        if (fs.existsAndIsDirectory(packageRoot.view()))
        {
            SC_TEST_EXPECT(fs.removeDirectoriesRecursive(packageRoot.view()));
        }
        SC_TEST_EXPECT(fs.makeDirectoryRecursive(binRoot.view()));

        SC_TEST_EXPECT(runPackageTool(arguments).isError(PackageResultCategory, PackageError::RunnerSetMissing));

        SC_TEST_EXPECT(writeFakeQEMURunner(fs, qemuX86_64.view(), "qemu-x86_64"));
        SC_TEST_EXPECT(runPackageTool(arguments).isError(PackageResultCategory, PackageError::Arm64RunnerMissing));
        SC_TEST_EXPECT(writeFakeQEMURunner(fs, qemuArm64.view(), "qemu-aarch64"));
        SC_TEST_EXPECT(runPackageTool(arguments));

        String resolved = StringEncoding::Utf8;
        SC_TEST_EXPECT(resolvePackageCapabilityPath(packageRoot.view(), PackageCapability::RunnerQEMUX86_64, resolved));
        SC_TEST_EXPECT(StringView(resolved.view()).endsWith("qemu-x86_64"));
        SC_TEST_EXPECT(resolvePackageCapabilityPath(packageRoot.view(), PackageCapability::RunnerQEMUArm64, resolved));
        SC_TEST_EXPECT(StringView(resolved.view()).endsWith("qemu-aarch64"));

        arguments.action    = "verify";
        args[0]             = "qemu";
        arguments.arguments = {args, 1};
        SC_TEST_EXPECT(runPackageTool(arguments));

        arguments.action = "exports";
        SC_TEST_EXPECT(runPackageTool(arguments));

        arguments.action = "receipt";
        SC_TEST_EXPECT(runPackageTool(arguments));
    }
#endif

    SC_TOOLS_TEST_NO_INLINE void testPackageReceipts(Tools::Tool::Arguments& arguments, StringView (&args)[10],
                                                     StringPath&             outputDirectory)
    {
        using namespace SC::Tools;
        using namespace SC::Tools::detail;

        if (test_section("package receipt resolves exports and capabilities"))
        {
            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));

            String packageRoot    = StringEncoding::Utf8;
            String toolRoot       = StringEncoding::Utf8;
            String toolPath       = StringEncoding::Utf8;
            String capabilityPath = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(packageRoot, {outputDirectory.view(), "_PackageReceiptTest"}));
            SC_TEST_EXPECT(Path::join(toolRoot, {packageRoot.view(), "bin"}));
            SC_TEST_EXPECT(Path::join(toolPath, {toolRoot.view(), "fake-tool"}));
            SC_TEST_EXPECT(Path::join(capabilityPath, {toolRoot.view(), "fake-capability"}));
            if (fs.existsAndIsDirectory(packageRoot.view()))
            {
                SC_TEST_EXPECT(fs.removeDirectoriesRecursive(packageRoot.view()));
            }
            SC_TEST_EXPECT(fs.makeDirectoryRecursive(toolRoot.view()));
            SC_TEST_EXPECT(fs.writeString(toolPath.view(), "fake"));
            SC_TEST_EXPECT(fs.writeString(capabilityPath.view(), "fake"));

            Package package;
            package.installDirectoryLink = packageRoot.view();
            PackageReceiptInfo info;
            info.packageName          = "fake";
            info.packageVersion       = "1";
            info.recipeVersion        = "1";
            info.hostPlatform         = "test";
            info.packageVariant       = "host";
            info.source               = "test";
            info.sourceHash           = "sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
            info.validation           = "passed";
            const StringView phases[] = {
                "resolveFake",
                "validateFake",
                "writeReceipt",
            };
            info.phases                          = phases;
            const PackageReceiptExport exports[] = {
                {PackageExportKind::Tool, "fake-tool", "bin/fake-tool"},
                {PackageExportKind::Tool, "tool.fake", "bin/fake-tool"},
                {PackageExportKind::Capability, "tool.fake", "bin/fake-capability"},
            };
            SC_TEST_EXPECT(writePackageReceipt(package, info, exports));

            String resolved = StringEncoding::Utf8;
            SC_TEST_EXPECT(resolvePackageExportPath(packageRoot.view(), "fake-tool", resolved));
            SC_TEST_EXPECT(resolved.view() == toolPath.view());
            resolved = "";
            SC_TEST_EXPECT(resolvePackageCapabilityPath(packageRoot.view(), "tool.fake", resolved));
            SC_TEST_EXPECT(resolved.view() == capabilityPath.view());
        }
        if (test_section("package verify covers builtin capability receipts"))
        {
            String packagesRoot = StringEncoding::Utf8;
            String llvmRoot     = StringEncoding::Utf8;
            String sysrootRoot  = StringEncoding::Utf8;
            String qemuRoot     = StringEncoding::Utf8;
            String wineRoot     = StringEncoding::Utf8;
            String msvcRoot     = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(packagesRoot, {outputDirectory.view(), PackagesInstallDirectory}));
            SC_TEST_EXPECT(Path::join(llvmRoot, {packagesRoot.view(), "llvm"}));
            SC_TEST_EXPECT(Path::join(sysrootRoot, {packagesRoot.view(), "linux-sysroot_glibc_arm64"}));
            // Verification discovers receipts by their package name, including on hosts without repair support.
            const StringView qemuDirectory = qemuPackageDirectory();
            SC_TEST_EXPECT(
                Path::join(qemuRoot, {packagesRoot.view(), qemuDirectory.isEmpty() ? "qemu" : qemuDirectory}));
            SC_TEST_EXPECT(Path::join(wineRoot, {packagesRoot.view(), "wine-stable"}));
            SC_TEST_EXPECT(Path::join(msvcRoot, {packagesRoot.view(), "msvc"}));

            const PackageReceiptExport llvmExports[] = {
                {PackageExportKind::Tool, PackageExport::Clang, "bin/clang"},
                {PackageExportKind::Tool, PackageExport::ClangXX, "bin/clang++"},
                {PackageExportKind::Tool, PackageExport::LLVMAr, "bin/llvm-ar"},
                {PackageExportKind::Tool, PackageExport::LLVMLinker, "bin/ld.lld"},
                {PackageExportKind::Capability, PackageCapability::ToolCCompiler, "bin/clang"},
                {PackageExportKind::Capability, PackageCapability::ToolCXXCompiler, "bin/clang++"},
                {PackageExportKind::Capability, PackageCapability::ToolArchiver, "bin/llvm-ar"},
                {PackageExportKind::Capability, PackageCapability::ToolLinker, "bin/ld.lld"},
            };
            SC_TEST_EXPECT(writePackageReceiptFixture(llvmRoot.view(), "llvm", llvmExports));

            const PackageReceiptExport sysrootExports[] = {
                {PackageExportKind::Sysroot, PackageExport::Sysroot, "."},
                {PackageExportKind::IncludeDir, "sysroot.include", "usr/include"},
                {PackageExportKind::LibraryDir, "sysroot.lib", "usr/lib"},
                {PackageExportKind::Capability, "sysroot.linux.glibc.arm64", "."},
            };
            SC_TEST_EXPECT(writePackageReceiptFixture(sysrootRoot.view(), "linux-sysroot-glibc-arm64", sysrootExports));

            const PackageReceiptExport qemuExports[] = {
                {PackageExportKind::Runner, PackageExport::RunnerQEMU, "."},
                {PackageExportKind::Capability, PackageCapability::RunnerQEMUX86_64, "bin/qemu-x86_64"},
                {PackageExportKind::Capability, PackageCapability::RunnerQEMUArm64, "bin/qemu-aarch64"},
            };
            SC_TEST_EXPECT(writePackageReceiptFixture(qemuRoot.view(), "qemu", qemuExports));

            const PackageReceiptExport wineExports[] = {
                {PackageExportKind::Runner, PackageExport::RunnerWine, "bin/wine"},
                {PackageExportKind::Capability, PackageCapability::RunnerWine, "bin/wine"},
            };
            SC_TEST_EXPECT(writePackageReceiptFixture(wineRoot.view(), "wine-stable", wineExports));

            const PackageReceiptExport msvcExports[] = {
                {PackageExportKind::Tool, PackageExport::MSVCClX64, "bin/x64/cl"},
                {PackageExportKind::Tool, PackageExport::MSVCLinkX64, "bin/x64/link"},
                {PackageExportKind::Tool, PackageExport::MSVCLibX64, "bin/x64/lib"},
                {PackageExportKind::Tool, PackageExport::MSVCClArm64, "bin/arm64/cl"},
                {PackageExportKind::Tool, PackageExport::MSVCLinkArm64, "bin/arm64/link"},
                {PackageExportKind::Tool, PackageExport::MSVCLibArm64, "bin/arm64/lib"},
                {PackageExportKind::Capability, PackageCapability::ToolchainWindowsMSVCX64, "bin/x64/cl"},
                {PackageExportKind::Capability, PackageCapability::ToolchainWindowsMSVCArm64, "bin/arm64/cl"},
            };
            SC_TEST_EXPECT(writePackageReceiptFixture(msvcRoot.view(), "msvc", msvcExports));

            arguments.tool      = "package";
            arguments.action    = "verify";
            args[0]             = "llvm";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments));

            args[0] = "linux-sysroot-glibc-arm64";
            SC_TEST_EXPECT(runPackageTool(arguments));

            args[0] = "qemu";
            SC_TEST_EXPECT(runPackageTool(arguments));

            args[0] = "wine";
            SC_TEST_EXPECT(runPackageTool(arguments));

            args[0] = "msvc";
            SC_TEST_EXPECT(runPackageTool(arguments));

            arguments.action = "exports";
            args[0]          = "msvc";
            SC_TEST_EXPECT(runPackageTool(arguments));

            arguments.action    = "lock";
            arguments.arguments = {};
            SC_TEST_EXPECT(runPackageTool(arguments));

            String resolved = StringEncoding::Utf8;
            SC_TEST_EXPECT(resolvePackageCapabilityPath(llvmRoot.view(), PackageCapability::ToolCXXCompiler, resolved));
            SC_TEST_EXPECT(StringView(resolved.view()).endsWith("clang++"));
            SC_TEST_EXPECT(resolvePackageCapabilityPath(sysrootRoot.view(), "sysroot.linux.glibc.arm64", resolved));
            SC_TEST_EXPECT(resolved.view() == sysrootRoot.view());
            SC_TEST_EXPECT(resolvePackageCapabilityPath(qemuRoot.view(), PackageCapability::RunnerQEMUArm64, resolved));
            SC_TEST_EXPECT(StringView(resolved.view()).endsWith("qemu-aarch64"));
            SC_TEST_EXPECT(resolvePackageCapabilityPath(wineRoot.view(), PackageCapability::RunnerWine, resolved));
            SC_TEST_EXPECT(StringView(resolved.view()).endsWith("wine"));
            SC_TEST_EXPECT(
                resolvePackageCapabilityPath(msvcRoot.view(), PackageCapability::ToolchainWindowsMSVCArm64, resolved));
            SC_TEST_EXPECT(StringView(resolved.view()).endsWith("cl"));
        }
        if (test_section("build discovers Taskflow benchmarks from installed package receipt"))
        {
            String packagesRoot     = StringEncoding::Utf8;
            String packageDirectory = StringEncoding::Utf8;
            String packageRoot      = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(packagesRoot, {outputDirectory.view(), PackagesInstallDirectory}));

            Download download;
            download.packageName = "taskflow-benchmarks";
            SC_TEST_EXPECT(
                StringBuilder::format(packageDirectory, "{}_{}", download.packageName, download.packagePlatform));
            SC_TEST_EXPECT(Path::join(packageRoot, {packagesRoot.view(), packageDirectory.view()}));

            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));
            if (fs.existsAndIsDirectory(packageRoot.view()))
            {
                SC_TEST_EXPECT(fs.removeDirectoriesRecursive(packageRoot.view()));
            }

            Build::Parameters parameters;
            parameters.directories.packagesInstallDirectory = packagesRoot.view();

            String benchmarkRoot = StringEncoding::Utf8;
            bool   found         = false;
            SC_TEST_EXPECT(Build::detail::findTaskflowBenchmarks(parameters, benchmarkRoot, found));
            SC_TEST_EXPECT(not found);

            const PackageReceiptExport exports[] = {
                {PackageExportKind::Asset, PackageExport::TaskflowBenchmarksRoot, "."},
            };
            SC_TEST_EXPECT(writePackageReceiptFixture(packageRoot.view(), "taskflow-benchmarks", exports));
            SC_TEST_EXPECT(Build::detail::findTaskflowBenchmarks(parameters, benchmarkRoot, found));
            SC_TEST_EXPECT(found);
            SC_TEST_EXPECT(StringView(benchmarkRoot.view()).containsString("taskflow-benchmarks"));
        }
        if (test_section("package receipt rejects invalid source hash"))
        {
            Package package;
            package.installDirectoryLink = outputDirectory.view();
            PackageReceiptInfo info;
            info.packageName    = "fake";
            info.packageVersion = "1";
            info.recipeVersion  = "1";
            info.hostPlatform   = "test";
            info.packageVariant = "host";
            info.source         = "test";
            info.sourceHash     = "sha512:abc";
            info.validation     = "passed";
            SC_TEST_EXPECT(writePackageReceipt(package, info)
                               .isError(PackageResultCategory, PackageError::SourceHashAlgorithmUnsupported));

            info.sourceHash = "sha256";
            SC_TEST_EXPECT(
                writePackageReceipt(package, info).isError(PackageResultCategory, PackageError::SourceHashMalformed));
        }
        if (test_section("package receipt parses multiline exports"))
        {
            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));

            String packageRoot = StringEncoding::Utf8;
            String binRoot     = StringEncoding::Utf8;
            String toolPath    = StringEncoding::Utf8;
            String receiptPath = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(packageRoot, {outputDirectory.view(), "_PackageReceiptMultilineTest"}));
            SC_TEST_EXPECT(Path::join(binRoot, {packageRoot.view(), "bin"}));
            SC_TEST_EXPECT(Path::join(toolPath, {binRoot.view(), "fake-tool"}));
            SC_TEST_EXPECT(Path::join(receiptPath, {packageRoot.view(), PackageReceiptFileName}));
            if (fs.existsAndIsDirectory(packageRoot.view()))
            {
                SC_TEST_EXPECT(fs.removeDirectoriesRecursive(packageRoot.view()));
            }
            SC_TEST_EXPECT(fs.makeDirectoryRecursive(binRoot.view()));
            SC_TEST_EXPECT(fs.writeString(toolPath.view(), "fake"));
            SC_TEST_EXPECT(fs.writeString(receiptPath.view(), "{\n"
                                                              "  \"schema\": 1,\n"
                                                              "  \"name\": \"fake\",\n"
                                                              "  \"version\": \"1\",\n"
                                                              "  \"source\": \"test\",\n"
                                                              "  \"sourceHash\": \"\",\n"
                                                              "  \"installRoot\": \"test\",\n"
                                                              "  \"validation\": \"passed\",\n"
                                                              "  \"exports\": [\n"
                                                              "    {\n"
                                                              "      \"kind\": \"capability\",\n"
                                                              "      \"name\": \"tool.fake\",\n"
                                                              "      \"path\": \"bin/fake-tool\"\n"
                                                              "    }\n"
                                                              "  ]\n"
                                                              "}\n"));

            String resolved = StringEncoding::Utf8;
            SC_TEST_EXPECT(resolvePackageCapabilityPath(packageRoot.view(), "tool.fake", resolved));
            SC_TEST_EXPECT(resolved.view() == toolPath.view());
        }
        if (test_section("package receipt rejects escaping export paths"))
        {
            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));

            String packageRoot = StringEncoding::Utf8;
            String receiptPath = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(packageRoot, {outputDirectory.view(), "_PackageReceiptEscapeTest"}));
            SC_TEST_EXPECT(Path::join(receiptPath, {packageRoot.view(), PackageReceiptFileName}));
            if (fs.existsAndIsDirectory(packageRoot.view()))
            {
                SC_TEST_EXPECT(fs.removeDirectoriesRecursive(packageRoot.view()));
            }
            SC_TEST_EXPECT(fs.makeDirectoryRecursive(packageRoot.view()));
            SC_TEST_EXPECT(fs.writeString(
                receiptPath.view(),
                R"({"schema":1,"name":"fake","version":"1","source":"test","installRoot":"test","validation":"passed","exports":[{"kind":"capability","name":"tool.fake","path":"../escaped"}]})"_a8));

            String resolved = StringEncoding::Utf8;
            SC_TEST_EXPECT(resolvePackageCapabilityPath(packageRoot.view(), "tool.fake", resolved)
                               .isError(PackageResultCategory, PackageError::ExportPathEscapesRoot));
        }
        if (test_section("package receipt rejects unsupported schema during export lookup"))
        {
            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));

            String packageRoot = StringEncoding::Utf8;
            String binRoot     = StringEncoding::Utf8;
            String toolPath    = StringEncoding::Utf8;
            String receiptPath = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(packageRoot, {outputDirectory.view(), "_PackageReceiptSchemaTest"}));
            SC_TEST_EXPECT(Path::join(binRoot, {packageRoot.view(), "bin"}));
            SC_TEST_EXPECT(Path::join(toolPath, {binRoot.view(), "fake-tool"}));
            SC_TEST_EXPECT(Path::join(receiptPath, {packageRoot.view(), PackageReceiptFileName}));
            if (fs.existsAndIsDirectory(packageRoot.view()))
            {
                SC_TEST_EXPECT(fs.removeDirectoriesRecursive(packageRoot.view()));
            }
            SC_TEST_EXPECT(fs.makeDirectoryRecursive(binRoot.view()));
            SC_TEST_EXPECT(fs.writeString(toolPath.view(), "fake"));
            SC_TEST_EXPECT(fs.writeString(
                receiptPath.view(),
                R"({"schema":99,"name":"fake","exports":[{"kind":"capability","name":"tool.fake","path":"bin/fake-tool"}]})"_a8));

            String resolved = StringEncoding::Utf8;
            SC_TEST_EXPECT(resolvePackageCapabilityPath(packageRoot.view(), "tool.fake", resolved)
                               .isError(PackageResultCategory, PackageError::ReceiptSchemaUnsupported));
        }
        if (test_section("package receipt rejects duplicate exports during lookup"))
        {
            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));

            String packageRoot = StringEncoding::Utf8;
            String binRoot     = StringEncoding::Utf8;
            String firstPath   = StringEncoding::Utf8;
            String secondPath  = StringEncoding::Utf8;
            String receiptPath = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(packageRoot, {outputDirectory.view(), "_PackageReceiptDuplicateTest"}));
            SC_TEST_EXPECT(Path::join(binRoot, {packageRoot.view(), "bin"}));
            SC_TEST_EXPECT(Path::join(firstPath, {binRoot.view(), "first-tool"}));
            SC_TEST_EXPECT(Path::join(secondPath, {binRoot.view(), "second-tool"}));
            SC_TEST_EXPECT(Path::join(receiptPath, {packageRoot.view(), PackageReceiptFileName}));
            if (fs.existsAndIsDirectory(packageRoot.view()))
            {
                SC_TEST_EXPECT(fs.removeDirectoriesRecursive(packageRoot.view()));
            }
            SC_TEST_EXPECT(fs.makeDirectoryRecursive(binRoot.view()));
            SC_TEST_EXPECT(fs.writeString(firstPath.view(), "fake"));
            SC_TEST_EXPECT(fs.writeString(secondPath.view(), "fake"));
            SC_TEST_EXPECT(fs.writeString(
                receiptPath.view(),
                R"({"schema":1,"name":"fake","exports":[{"kind":"capability","name":"tool.fake","path":"bin/first-tool"},{"kind":"capability","name":"tool.fake","path":"bin/second-tool"}]})"_a8));

            String resolved = StringEncoding::Utf8;
            SC_TEST_EXPECT(resolvePackageCapabilityPath(packageRoot.view(), "tool.fake", resolved)
                               .isError(PackageResultCategory, PackageError::DuplicateExport));
        }
    }

    SC_TOOLS_TEST_NO_INLINE void testPackageOutput(Tools::Tool::Arguments& arguments, StringView (&args)[10],
                                                   StringPath& outputDirectory, bool runHeavySections)
    {
        using namespace SC::Tools;
        using namespace SC::Tools::detail;

        if (test_section("package status can scan registry"))
        {
            arguments.tool      = "package";
            arguments.action    = "status";
            arguments.arguments = {};
            SC_TEST_EXPECT(runPackageTool(arguments));
        }
        if (test_section("package verify can scan installed receipts"))
        {
            arguments.tool      = "package";
            arguments.action    = "verify";
            arguments.arguments = {};
            SC_TEST_EXPECT(runPackageTool(arguments));
        }
        if (test_section("package receipt prints installed receipt"))
        {
            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));

            String packagesRoot = StringEncoding::Utf8;
            String packageRoot  = StringEncoding::Utf8;
            String binRoot      = StringEncoding::Utf8;
            String toolPath     = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(packagesRoot, {outputDirectory.view(), PackagesInstallDirectory}));
            SC_TEST_EXPECT(Path::join(packageRoot, {packagesRoot.view(), "_ReceiptCommandClang"}));
            SC_TEST_EXPECT(Path::join(binRoot, {packageRoot.view(), "bin"}));
            SC_TEST_EXPECT(Path::join(toolPath, {binRoot.view(), "clang-format"}));
            if (fs.existsAndIsDirectory(packageRoot.view()))
            {
                SC_TEST_EXPECT(fs.removeDirectoriesRecursive(packageRoot.view()));
            }
            SC_TEST_EXPECT(fs.makeDirectoryRecursive(binRoot.view()));
            SC_TEST_EXPECT(fs.writeString(toolPath.view(), "fake"));

            Package package;
            package.installDirectoryLink = packageRoot.view();
            PackageReceiptInfo info;
            info.packageName                     = "clang-binaries";
            info.packageVersion                  = "1";
            info.recipeVersion                   = "1";
            info.hostPlatform                    = "test";
            info.packageVariant                  = "host";
            info.source                          = "test";
            info.sourceHash                      = "";
            info.validation                      = "passed";
            const StringView phases[]            = {"writeReceipt"};
            info.phases                          = phases;
            const PackageReceiptExport exports[] = {
                {PackageExportKind::Tool, "clang-format", "bin/clang-format"},
            };
            SC_TEST_EXPECT(writePackageReceipt(package, info, exports));

            arguments.tool      = "package";
            arguments.action    = "receipt";
            args[0]             = "clang";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments));
            SC_TEST_EXPECT(fs.removeDirectoriesRecursive(packageRoot.view()));
        }
        if (test_section("package exports prints installed receipt exports"))
        {
            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));

            String packagesRoot = StringEncoding::Utf8;
            String packageRoot  = StringEncoding::Utf8;
            String binRoot      = StringEncoding::Utf8;
            String toolPath     = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(packagesRoot, {outputDirectory.view(), PackagesInstallDirectory}));
            SC_TEST_EXPECT(Path::join(packageRoot, {packagesRoot.view(), "_ExportsCommandClang"}));
            SC_TEST_EXPECT(Path::join(binRoot, {packageRoot.view(), "bin"}));
            SC_TEST_EXPECT(Path::join(toolPath, {binRoot.view(), "clang-format"}));
            if (fs.existsAndIsDirectory(packageRoot.view()))
            {
                SC_TEST_EXPECT(fs.removeDirectoriesRecursive(packageRoot.view()));
            }
            SC_TEST_EXPECT(fs.makeDirectoryRecursive(binRoot.view()));
            SC_TEST_EXPECT(fs.writeString(toolPath.view(), "fake"));

            Package package;
            package.installDirectoryLink = packageRoot.view();
            PackageReceiptInfo info;
            info.packageName                     = "clang-binaries";
            info.packageVersion                  = "1";
            info.recipeVersion                   = "1";
            info.hostPlatform                    = "test";
            info.packageVariant                  = "host";
            info.source                          = "test";
            info.sourceHash                      = "";
            info.validation                      = "passed";
            const StringView phases[]            = {"writeReceipt"};
            info.phases                          = phases;
            const PackageReceiptExport exports[] = {
                {PackageExportKind::Tool, "clang-format", "bin/clang-format"},
            };
            SC_TEST_EXPECT(writePackageReceipt(package, info, exports));

            arguments.tool      = "package";
            arguments.action    = "exports";
            args[0]             = "clang";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runPackageTool(arguments));
            SC_TEST_EXPECT(fs.removeDirectoriesRecursive(packageRoot.view()));
        }
        if (test_section("package lock writes package identities"))
        {
            FileSystem fs;
            SC_TEST_EXPECT(fs.init("."));

            String packagesRoot = StringEncoding::Utf8;
            String packageRoot  = StringEncoding::Utf8;
            String binRoot      = StringEncoding::Utf8;
            String toolPath     = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(packagesRoot, {outputDirectory.view(), PackagesInstallDirectory}));
            SC_TEST_EXPECT(Path::join(packageRoot, {packagesRoot.view(), "_LockCommandFake"}));
            SC_TEST_EXPECT(Path::join(binRoot, {packageRoot.view(), "bin"}));
            SC_TEST_EXPECT(Path::join(toolPath, {binRoot.view(), "fake-tool"}));
            if (fs.existsAndIsDirectory(packageRoot.view()))
            {
                SC_TEST_EXPECT(fs.removeDirectoriesRecursive(packageRoot.view()));
            }
            SC_TEST_EXPECT(fs.makeDirectoryRecursive(binRoot.view()));
            SC_TEST_EXPECT(fs.writeString(toolPath.view(), "fake"));

            Package package;
            package.installDirectoryLink = packageRoot.view();
            PackageReceiptInfo info;
            info.packageName                     = "lock-fixture";
            info.packageVersion                  = "1";
            info.recipeVersion                   = "1";
            info.hostPlatform                    = "test";
            info.packageVariant                  = "host";
            info.source                          = "test";
            info.sourceHash                      = "";
            info.validation                      = "passed";
            const StringView phases[]            = {"writeReceipt"};
            info.phases                          = phases;
            const PackageReceiptExport exports[] = {
                {PackageExportKind::Tool, "fake-tool", "bin/fake-tool"},
                {PackageExportKind::Capability, "tool.fake", "bin/fake-tool"},
            };
            SC_TEST_EXPECT(writePackageReceipt(package, info, exports));

            arguments.tool      = "package";
            arguments.action    = "lock";
            arguments.arguments = {};
            SC_TEST_EXPECT(runPackageTool(arguments));

            String lockPath = StringEncoding::Utf8;
            String lockText = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(lockPath, {outputDirectory.view(), "SC-package.lock"}));
            SC_TEST_EXPECT(readFileIntoString(lockPath.view(), lockText));
            SC_TEST_EXPECT(StringView(lockText.view()).containsString("\"tool\""));
            SC_TEST_EXPECT(StringView(lockText.view()).containsString("\"generatedAt\""));
            SC_TEST_EXPECT(StringView(lockText.view()).containsString("\"hostPlatform\""));
            SC_TEST_EXPECT(StringView(lockText.view()).containsString("\"packageCount\""));
            SC_TEST_EXPECT(StringView(lockText.view()).containsString("\"packages\""));
            SC_TEST_EXPECT(StringView(lockText.view()).containsString("\"exports\""));
            SC_TEST_EXPECT(StringView(lockText.view()).containsString("\"kind\""));
            SC_TEST_EXPECT(StringView(lockText.view()).containsString("\"name\""));
            SC_TEST_EXPECT(StringView(lockText.view()).containsString("\"path\""));
            SC_TEST_EXPECT(StringView(lockText.view()).containsString("lock-fixture"));
            SC_TEST_EXPECT(StringView(lockText.view()).containsString("capability"));
            SC_TEST_EXPECT(StringView(lockText.view()).containsString("tool.fake"));
            SC_TEST_EXPECT(StringView(lockText.view()).containsString("bin/fake-tool"));
        }
        if (test_section("build configure enables JSONTestSuite from installed package receipt"))
        {
            String packagesRoot     = StringEncoding::Utf8;
            String packageDirectory = StringEncoding::Utf8;
            String packageRoot      = StringEncoding::Utf8;
            SC_TEST_EXPECT(Path::join(packagesRoot, {outputDirectory.view(), PackagesInstallDirectory}));

            Download download;
            download.packageName = "json-test-suite";
            SC_TEST_EXPECT(
                StringBuilder::format(packageDirectory, "{}_{}", download.packageName, download.packagePlatform));
            SC_TEST_EXPECT(Path::join(packageRoot, {packagesRoot.view(), packageDirectory.view()}));

            Build::Parameters parameters;
            parameters.directories.packagesInstallDirectory = packagesRoot.view();
            Build::Project projectWithoutPackage("SCTest");
            SC_TEST_EXPECT(Build::detail::addOptionalJsonTestSuiteDefine(projectWithoutPackage, parameters));
            SC_TEST_EXPECT(projectWithoutPackage.files.compile.defines.isEmpty());

            const PackageReceiptExport exports[] = {
                {PackageExportKind::Asset, PackageExport::JsonTestSuiteTestParsing, "test_parsing"},
            };
            SC_TEST_EXPECT(writePackageReceiptFixture(packageRoot.view(), "json-test-suite", exports));

            Build::Project project("SCTest");
            SC_TEST_EXPECT(Build::detail::addOptionalJsonTestSuiteDefine(project, parameters));

            SC_TEST_EXPECT(not project.files.compile.defines.isEmpty());
            StringView define(project.files.compile.defines[0].view());
            SC_TEST_EXPECT(define.containsString("SC_JSON_TEST_SUITE_ROOT"));
            SC_TEST_EXPECT(define.containsString("json-test-suite"));
        }
        if (runHeavySections and test_section("clang-format execute"))
        {
            arguments.tool      = "format";
            arguments.action    = "execute";
            args[0]             = "clang";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runFormatTool(arguments));
        }
        if (runHeavySections and test_section("clang-format check"))
        {
            arguments.tool      = "format";
            arguments.action    = "check";
            args[0]             = "clang";
            arguments.arguments = {args, 1};
            SC_TEST_EXPECT(runFormatTool(arguments));
        }
    }
};
void runSupportToolsTest(SC::TestReport& report) { SupportToolsTest test(report); }
} // namespace SC
