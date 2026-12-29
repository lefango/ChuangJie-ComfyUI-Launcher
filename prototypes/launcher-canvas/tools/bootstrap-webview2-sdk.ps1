param(
    [string]$Version = "1.0.4443.33",
    [string]$Destination = ""
)

$ErrorActionPreference = "Stop"
$packageName = "microsoft.web.webview2"
$expectedHash = "A570CB0767DB31C525040C4F889AA32CEDBD71FF92D5FC2E0E98B85F9530D44B"
$projectRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
if ([string]::IsNullOrWhiteSpace($Destination)) {
    $Destination = Join-Path $projectRoot ".runtime\packages\$packageName\$Version"
}

$packageFile = Join-Path $env:TEMP "$packageName.$Version.$([guid]::NewGuid().ToString('N')).zip"
$packageUrl = "https://api.nuget.org/v3-flatcontainer/$packageName/$Version/$packageName.$Version.nupkg"
$destinationPath = [System.IO.Path]::GetFullPath($Destination)
$destinationParent = Split-Path -Parent $destinationPath
$stagingPath = Join-Path $destinationParent ".webview2-$Version-staging-$([guid]::NewGuid().ToString('N'))"

if (Test-Path -LiteralPath $destinationPath) {
    $existingHeader = Join-Path $destinationPath "build\native\include\WebView2.h"
    $existingLoader = Join-Path $destinationPath "build\native\x64\WebView2LoaderStatic.lib"
    if ((Test-Path -LiteralPath $existingHeader) -and (Test-Path -LiteralPath $existingLoader)) {
        Write-Output "WebView2 SDK already available at $destinationPath"
        return
    }
    throw "Destination exists but does not contain a complete WebView2 x64 SDK: $destinationPath"
}

try {
    Invoke-WebRequest -Uri $packageUrl -OutFile $packageFile
    $actualHash = (Get-FileHash -LiteralPath $packageFile -Algorithm SHA256).Hash
    if ($Version -eq "1.0.4443.33" -and $actualHash -ne $expectedHash) {
        throw "The WebView2 SDK package SHA-256 did not match the reviewed value."
    }

    New-Item -ItemType Directory -Force -Path $destinationParent | Out-Null
    [System.IO.Directory]::CreateDirectory($stagingPath) | Out-Null
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [System.IO.Compression.ZipFile]::ExtractToDirectory($packageFile, $stagingPath)

    $header = Join-Path $stagingPath "build\native\include\WebView2.h"
    $loader = Join-Path $stagingPath "build\native\x64\WebView2LoaderStatic.lib"
    if (-not (Test-Path -LiteralPath $header) -or -not (Test-Path -LiteralPath $loader)) {
        throw "The extracted package does not contain the WebView2 header and x64 loader library."
    }

    [System.IO.Directory]::Move($stagingPath, $destinationPath)
    Write-Output "WebView2 SDK $Version extracted to $destinationPath"
    Write-Output "Package SHA-256 $actualHash"
} finally {
    if (Test-Path -LiteralPath $packageFile) {
        Remove-Item -LiteralPath $packageFile -Force
    }
    if (Test-Path -LiteralPath $stagingPath) {
        Remove-Item -LiteralPath $stagingPath -Recurse -Force
    }
}
