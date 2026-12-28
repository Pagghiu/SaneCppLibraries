# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
using namespace System.Security.Cryptography
using namespace System.Security.Cryptography.X509Certificates

function New-TlsTestCertificateRequest([string]$Subject, [RSA]$Key) {
    return [CertificateRequest]::new($Subject, $Key, [HashAlgorithmName]::SHA256, [RSASignaturePadding]::Pkcs1)
}

function Add-TlsTestCaExtensions([CertificateRequest]$Request, [int]$PathLength) {
    [void]$Request.CertificateExtensions.Add([X509BasicConstraintsExtension]::new($true, $true, $PathLength, $true))
    [void]$Request.CertificateExtensions.Add([X509KeyUsageExtension]::new([X509KeyUsageFlags]::KeyCertSign, $true))
}

function New-TlsTestLeafRequest([RSA]$Key) {
    $request = New-TlsTestCertificateRequest 'CN=localhost' $Key
    [void]$request.CertificateExtensions.Add([X509BasicConstraintsExtension]::new($false, $false, 0, $true))
    [void]$request.CertificateExtensions.Add([X509KeyUsageExtension]::new([X509KeyUsageFlags]::DigitalSignature, $true))
    $names = [SubjectAlternativeNameBuilder]::new()
    $names.AddDnsName('localhost')
    [void]$request.CertificateExtensions.Add($names.Build())
    return $request
}

