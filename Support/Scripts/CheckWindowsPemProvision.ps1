# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
# No enrollment: the valid pair is passed only to verify or to enroll without opt-in.
param([ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug')

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).ProviderPath
$attempt = [guid]::NewGuid().ToString('N')
$name = "SC.Refuse.$attempt"
$journal = Join-Path $env:USERPROFILE "AppData\Local\SC.Pem.$($name.ToLowerInvariant()).journal"
$directory = (New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) $name)).FullName
$key = Join-Path $directory 'public-fixture.pem'
$chain = Join-Path $root 'Tests\Libraries\Https\PortablePemChain.pem'

function Assert-Refused([string[]]$Arguments, [string]$Expected) {
    # Windows PowerShell wraps redirected native stderr in ErrorRecord.
    $ErrorActionPreference = 'Continue'
    $output = & .\SC.bat build run WindowsPemProvision $Configuration -- @Arguments 2>&1
    $ErrorActionPreference = 'Stop'
    if ($LASTEXITCODE -eq 0 -or -not ($output -match $Expected) -or ($output -match '^(Verified|Enrolled) name=')) {
        throw "Unexpected result for $Arguments : $output"
    }
}

Push-Location $root
try {
    & .\SC.bat build compile WindowsPemProvision $Configuration
    if ($LASTEXITCODE) { throw 'Build failed' }
    $source = [IO.File]::ReadAllText((Join-Path $root 'Tests\Libraries\Https\HttpsTestCertificate.h'))
    $match = [regex]::Match($source, '(?s)HttpsTestPrivateKey\[\] = R"\((.*?)\)"')
    if (-not $match.Success) { throw 'Missing test identity' }
    [IO.File]::WriteAllText($key, $match.Groups[1].Value, [Text.Encoding]::ASCII)
    if (Test-Path -LiteralPath $journal) { throw 'Unexpected journal' }
    Assert-Refused @('enroll', $name, $attempt, $chain, $key) 'Usage: WindowsPemProvision'
    Assert-Refused @('verify', $name, 'bad', $chain, $key) 'Invalid profile'
    Assert-Refused @('verify', $name, $attempt, $chain, $chain) 'Invalid profile'
    Assert-Refused @('verify', $name, $attempt, $chain, $key) 'phase=5 disposition=0'
    if (Test-Path -LiteralPath $journal) { throw 'Verification created a journal' }
    $stream = [IO.File]::Open($journal, 'CreateNew', 'Write', 'None')
    try { $stream.WriteByte(1) } finally { $stream.Dispose() }
    try {
        Assert-Refused @('verify', $name, $attempt, $chain, $key) 'phase=5 disposition=0'
        $bytes = [IO.File]::ReadAllBytes($journal)
        if ($bytes.Length -ne 1 -or $bytes[0] -ne 1) { throw 'Unexpected journal mutation' }
        [IO.File]::Delete($journal)
    }
    catch {
        Write-Warning "Retaining the test marker at $journal for inspection."
        throw
    }
    Write-Host "PASS: WindowsPemProvision refusal controls ($Configuration)"
}
finally {
    Pop-Location
    [IO.File]::Delete($key)
    [IO.Directory]::Delete($directory)
}
