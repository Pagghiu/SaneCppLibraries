// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

static Result installDoxygenEntry(StringView cache, StringView install, Package& package, Span<const StringView>)
{
    return installDoxygen(cache, install, package);
}

static Result installDoxygenAwesomeCssEntry(StringView cache, StringView install, Package& package,
                                            Span<const StringView>)
{
    return installDoxygenAwesomeCss(cache, install, package);
}

static Result installTaskflowBenchmarksEntry(StringView cache, StringView install, Package& package,
                                             Span<const StringView>)
{
    return installTaskflowBenchmarks(cache, install, package);
}

static Result installJsonTestSuiteEntry(StringView cache, StringView install, Package& package, Span<const StringView>)
{
    return installJsonTestSuite(cache, install, package);
}

static Result installClangEntry(StringView cache, StringView install, Package& package, Span<const StringView>)
{
    return installClangBinaries(cache, install, package);
}

static Result installLLVMEntry(StringView cache, StringView install, Package& package, Span<const StringView>)
{
    return installLLVMToolchain(cache, install, package);
}

static Result installQEMUEntry(StringView cache, StringView install, Package& package, Span<const StringView> arguments)
{
    ImportPackageInstallOptions options;
    SC_TRY(parseImportPackageInstallOptions(arguments, options));
    return installQEMURunner(cache, install, package, options.importDirectory);
}

static Result installFilCEntry(StringView cache, StringView install, Package& package, Span<const StringView> arguments)
{
    ImportPackageInstallOptions options;
    SC_TRY(parseImportPackageInstallOptions(arguments, options));
    return installFilCToolchain(cache, install, package, options.importDirectory);
}

static Result installZLibFilCEntry(StringView cache, StringView install, Package& package,
                                   Span<const StringView> arguments)
{
    ImportPackageInstallOptions options;
    SC_TRY(parseImportPackageInstallOptions(arguments, options));
    return installZLibFilC(cache, install, package, options.importDirectory);
}

static Result installCurlFilCEntry(StringView cache, StringView install, Package& package,
                                   Span<const StringView> arguments)
{
    if (arguments.sizeInElements() > 1)
        return Result::Error(PackageResultCategory, arguments[1].startsWith("--")
                                                        ? PackageError::UnknownInstallOption
                                                        : PackageError::UnexpectedInstallArgument);
    return installCurlFilC(cache, install, package);
}

static Result installLLVMMingwEntry(StringView cache, StringView install, Package& package, Span<const StringView>)
{
    return installLLVMMingwToolchain(cache, install, package);
}

static Result installOpenSSLFilCEntry(StringView cache, StringView install, Package& package,
                                      Span<const StringView> arguments)
{
    if (arguments.sizeInElements() > 1)
        return Result::Error(PackageResultCategory, arguments[1].startsWith("--")
                                                        ? PackageError::UnknownInstallOption
                                                        : PackageError::UnexpectedInstallArgument);
    return installOpenSSLFilC(cache, install, package);
}

static Result installNGHTTP2FilCEntry(StringView cache, StringView install, Package& package,
                                      Span<const StringView> arguments)
{
    if (arguments.sizeInElements() > 1)
        return Result::Error(PackageResultCategory, arguments[1].startsWith("--")
                                                        ? PackageError::UnknownInstallOption
                                                        : PackageError::UnexpectedInstallArgument);
    return installNGHTTP2FilC(cache, install, package);
}

static Result installLinuxSysrootGlibcX64Entry(StringView cache, StringView install, Package& package,
                                               Span<const StringView>)
{
    LinuxSysrootSpec spec;
    spec.environment  = LinuxSysrootSpec::Glibc;
    spec.architecture = InstructionSet::Intel64;
    return installLinuxSysroot(cache, install, spec, package);
}