function Invoke-TlsWindowsTestFixture {
    param(
        [Parameter(Mandatory)][scriptblock]$Run,
        [switch]$IncludeChain,
        [switch]$IncludeRenewal,
        [switch]$AllowBorrowedFixture,
        [string]$OutputDirectory
    )

    $nameVariable = 'SC_TLS_BORROWED_KEY_NAME'
    $files = @{
        SC_TLS_BORROWED_LEAF_DER = 'leaf.der'
        SC_TLS_BORROWED_INTERMEDIATE_DER = 'intermediate.der'
        SC_TLS_BORROWED_WRONG_DER = 'wrong-leaf.der'
        SC_TLS_BORROWED_ROOT_PEM = 'root.pem'
    }
    if ($IncludeRenewal) {
        if (-not $IncludeChain) { throw 'Renewal requires a chain fixture' }
        $files.SC_TLS_RENEWED_LEAF_DER = 'renewed.der'
    }
    $environment = @{}
    foreach ($variable in @($nameVariable) + @($files.Keys)) {
        $environment[$variable] = [Environment]::GetEnvironmentVariable($variable)
    }
    if ($AllowBorrowedFixture -and ($environment.Values | Where-Object { $_ })) {
        if (-not $environment[$nameVariable]) { throw "Missing borrowed fixture variable $nameVariable" }
        foreach ($variable in $files.Keys) {
            if (-not [IO.File]::Exists($environment[$variable])) {
                throw "Missing borrowed fixture file for $variable"
            }
        }
        & $Run
        return
    }

    $name = "SC-TLS13-$([guid]::NewGuid())"
    $path = if ($OutputDirectory) { $OutputDirectory } else { Join-Path ([IO.Path]::GetTempPath()) $name }
    $directory = (New-Item -ItemType Directory -Path $path).FullName
    $parameters = [CngKeyCreationParameters]::new()
    $parameters.Provider = [CngProvider]::MicrosoftSoftwareKeyStorageProvider
    $parameters.KeyCreationOptions = [CngKeyCreationOptions]::None
    $parameters.KeyUsage = [CngKeyUsages]::Signing
    $parameters.ExportPolicy = [CngExportPolicies]::None
    $parameters.Parameters.Add([CngProperty]::new('Length', [BitConverter]::GetBytes(2048), [CngPropertyOptions]::None))
    $key = $rsa = $leaf = $rootKey = $root = $intermediateKey = $intermediate = $wrongKey = $wrongLeaf = $null
    $borrowersExited = $true
    try {
        Write-Host "Creating test key $name in CurrentUser Microsoft Software Key Storage Provider"
        $key = [CngKey]::Create([CngAlgorithm]::Rsa, $name, $parameters)
        $rsa = [RSACng]::new($key)
        $request = New-TlsTestLeafRequest $rsa
        $notBefore = [DateTimeOffset]::UtcNow.AddMinutes(-5)
        $notAfter = $notBefore.AddHours(2)
        $padding = [RSASignaturePadding]::Pkcs1
        if ($IncludeChain) {
            $rootKey = [RSACng]::new(2048)
            $rootRequest = New-TlsTestCertificateRequest "CN=$name Root" $rootKey
            Add-TlsTestCaExtensions $rootRequest 1
            $root = $rootRequest.CreateSelfSigned($notBefore, $notAfter)

            $intermediateKey = [RSACng]::new(2048)
            $intermediateRequest = New-TlsTestCertificateRequest "CN=$name Intermediate" $intermediateKey
            Add-TlsTestCaExtensions $intermediateRequest 0
            $rootSigner = [X509SignatureGenerator]::CreateForRSA($rootKey, $padding)
            $intermediate = $intermediateRequest.Create($root.SubjectName, $rootSigner, $notBefore, $notAfter, [byte[]]@(1))
            $intermediateSigner = [X509SignatureGenerator]::CreateForRSA($intermediateKey, $padding)
            $leaf = $request.Create($intermediate.SubjectName, $intermediateSigner, $notBefore, $notAfter, [byte[]]@(1))
            if ($IncludeRenewal) {
                $renewed = $request.Create($intermediate.SubjectName, $intermediateSigner, $notBefore, $notAfter, [byte[]]@(3))
                try { [IO.File]::WriteAllBytes((Join-Path $directory 'renewed.der'), $renewed.RawData) }
                finally { $renewed.Dispose() }
            }
            $wrongKey = [RSACng]::new(2048)
            $wrongLeaf = (New-TlsTestLeafRequest $wrongKey).Create($intermediate.SubjectName, $intermediateSigner,
                $notBefore, $notAfter, [byte[]]@(2))

            $base64 = [Convert]::ToBase64String($root.RawData, [Base64FormattingOptions]::InsertLineBreaks)
            $pem = "-----BEGIN CERTIFICATE-----`r`n$base64`r`n-----END CERTIFICATE-----`r`n"
            [IO.File]::WriteAllText((Join-Path $directory 'root.pem'), $pem)
            [IO.File]::WriteAllBytes((Join-Path $directory 'intermediate.der'), $intermediate.RawData)
            [IO.File]::WriteAllBytes((Join-Path $directory 'wrong-leaf.der'), $wrongLeaf.RawData)
        }
        else {
            $leaf = $request.CreateSelfSigned($notBefore, $notAfter)
        }
        [IO.File]::WriteAllBytes((Join-Path $directory 'leaf.der'), $leaf.RawData)
        [Environment]::SetEnvironmentVariable($nameVariable, $name)
        foreach ($variable in $files.Keys) {
            $file = Join-Path $directory $files[$variable]
            $value = if ([IO.File]::Exists($file)) { $file }
            [Environment]::SetEnvironmentVariable($variable, $value)
        }

        # The callback returns after its test processes exit, including on an ordinary test failure.
        $borrowersExited = $false
        & $Run $directory
        $borrowersExited = $true
    }
    finally {
        $deleted = $null -eq $key
        try {
            foreach ($variable in $environment.Keys) {
                [Environment]::SetEnvironmentVariable($variable, $environment[$variable])
            }
            foreach ($object in @($wrongLeaf, $wrongKey, $leaf, $intermediate, $intermediateKey, $root, $rootKey, $rsa)) {
                if ($object) { $object.Dispose() }
            }
            if ($key -and $borrowersExited) {
                $key.Delete()
                if ([CngKey]::Exists($name, $parameters.Provider)) { throw "Test key cleanup failed for $name" }
                $deleted = $true
            }
        }
        finally {
            if ($key) { $key.Dispose() }
            if (-not $deleted) {
                Write-Warning "Cleanup unconfirmed for key $name. Retained files at $directory."
            }
            elseif (-not $OutputDirectory) {
                Remove-Item -LiteralPath $directory -Recurse -Force
            }
        }
    }
}
