# Exercise the explicit sections that require a caller-owned Windows signing key.
param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
    [string]$Generator,
    [switch]$AllTests,
    [switch]$CheckMessages,
    [string]$IndependentPeerDirectory,
    [ValidateRange(0, 46402)][int]$PortOffset = 0
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
. (Join-Path $PSScriptRoot 'TlsWindowsTestFixture.ps1')
$repositoryRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).ProviderPath

if ($IndependentPeerDirectory -and ($AllTests -or $CheckMessages)) {
    throw 'Select the independent peer or the automated tests'
}
$buildArgs = @('build', 'run', 'SCTest', $Configuration)
if ($Generator) { $buildArgs += $Generator }
if ($env:WINDOWS_LONG_PATH_ARGS) { $buildArgs += $env:WINDOWS_LONG_PATH_ARGS.Split(' ') }
$portArgs = @()
if ($PSBoundParameters.ContainsKey('PortOffset')) { $portArgs = @('--port-offset', $PortOffset) }

$result = @{ Error = $null }
$fixture = @{}
if ($IndependentPeerDirectory) {
    $fixture.IncludeChain = $true
    $fixture.OutputDirectory = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($IndependentPeerDirectory)
}
Push-Location $repositoryRoot
try {
    Invoke-TlsWindowsTestFixture @fixture -Run {
        param($directory)
        if ($IndependentPeerDirectory) {
            $previousPath = $env:SC_TLS13_READY_PATH
            $previousToken = $env:SC_TLS13_READY_TOKEN
            try {
                $env:SC_TLS13_READY_PATH = Join-Path $directory 'ready'
                $env:SC_TLS13_READY_TOKEN = [guid]::NewGuid().ToString()
                [IO.File]::WriteAllText((Join-Path $directory 'ready-token'), $env:SC_TLS13_READY_TOKEN)
                Write-Host "Waiting for the TLS 1.3 peer on loopback port $(19133 + $PortOffset) using $directory"
                & .\SC.bat @buildArgs -- --test TlsTest --test-section 'Schannel TLS13 server authenticates to independent peer' --port-offset $PortOffset
                if ($LASTEXITCODE -ne 0) { $result.Error = 'Independent Schannel TLS 1.3 server failed' }
            }
            finally {
                $env:SC_TLS13_READY_PATH = $previousPath
                $env:SC_TLS13_READY_TOKEN = $previousToken
            }
            return
        }
        if ($CheckMessages -or -not $AllTests) {
            & .\SC.bat @buildArgs -- --test HttpsTest --test-section 'portable HTTPS server lifecycle' @portArgs
            if ($LASTEXITCODE -ne 0) {
                $result.Error = 'Portable HTTPS server lifecycle failed'
                return
            }
            & .\SC.bat @buildArgs -- --test TlsTest --test-section 'Schannel TLS13 orders fragmented KeyUpdate before application writes' @portArgs
            if ($LASTEXITCODE -ne 0) {
                $result.Error = 'Schannel TLS 1.3 record checks failed'
                return
            }
            & .\SC.bat @buildArgs -- --test HttpsTest --test-section 'Schannel TLS13 serves an Auto HTTPS client' @portArgs
            if ($LASTEXITCODE -ne 0) {
                $result.Error = 'Schannel HTTPS exchange failed'
                return
            }
        }
        if ($AllTests) {
            & .\SC.bat @buildArgs -- --all-tests @portArgs
            if ($LASTEXITCODE -ne 0) { $result.Error = 'SCTest failed' }
        }
    }
    if ($result.Error) { throw $result.Error }
}
finally {
    Pop-Location
}