static Result installLinuxSysrootGlibcArm64Entry(StringView cache, StringView install, Package& package,
                                                 Span<const StringView>)
{
    LinuxSysrootSpec spec;
    spec.environment  = LinuxSysrootSpec::Glibc;
    spec.architecture = InstructionSet::ARM64;
    return installLinuxSysroot(cache, install, spec, package);
}

static Result installLinuxSysrootMuslX64Entry(StringView cache, StringView install, Package& package,
                                              Span<const StringView>)
{
    LinuxSysrootSpec spec;
    spec.environment  = LinuxSysrootSpec::Musl;
    spec.architecture = InstructionSet::Intel64;
    return installLinuxSysroot(cache, install, spec, package);
}

static Result installLinuxSysrootMuslArm64Entry(StringView cache, StringView install, Package& package,
                                                Span<const StringView>)
{
    LinuxSysrootSpec spec;
    spec.environment  = LinuxSysrootSpec::Musl;
    spec.architecture = InstructionSet::ARM64;
    return installLinuxSysroot(cache, install, spec, package);
}

static Result installWineEntry(StringView cache, StringView install, Package& package, Span<const StringView>)
{
    return installWineStableRunner(cache, install, package);
}

static Result installMSVCEntry(StringView cache, StringView install, Package& package, Span<const StringView> arguments)
{
    MSVCPackageInstallOptions options;
    SC_TRY(parseMSVCPackageInstallOptions(arguments, options));
    return installMSVCToolchain(cache, install, package, options.importDirectory, options.wineExecutable);
}

