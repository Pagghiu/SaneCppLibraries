param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Debug",
    # This mode proves chain/hostname authentication, not default curl revocation acceptance.
    [switch]$OpenSslChainOnly
)

$ErrorActionPreference = "Stop"
$scriptDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
$repositoryRoot = (Resolve-Path (Join-Path $scriptDirectory "..\..")).ProviderPath
$portOffset = if ($env:SC_HTTPS_INTEROP_PORT_OFFSET) { [int]$env:SC_HTTPS_INTEROP_PORT_OFFSET } else { 700 }
$port = 9075 + $portOffset
$temporaryDirectory = Join-Path ([System.IO.Path]::GetTempPath()) ("sc-https-interop-" + [guid]::NewGuid())
$caPath = Join-Path $temporaryDirectory "native-ca.pem"
$completionPath = Join-Path $temporaryDirectory "peers-completed"

New-Item -ItemType Directory -Path $temporaryDirectory | Out-Null

$git = Split-Path (Split-Path (Get-Command git.exe -ErrorAction Stop).Source)
$bashPath = Join-Path $git 'bin\bash.exe'
if (-not (Test-Path $bashPath)) { $bashPath = (Get-Command bash.exe -ErrorAction Stop).Source }

function Invoke-VerifiedRequest([int]$Target) {
    if ($OpenSslChainOnly) {
        Invoke-OpenSslPeer $Target $caPath $false
        return
    }
    $body = & curl.exe --fail --silent --show-error --max-time 5 --http1.1 --tlsv1.2 --tls-max 1.2 `
        --noproxy "*" --cacert $caPath "https://localhost:$Target/"
    if ($LASTEXITCODE -ne 0 -or ($body -join "`n").Trim() -ne "INDEPENDENT") {
        throw "Independent curl verification failed on port $Target"
    }
}

function Invoke-OpenSslPeer([int]$Port, [string]$CertificatePath, [bool]$Abrupt) {
    $peerScript = Join-Path $scriptDirectory "CheckHttpsOpenSslPeer.sh"
    $mode = if ($Abrupt) { "abrupt" } else { "orderly" }
    & $bashPath $peerScript $mode $Port $CertificatePath
    if ($LASTEXITCODE -ne 0) {
        throw "Independent OpenSSL $mode client failed"
    }
}

function Start-NativeServer([string]$Section, [int]$Offset) {
    foreach ($path in @($caPath, $completionPath)) {
        if (Test-Path $path) { Remove-Item -LiteralPath $path }
    }
    $logPath = Join-Path $temporaryDirectory ("server-" + $Offset + ".log")
    $command = 'pushd "{0}" && call SC.bat build run SCTest "{1}" -- --test "HttpsTest" ' +
        '--test-section "{2}" --port-offset "{3}" > "{4}" 2>&1 ' +
        '& set "scExit=!errorlevel!" & popd & exit /b !scExit!'
    $startInfo = New-Object System.Diagnostics.ProcessStartInfo
    $startInfo.FileName = $env:ComSpec
    $startInfo.Arguments = '/d /v:on /c ' + ($command -f $repositoryRoot, $Configuration, $Section, $Offset, $logPath)
    $startInfo.UseShellExecute = $false
    $startInfo.CreateNoWindow = $true
    $startInfo.EnvironmentVariables["SC_HTTPS_INDEPENDENT_CA_PATH"] = $caPath
    $startInfo.EnvironmentVariables["SC_HTTPS_INDEPENDENT_DONE_PATH"] = $completionPath
    $process = New-Object System.Diagnostics.Process
    $process.StartInfo = $startInfo
    if (-not $process.Start()) {
        throw "Could not start native HTTPS server"
    }
    Write-Host "Native HTTPS server process $($process.Id), log $logPath"
    return @{ Process = $process; LogPath = $logPath }
}

function Write-ServerLog($Server) {
    if (Test-Path $Server.LogPath) {
        Get-Content $Server.LogPath | Write-Output
    }
}

