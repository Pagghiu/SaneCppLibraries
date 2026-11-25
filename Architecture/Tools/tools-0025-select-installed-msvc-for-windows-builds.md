# TOOLS-0025 - Select the Installed MSVC Tools for Windows Builds

Status: Accepted
Date: 2026-11-28

## Context

Standalone Visual Studio Build Tools installations are omitted by the default `vswhere` query. Cold launchers used
x86-hosted x64 tools on every Windows host. Generated `vs2022` projects required the v143 compatibility toolset on
Visual Studio 2026.

## Decision

Discover all Visual Studio products and require the C++ component matching the host. Initialize native ARM64 tools on
ARM64 Windows, including when the shell is emulated. Keep the existing x86-hosted x64 compiler selection on x64 Windows.
`SC.bat` reuses an initialized developer prompt. The standalone PowerShell launcher retains the opt-in reuse rules from
TOOLS-0012 and matches the selected host architecture.

Partition bootstrap binaries by target architecture and Windows build-tool artifacts by the initialized target and MSVC
version. Retain the existing bootstrap path for x64.

Let MSBuild select the current platform toolset for `vs2022` projects. Keep the explicit `vs2019` default and any toolset
selected by a project configuration.

## Confirmation

From a clean command prompt on Windows ARM64, build and run a native target and a generated Visual Studio project.
Check the compiler host, toolset, and executable architecture. Repeat with an initialized x64 prompt and a legacy
toolset to exercise reuse and cache isolation.
