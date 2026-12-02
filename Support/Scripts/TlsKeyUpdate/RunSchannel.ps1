# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
param(
    [Parameter(Mandatory)][string]$Pump,
    [ValidateRange(1, 65535)][int]$Port = 24989
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
. (Join-Path $PSScriptRoot '..\TlsWindowsTestFixture.ps1')
$program = (Resolve-Path -LiteralPath $Pump).ProviderPath
$result = @{ ExitCode = 0 }
Invoke-TlsWindowsTestFixture -Run {
    foreach ($role in @('client', 'server')) {
        foreach ($suite in @('AES-128-GCM', 'AES-256-GCM')) {
            Write-Host "Running Schannel $role with $suite"
            & $program $role $Port
            if ($LASTEXITCODE -ne 0) {
                $result.ExitCode = $LASTEXITCODE
                return
            }
        }
    }
}
exit $result.ExitCode