function Wait-NativeServer($Server) {
    if (-not $Server.Process.WaitForExit(30000)) {
        throw "Native HTTPS server process $($Server.Process.Id) is still running; retained $($Server.LogPath)"
    }
    Write-ServerLog $Server
    if ($Server.Process.ExitCode -ne 0) {
        throw "Native HTTPS server failed with exit $($Server.Process.ExitCode)"
    }
    $Server.Process.Dispose()
}

function Wait-Ready($Server) {
    for ($attempt = 0; $attempt -lt 600; $attempt++) {
        if ($Server.Process.HasExited) { throw 'Native server exited before publishing its CA' }
        if (Test-Path $caPath) { return }
        Start-Sleep -Milliseconds 50
    }
    throw 'Timed out waiting for the native server'
}

$server = $null
try {
    Push-Location $repositoryRoot
    try {
        & .\SC.bat build compile SCTest $Configuration
        if ($LASTEXITCODE) { throw 'SCTest compilation failed' }
    }
    finally { Pop-Location }

    $server = Start-NativeServer "native HTTPS server reuses one slot for independent clients" $portOffset
    Wait-Ready $server
    for ($request = 0; $request -lt 3; $request++) { Invoke-VerifiedRequest $port }
    foreach ($abrupt in @($false, $true)) {
        Invoke-OpenSslPeer $port $caPath $abrupt
        Start-Sleep -Milliseconds 100
        Invoke-VerifiedRequest $port
    }
    New-Item -ItemType File -Path $completionPath | Out-Null
    Wait-NativeServer $server
    $server = $null

    $policyOffset = $portOffset + 40
    $policyPort = 9070 + $policyOffset
    $server = Start-NativeServer "native HTTPS server rejects independent protocol violations" $policyOffset
    Wait-Ready $server
    & curl.exe --fail --silent --show-error --http1.1 --max-time 2 --noproxy "*" `
        "http://localhost:$policyPort/" | Out-Null
    if ($LASTEXITCODE -eq 0) {
        throw "Native HTTPS server accepted plaintext HTTP"
    }
    Start-Sleep -Milliseconds 100

    & curl.exe --fail --silent --show-error --max-time 5 --http1.1 --tlsv1.1 --tls-max 1.1 `
        --noproxy "*" --cacert $caPath "https://localhost:$policyPort/" | Out-Null
    if ($LASTEXITCODE -eq 0) {
        throw "Native HTTPS server accepted TLS 1.1"
    }

    Wait-NativeServer $server
    $server = $null

    $chainOffset = $portOffset + 80
    $chainPort = 9080 + $chainOffset
    $server = Start-NativeServer "Schannel server presents intermediate to root-only independent clients" $chainOffset

    Wait-Ready $server
    Invoke-OpenSslPeer $chainPort $caPath $false
    Invoke-VerifiedRequest $chainPort
    New-Item -ItemType File -Path $completionPath | Out-Null
    Wait-NativeServer $server
    $server = $null

    if ($OpenSslChainOnly) {
        Write-Output "Schannel server passed reuse, peer closure, protocol rejection and OpenSSL root-only chain/hostname verification ($Configuration). Default curl chain revocation acceptance remains untested by this mode."
    }
    else {
        Write-Output "Schannel server passed independent reuse, peer closure, protocol rejection and root-only chain verification ($Configuration)."
    }
}
finally {
    $retainArtifacts = $false
    if ($server) {
        # Let the counted server watchdog drain TLS and release its borrowed key, even after peer failure.
        if ($server.Process.WaitForExit(30000)) {
            Write-ServerLog $server
            Write-Warning "Server process exited with code $($server.Process.ExitCode); verify native key restoration separately. Logs retained at $temporaryDirectory"
            $server.Process.Dispose()
        }
        else {
            Write-Warning "Server process $($server.Process.Id) remains alive; do not kill it without a key-ownership audit. Logs: $temporaryDirectory"
        }
        $retainArtifacts = $true
    }
    if (-not $retainArtifacts) {
        Remove-Item -Recurse -Force $temporaryDirectory -ErrorAction SilentlyContinue
    }
}

exit 0