static constexpr PackageRegistryExport DoxygenExports[] = {
    {PackageExportKind::Tool, "doxygen"},
};
static constexpr StringView DoxygenPhases[] = {
    "resolveDoxygenRelease",
    "extractDoxygenExecutable",
    "validateDoxygenVersion",
    "writeReceipt",
};
static constexpr PackageRegistryExport DoxygenAwesomeExports[] = {
    {PackageExportKind::Asset, "doxygen-awesome-css"},
};
static constexpr StringView DoxygenAwesomePhases[] = {
    "fetchGitRevision",
    "validateGitCommit",
    "writeReceipt",
};
static constexpr PackageRegistryExport TaskflowBenchmarksExports[] = {
    {PackageExportKind::Asset, PackageExport::TaskflowBenchmarksRoot},
};
static constexpr StringView TaskflowBenchmarksPhases[] = {
    "fetchGitRevision",
    "validateGitCommit",
    "writeReceipt",
};
static constexpr PackageRegistryExport JsonTestSuiteExports[] = {
    {PackageExportKind::Asset, PackageExport::JsonTestSuiteTestParsing},
};
static constexpr StringView JsonTestSuitePhases[] = {
    "fetchGitRevision",
    "validateGitCommit",
    "writeReceipt",
};
static constexpr PackageRegistryExport ClangExports[] = {
    {PackageExportKind::Tool, "clang-format"},
};
static constexpr StringView ClangPhases[] = {
    "resolveHostLLVMArchive",
    "extractClangFormat",
    "validateClangFormatVersion",
    "writeReceipt",
};
static constexpr PackageRegistryExport LLVMExports[] = {
    {PackageExportKind::Tool, PackageExport::Clang},
    {PackageExportKind::Tool, PackageExport::ClangXX},
    {PackageExportKind::Tool, PackageExport::LLVMAr},
    {PackageExportKind::Tool, PackageExport::LLVMLinker},
    {PackageExportKind::Capability, PackageCapability::ToolCCompiler},
    {PackageExportKind::Capability, PackageCapability::ToolCXXCompiler},
    {PackageExportKind::Capability, PackageCapability::ToolArchiver},
    {PackageExportKind::Capability, PackageCapability::ToolLinker},
};
static constexpr StringView LLVMPhases[] = {
    "resolveHostLLVMArchive",
    "extractLLVMToolchain",
    "validateLLVMToolchain",
    "writeReceipt",
};
static constexpr PackageRegistryExport QEMUExports[] = {
    {PackageExportKind::Runner, PackageExport::RunnerQEMU},
    {PackageExportKind::Capability, PackageCapability::RunnerQEMUX86_64},
    {PackageExportKind::Capability, PackageCapability::RunnerQEMUArm64},
};
static constexpr StringView QEMUPhases[] = {
    "resolveImportedQEMU",
    "validateQEMUTargets",
    "writeReceipt",
};
static constexpr PackageRegistryExport FilCExports[] = {
    {PackageExportKind::Tool, PackageExport::Clang},
    {PackageExportKind::Tool, PackageExport::ClangXX},
    {PackageExportKind::Capability, "toolchain.filc.<arch>"},
};
static constexpr StringView FilCPhases[] = {
    "resolveFilCSource",
    "prepareFilCCompilerLaunchers",
    "validateFilCToolchain",
    "writeReceipt",
};
static constexpr PackageRegistryExport ZLibFilCExports[] = {
    {PackageExportKind::Library, PackageExport::ZLibShared},
    {PackageExportKind::Library, PackageExport::ZLibSharedLink},
    {PackageExportKind::LibraryDir, PackageExport::ZLibLibraryDir},
    {PackageExportKind::IncludeDir, PackageExport::ZLibIncludeDir},
    {PackageExportKind::Capability, "library.zlib.filc.<arch>"},
};
static constexpr StringView ZLibFilCPhases[] = {
    "resolveZLibSource",
    "buildZLibWithSCBuildFilC",
    "validateZLibRuntime",
    "writeReceipt",
};
static constexpr PackageRegistryExport CurlFilCExports[] = {
    {PackageExportKind::Library, PackageExport::CurlShared},
    {PackageExportKind::LibraryDir, PackageExport::CurlLibraryDir},
    {PackageExportKind::IncludeDir, PackageExport::CurlIncludeDir},
    {PackageExportKind::Capability, "library.curl.filc.<arch>"},
};
static constexpr StringView CurlFilCPhases[] = {
    "resolveCurlSource",
    "buildCurlWithFilC",
    "validateCurlRuntime",
    "writeReceipt",
};
static constexpr PackageRegistryExport LLVMMingwExports[] = {
    {PackageExportKind::Tool, PackageExport::LLVMMinGWClang_X86_64},
    {PackageExportKind::Tool, PackageExport::LLVMMinGWClangXX_X86_64},
    {PackageExportKind::Tool, PackageExport::LLVMMinGWClangArm64},
    {PackageExportKind::Tool, PackageExport::LLVMMinGWClangXXArm64},
    {PackageExportKind::Tool, PackageExport::LLVMAr},
    {PackageExportKind::Capability, PackageCapability::ToolchainWindowsGNUX86_64},
    {PackageExportKind::Capability, PackageCapability::ToolchainWindowsGNUArm64},
};

