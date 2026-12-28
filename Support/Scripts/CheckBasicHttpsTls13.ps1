param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Debug',
    [string]$Curl = 'curl.exe',
    [switch]$Mixed
)

$ErrorActionPreference = 'Stop'
$repositoryRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).ProviderPath
$curlPath = (Get-Command $Curl -CommandType Application).Source
. (Join-Path $PSScriptRoot 'TlsWindowsTestFixture.ps1')

Push-Location $repositoryRoot
try {
    & .\SC.bat build configure BasicHttpsServer
    if ($LASTEXITCODE) { throw 'BasicHttpsServer configuration failed' }
    & .\SC.bat build compile BasicHttpsServer $Configuration
    if ($LASTEXITCODE) { throw 'BasicHttpsServer compilation failed' }
    if ($Mixed) {
        & .\SC.bat build compile SCTest $Configuration
        if ($LASTEXITCODE) { throw 'SCTest compilation failed' }
    }

    $evidence = (New-Item -ItemType Directory -Path (
        Join-Path $repositoryRoot "_Build\Validation\BasicHttpsTls13-$Configuration-$([guid]::NewGuid())")).FullName
    Write-Host "Evidence: $evidence"
    $status = @{ Failure = $null }
    Invoke-TlsWindowsTestFixture -IncludeChain -AllowBorrowedFixture -Run {
        if ($Mixed) {
            & .\SC.bat build run SCTest $Configuration -- --test TlsTest --test-section 'Schannel mixed server signals TLS12 downgrade'
            if ($LASTEXITCODE) { $status.Failure = 'Schannel mixed server downgrade signalling failed'; return }
        }
        $serverLog = Join-Path $evidence 'server.log'
        $startInfo = New-Object System.Diagnostics.ProcessStartInfo
        $startInfo.FileName = $env:ComSpec
        $startInfo.WorkingDirectory = $repositoryRoot
        $startInfo.UseShellExecute = $false
        $startInfo.CreateNoWindow = $true
        $startInfo.EnvironmentVariables['SC_BASIC_TLS13_SERVER_LOG'] = $serverLog
        $policy = if ($Mixed) { '1.2-1.3' } else { '1.3' }
        $startInfo.Arguments = '/d /v:off /c SC.bat build run BasicHttpsServer ' + $Configuration +
            ' -- --tls-version ' + $policy + ' --certificate "%SC_TLS_BORROWED_LEAF_DER%"' +
            ' --intermediate "%SC_TLS_BORROWED_INTERMEDIATE_DER%" --key-name "%SC_TLS_BORROWED_KEY_NAME%"' +
            ' --seconds 12 > "%SC_BASIC_TLS13_SERVER_LOG%" 2>&1'
        $server = [System.Diagnostics.Process]::Start($startInfo)
        try {
            $deadline = [DateTime]::UtcNow.AddSeconds(25)
            while (-not ((Test-Path -LiteralPath $serverLog) -and
                         (Select-String -LiteralPath $serverLog -Pattern '^Listening:' -Quiet))) {
                if ($server.HasExited) { throw 'Server exited before readiness' }
                if ([DateTime]::UtcNow -ge $deadline) { throw 'Timed out waiting for server readiness' }
                Start-Sleep -Milliseconds 50
            }

            $common = @('--noproxy', '*', '--fail', '--silent', '--show-error', '--max-time', '3', '--http1.1',
                '--ssl-no-revoke', '--cacert', $env:SC_TLS_BORROWED_ROOT_PEM, "https://localhost:8443/")
            $requests = if ($Mixed) { 'first', 'legacy', 'both' } else { 'first', 'rejected', 'recovery' }
            foreach ($request in $requests) {
                $bodyPath = Join-Path $evidence "$request.body"
                $errorPath = Join-Path $evidence "$request.err"
                $version = if ($request -in 'rejected', 'legacy') { '1.2' } else { '1.3' }
                $minimum = if ($request -eq 'both') { '1.2' } else { $version }
                # Capture stderr using curl so expected handshake rejection works under Windows PowerShell.
                & $curlPath @common "--tlsv$minimum" --tls-max $version --output $bodyPath --stderr $errorPath
                $curlExit = $LASTEXITCODE
                Set-Content -LiteralPath (Join-Path $evidence "$request.exit") -Value $curlExit
                if ($request -eq 'rejected') {
                    if ($curlExit -ne 35) { throw "Expected a TLS 1.2 negotiation failure (curl 35), got $curlExit" }
                }
                elseif ($curlExit -ne 0 -or [IO.File]::ReadAllText($bodyPath) -cne "Hello over HTTPS`n") {
                    throw "Verified $request TLS $version request failed (curl $curlExit)"
                }
            }
        }
        catch { $status.Failure = $_ }
        finally {
            # Wait for graceful teardown before allowing the fixture to release the borrowed key.
            try {
                if (-not $server.WaitForExit(30000)) {
                    throw "Server process $($server.Id) is still running. See $serverLog"
                }
                if ($server.ExitCode -ne 0 -and -not $status.Failure) {
                    $status.Failure = "Server exited with code $($server.ExitCode)"
                }
            }
            finally { $server.Dispose() }
        }
        if (-not $status.Failure) {
            $negotiated = @(Select-String -LiteralPath $serverLog -Pattern '^TLS: Schannel / TLSv?1\.3 / .+')
            if ($Mixed) {
                $legacy = @(Select-String -LiteralPath $serverLog -Pattern '^TLS: Schannel / TLSv?1\.2 / .+')
                if ($negotiated.Count -ne 2 -or $legacy.Count -ne 1 -or
                    -not (Select-String -LiteralPath $serverLog -Pattern '^Stopped: 3 requests, 0 peer errors' -Quiet)) {
                    $status.Failure = "Unexpected mixed protocol accounting. See $serverLog"
                }
            }
            elseif ($negotiated.Count -ne 2 -or
                -not (Select-String -LiteralPath $serverLog -Pattern '^Stopped: 2 requests, 1 peer errors' -Quiet) -or
                -not (Select-String -LiteralPath $serverLog -Pattern '^Peer TLS error:' -Quiet)) {
                $status.Failure = "Unexpected protocol and shutdown accounting. See $serverLog"
            }
        }
    }
    if ($status.Failure) { throw $status.Failure }
    Write-Output "PASS BasicHttpsServer $Configuration Schannel TLS 1.3 (mixed: $Mixed)"
}
finally { Pop-Location }
