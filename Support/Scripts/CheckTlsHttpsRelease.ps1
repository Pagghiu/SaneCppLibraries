param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Debug"
)

$ErrorActionPreference = "Stop"
$scriptDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
$repositoryRoot = (Resolve-Path (Join-Path $scriptDirectory "..\..")).ProviderPath
$portOffset = if ($env:SC_TLS_HTTPS_RELEASE_PORT_OFFSET) { [int]$env:SC_TLS_HTTPS_RELEASE_PORT_OFFSET } else { 900 }
. (Join-Path $scriptDirectory 'TlsWindowsTestFixture.ps1')

Push-Location $repositoryRoot
try {
    & .\SC.bat build compile SCTest $Configuration
    if ($LASTEXITCODE) { throw 'SCTest compilation failed' }
    & "$scriptDirectory\CheckTlsProviderABI.bat"
    if ($LASTEXITCODE) { throw 'TLS provider ABI probe failed' }

    $status = @{ Failure = $null }
    $previousPortOffset = $env:SC_HTTPS_INTEROP_PORT_OFFSET
    try {
        $env:SC_HTTPS_INTEROP_PORT_OFFSET = ($portOffset + 300).ToString()
        Invoke-TlsWindowsTestFixture -IncludeChain -AllowBorrowedFixture -Run {
            param($generatedDirectory)
            $run = @('build', 'run', 'SCTest', $Configuration, '--', '--port-offset', $portOffset)
            foreach ($section in @('native server runtime required', 'borrowed Schannel credentials rollback and reuse',
                                   'Schannel client and server exchange records')) {
                & .\SC.bat @run --test TlsTest --test-section $section
                if ($LASTEXITCODE) { $status.Failure = $section; return }
            }
            foreach ($test in @('TlsTest', 'HttpsTest')) {
                & .\SC.bat @run --test $test
                if ($LASTEXITCODE) { $status.Failure = $test; return }
            }
            & .\SC.bat @run --test HttpsTest --test-section 'Schannel system trust interoperability'
            if ($LASTEXITCODE) { $status.Failure = 'Schannel system trust'; return }

            # Wait for the peer harness and its descendants before the fixture releases the key.
            $script = Join-Path $scriptDirectory 'CheckHttpsIndependentClients.ps1'
            $arguments = @('-NoProfile', '-File', "`"$script`"", '-Configuration', $Configuration)
            if ($generatedDirectory) { $arguments += '-OpenSslChainOnly' }
            $shell = (Get-Process -Id $PID).Path
            $process = Start-Process -FilePath $shell -ArgumentList $arguments -NoNewWindow -Wait -PassThru
            try { if ($process.ExitCode) { $status.Failure = 'Independent Schannel server' } }
            finally { $process.Dispose() }
        }
        if ($status.Failure) { throw "$($status.Failure) failed" }
    }
    finally { $env:SC_HTTPS_INTEROP_PORT_OFFSET = $previousPortOffset }
}
finally { Pop-Location }

Write-Output "TLS and HTTPS release gates passed on Windows ($Configuration)."