static constexpr PackageRegistryExport OpenSSLFilCExports[] = {
    {PackageExportKind::Library, PackageExport::OpenSSLCryptoShared},
    {PackageExportKind::Library, PackageExport::OpenSSLShared},
    {PackageExportKind::LibraryDir, PackageExport::OpenSSLLibraryDir},
    {PackageExportKind::IncludeDir, PackageExport::OpenSSLIncludeDir},
    {PackageExportKind::Capability, "library.openssl.filc.<arch>"},
};
static constexpr StringView OpenSSLFilCPhases[] = {
    "resolveOpenSSLSource", "applyFilCOpenSSLPort", "buildOpenSSLWithFilC", "validateOpenSSLRuntime", "writeReceipt",
};
static constexpr PackageRegistryExport NGHTTP2FilCExports[] = {
    {PackageExportKind::Library, PackageExport::NGHTTP2Shared},
    {PackageExportKind::LibraryDir, PackageExport::NGHTTP2LibraryDir},
    {PackageExportKind::IncludeDir, PackageExport::NGHTTP2IncludeDir},
    {PackageExportKind::Capability, "library.nghttp2.filc.<arch>"},
};
static constexpr StringView NGHTTP2FilCPhases[] = {
    "resolveNGHTTP2Source",
    "buildNGHTTP2WithFilC",
    "validateNGHTTP2Runtime",
    "writeReceipt",
};
static constexpr StringView LLVMMingwPhases[] = {
    "resolveLLVMMingwArchive",
    "extractLLVMMingwToolchain",
    "validateLLVMMingwToolchain",
    "writeReceipt",
};
static constexpr PackageRegistryExport LinuxSysrootExports[] = {
    {PackageExportKind::Sysroot, PackageExport::Sysroot},
    {PackageExportKind::IncludeDir, "sysroot.include"},
    {PackageExportKind::LibraryDir, "sysroot.lib"},
    {PackageExportKind::Capability, "sysroot.linux.<environment>.<architecture>"},
};
static constexpr StringView LinuxSysrootPhases[] = {
    "resolveLinuxSysrootPackages",
    "extractLinuxSysrootPackages",
    "repairLinuxSysrootLayout",
    "validateLinuxSysroot",
    "writeReceipt",
};
static constexpr PackageRegistryExport WineExports[] = {
    {PackageExportKind::Runner, PackageExport::RunnerWine},
    {PackageExportKind::Capability, PackageCapability::RunnerWine},
};
static constexpr StringView WinePhases[] = {
    "resolveWinePackages",
    "repairLinuxWineRunner",
    "validateWineRunner",
    "writeReceipt",
};
static constexpr PackageRegistryExport MSVCExports[] = {
    {PackageExportKind::Tool, PackageExport::MSVCClX64},
    {PackageExportKind::Tool, PackageExport::MSVCLinkX64},
    {PackageExportKind::Tool, PackageExport::MSVCLibX64},
    {PackageExportKind::Tool, PackageExport::MSVCClArm64},
    {PackageExportKind::Tool, PackageExport::MSVCLinkArm64},
    {PackageExportKind::Tool, PackageExport::MSVCLibArm64},
    {PackageExportKind::Capability, PackageCapability::ToolchainWindowsMSVCX64},
    {PackageExportKind::Capability, PackageCapability::ToolchainWindowsMSVCArm64},
};
static constexpr StringView MSVCPhases[] = {
    "fetchPortableMSVC", "repairMSVCLayout", "prepareMSVCWinePrefix", "validateMSVCLayout", "writeReceipt",
};

static constexpr PackageRegistryEntry BuiltinPackageRegistryEntries[] = {
    {"doxygen", "doxygen", PackageKind::Tool, "Documentation generator binary", "host", "GitHub release archive", false,
     DoxygenExports, DoxygenPhases, installDoxygenEntry},
    {"doxygen-awesome-css", "doxygen-awesome-css", PackageKind::Asset, "Doxygen Awesome CSS theme checkout", "host",
     "Pinned Git revision", false, DoxygenAwesomeExports, DoxygenAwesomePhases, installDoxygenAwesomeCssEntry},
    {"taskflow-benchmarks", "taskflow-benchmarks", PackageKind::Asset, "Pinned Taskflow benchmark suite", "host",
     "Pinned Git revision", false, TaskflowBenchmarksExports, TaskflowBenchmarksPhases, installTaskflowBenchmarksEntry},
    {"json-test-suite", "json-test-suite", PackageKind::Asset, "Pinned JSONTestSuite conformance corpus", "host",
     "Pinned Git revision", false, JsonTestSuiteExports, JsonTestSuitePhases, installJsonTestSuiteEntry},
    {"clang", "clang-binaries", PackageKind::Tool, "Pinned host clang-format binary", "host",
     "Official LLVM release archive", false, ClangExports, ClangPhases, installClangEntry},
    {"llvm", "llvm", PackageKind::Toolchain, "Pinned host LLVM toolchain", "host", "Official LLVM release archive",
     false, LLVMExports, LLVMPhases, installLLVMEntry},
    {"qemu", "qemu", PackageKind::Runner, "Imported QEMU user-mode runner registration", "host",
     "Imported directory or PATH", true, QEMUExports, QEMUPhases, installQEMUEntry},
    {"filc", "filc", PackageKind::Toolchain, "Experimental Fil-C compiler toolchain", "linux-x86_64/linux-arm64",
     "Pinned archive or import", true, FilCExports, FilCPhases, installFilCEntry},
    {"zlib-filc", "zlib_filc", PackageKind::Library, "Fil-C native zlib shared library", "linux-x86_64/linux-arm64",
     "Pinned zlib archive or import", true, ZLibFilCExports, ZLibFilCPhases, installZLibFilCEntry},
    {"curl-filc", "curl_filc", PackageKind::Library, "Fil-C native HTTPS/HTTP2 libcurl", "linux-x86_64/linux-arm64",
     "Pinned curl source archive", false, CurlFilCExports, CurlFilCPhases, installCurlFilCEntry},
    {"openssl-filc", "openssl_filc", PackageKind::Library, "Fil-C native patched OpenSSL", "linux-x86_64/linux-arm64",
     "Pinned OpenSSL source archive and port patch", false, OpenSSLFilCExports, OpenSSLFilCPhases,
     installOpenSSLFilCEntry},
    {"nghttp2-filc", "nghttp2_filc", PackageKind::Library, "Fil-C native HTTP2 library", "linux-x86_64/linux-arm64",
     "Pinned nghttp2 source archive", false, NGHTTP2FilCExports, NGHTTP2FilCPhases, installNGHTTP2FilCEntry},
    {"llvm-mingw", "llvm-mingw", PackageKind::Toolchain, "LLVM MinGW Windows GNU toolchain", "host",
     "llvm-mingw release archive", false, LLVMMingwExports, LLVMMingwPhases, installLLVMMingwEntry},
    {"linux-sysroot-glibc-x86_64", "linux-sysroot-glibc-x86_64", PackageKind::Sysroot, "Linux glibc x86_64 sysroot",
     "linux-glibc-x86_64", "Ubuntu Jammy package index", false, LinuxSysrootExports, LinuxSysrootPhases,
     installLinuxSysrootGlibcX64Entry},
    {"linux-sysroot-glibc-arm64", "linux-sysroot-glibc-arm64", PackageKind::Sysroot, "Linux glibc arm64 sysroot",
     "linux-glibc-arm64", "Ubuntu Jammy package index", false, LinuxSysrootExports, LinuxSysrootPhases,
     installLinuxSysrootGlibcArm64Entry},
    {"linux-sysroot-musl-x86_64", "linux-sysroot-musl-x86_64", PackageKind::Sysroot, "Linux musl x86_64 sysroot",
     "linux-musl-x86_64", "Alpine APK index", false, LinuxSysrootExports, LinuxSysrootPhases,
     installLinuxSysrootMuslX64Entry},
    {"linux-sysroot-musl-arm64", "linux-sysroot-musl-arm64", PackageKind::Sysroot, "Linux musl arm64 sysroot",
     "linux-musl-arm64", "Alpine APK index", false, LinuxSysrootExports, LinuxSysrootPhases,
     installLinuxSysrootMuslArm64Entry},
    {"wine", "wine-stable", PackageKind::Runner, "Wine runner for Windows targets", "host",
     "Wine release archive or Linux DEBs", false, WineExports, WinePhases, installWineEntry},
    {"msvc", "msvc", PackageKind::Toolchain, "Portable MSVC and Windows SDK toolchain",
     "windows-msvc-x64/windows-msvc-arm64", "Portable MSVC vendor fetch or import", true, MSVCExports, MSVCPhases,
     installMSVCEntry},
};

PackageRegistry builtinPackageRegistry() { return {BuiltinPackageRegistryEntries}; }

Result addBuiltinPackages(PackageRegistryBuilder& registry) { return registry.add(builtinPackageRegistry()); }
