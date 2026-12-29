[CmdletBinding()]
param(
    [string]$QtRoot = $env:CHUANGJIE_QT_ROOT,
    [string]$ToolsRoot = $env:CHUANGJIE_QT_TOOLS_ROOT,
    [string]$CMakePath = $env:CHUANGJIE_CMAKE_PATH,
    [string]$VcVarsPath = $env:CHUANGJIE_VC_VARS64,
    [string]$CrtRoot = $env:CHUANGJIE_VC_CRT_ROOT,
    [Parameter(Mandatory = $true)]
    [ValidateNotNullOrEmpty()]
    [string]$OutputDirectory,
    [ValidateSet('Debug', 'Release', 'RelWithDebInfo', 'MinSizeRel')]
    [string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Resolve-ExistingDirectory {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$Name
    )

    $resolved = [IO.Path]::GetFullPath($Path)
    if (!(Test-Path -LiteralPath $resolved -PathType Container)) {
        throw "$Name 目录不存在：$resolved"
    }
    return $resolved
}

function Resolve-ExistingFile {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$Name
    )

    $resolved = [IO.Path]::GetFullPath($Path)
    if (!(Test-Path -LiteralPath $resolved -PathType Leaf)) {
        throw "$Name 文件不存在：$resolved"
    }
    return $resolved
}

function Quote-CmdArgument {
    param([Parameter(Mandatory = $true)][string]$Value)

    return '"' + $Value + '"'
}

function Invoke-VisualStudioTool {
    param(
        [Parameter(Mandatory = $true)][string]$ToolPath,
        [Parameter(Mandatory = $true)][string[]]$Arguments,
        [Parameter(Mandatory = $true)][string]$Description,
        [Parameter(Mandatory = $true)][string]$VisualStudioVars
    )

    $quotedArguments = @($Arguments | ForEach-Object { Quote-CmdArgument ([string]$_) }) -join ' '
    $commandFile = Join-Path ([IO.Path]::GetTempPath()) ('chuangjie-native-command-' + [Guid]::NewGuid().ToString('N') + '.cmd')
    $commandLines = @(
        '@echo off',
        'chcp 65001 >nul',
        ('call "' + $VisualStudioVars + '"'),
        'if errorlevel 1 exit /b %errorlevel%',
        (('"' + $ToolPath + '" ') + $quotedArguments),
        'exit /b %errorlevel%'
    )
    [IO.File]::WriteAllText(
        $commandFile,
        ($commandLines -join [Environment]::NewLine),
        (New-Object Text.UTF8Encoding($false))
    )
    try {
        & cmd.exe /d /s /c ('call "' + $commandFile + '"')
        $exitCode = $LASTEXITCODE
    }
    finally {
        if (Test-Path -LiteralPath $commandFile) {
            Remove-Item -LiteralPath $commandFile -Force
        }
    }
    if ($exitCode -ne 0) {
        throw "$Description 失败，退出代码：$exitCode"
    }
}

$sourceRoot = Resolve-ExistingDirectory (Join-Path $PSScriptRoot '..') '源码根目录'
$nativeSource = Resolve-ExistingDirectory (Join-Path $sourceRoot 'ChuangJie.Launcher.Native') '原生后端源码'
$nativeCMake = Resolve-ExistingFile (Join-Path $nativeSource 'CMakeLists.txt') '原生后端 CMakeLists.txt'
$qtRoot = Resolve-ExistingDirectory $QtRoot 'QtRoot'

$toolsRoot = Resolve-ExistingDirectory $ToolsRoot 'Qt 工具目录'
$cmakePath = if ($CMakePath) { $CMakePath } else { Join-Path $toolsRoot 'CMake_64\bin\cmake.exe' }
$cmake = Resolve-ExistingFile $cmakePath 'CMake'
$ninja = Resolve-ExistingFile (Join-Path $toolsRoot 'Ninja\ninja.exe') 'Ninja'
$vcVars = Resolve-ExistingFile $VcVarsPath 'Visual Studio x64 环境脚本'
$windeployqt = Resolve-ExistingFile (Join-Path $qtRoot 'bin\windeployqt.exe') 'windeployqt'
$qtBin = Resolve-ExistingDirectory (Join-Path $qtRoot 'bin') 'Qt bin'
$crtRoot = Resolve-ExistingDirectory $CrtRoot 'Visual C++ x64 运行库目录'

$output = [IO.Path]::GetFullPath($OutputDirectory)
if (!(Test-Path -LiteralPath $output)) {
    New-Item -ItemType Directory -Path $output -Force | Out-Null
}
if (!(Test-Path -LiteralPath $output -PathType Container)) {
    throw "输出路径不是目录：$output"
}

$nativeSourceWithSeparator = $nativeSource.TrimEnd('\', '/') + [IO.Path]::DirectorySeparatorChar
$outputWithSeparator = $output.TrimEnd('\', '/') + [IO.Path]::DirectorySeparatorChar
$outputInsideNativeSource = $output.Equals($nativeSource, [StringComparison]::OrdinalIgnoreCase) -or $outputWithSeparator.StartsWith($nativeSourceWithSeparator, [StringComparison]::OrdinalIgnoreCase)
if ($outputInsideNativeSource) {
    throw "输出目录不能位于原生后端源码目录内：$output"
}

$buildDirectory = Join-Path ([IO.Path]::GetTempPath()) ('chuangjie-launcher-native-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $buildDirectory -Force | Out-Null
$completed = $false
try {
    Invoke-VisualStudioTool $cmake @(
        '-S', $nativeSource,
        '-B', $buildDirectory,
        '-G', 'Ninja',
        "-DCMAKE_BUILD_TYPE=$Configuration",
        '-DBUILD_TESTING=OFF',
        ('-DCMAKE_MAKE_PROGRAM=' + $ninja),
        ('-DCMAKE_PREFIX_PATH=' + $qtRoot),
        ('-DCMAKE_INSTALL_PREFIX=' + $output)
    ) 'CMake 配置' $vcVars

    Invoke-VisualStudioTool $cmake @(
        '--build', $buildDirectory,
        '--config', $Configuration,
        '--parallel'
    ) '原生后端构建' $vcVars

    Invoke-VisualStudioTool $cmake @(
        '--install', $buildDirectory,
        '--config', $Configuration
    ) '原生后端安装' $vcVars

    $nativeDll = Join-Path $output 'ChuangJie.Launcher.Native.dll'
    if (!(Test-Path -LiteralPath $nativeDll -PathType Leaf)) {
        throw "CMake 安装未生成原生后端 DLL：$nativeDll"
    }

    $deployConfiguration = if ($Configuration -eq 'Debug') { '--debug' } else { '--release' }
    Invoke-VisualStudioTool $windeployqt @(
        $deployConfiguration,
        '--no-plugins',
        '--no-translations',
        $nativeDll
    ) 'Qt 运行时部署' $vcVars

    $qtCore = Join-Path $output 'Qt6Core.dll'
    if (!(Test-Path -LiteralPath $qtCore -PathType Leaf)) {
        throw "windeployqt 未部署 Qt6Core.dll：$qtCore"
    }
    $qtNetwork = Join-Path $output 'Qt6Network.dll'
    if (!(Test-Path -LiteralPath $qtNetwork -PathType Leaf)) {
        throw "windeployqt 未部署 Qt6Network.dll：$qtNetwork"
    }

    $tlsPluginName = if ($Configuration -eq 'Debug') { 'qschannelbackendd.dll' } else { 'qschannelbackend.dll' }
    $tlsPluginSource = Join-Path $qtRoot (Join-Path 'plugins\tls' $tlsPluginName)
    if (!(Test-Path -LiteralPath $tlsPluginSource -PathType Leaf)) {
        throw "Qt 安装缺少 Windows Schannel TLS 插件：$tlsPluginSource"
    }
    $tlsPluginDirectory = Join-Path $output 'tls'
    New-Item -ItemType Directory -Path $tlsPluginDirectory -Force | Out-Null
    $tlsPlugin = Join-Path $tlsPluginDirectory $tlsPluginName
    Copy-Item -LiteralPath $tlsPluginSource -Destination $tlsPlugin -Force
    if (!(Test-Path -LiteralPath $tlsPlugin -PathType Leaf)) {
        throw "Windows Schannel TLS 插件未部署：$tlsPlugin"
    }

    $runtimeFiles = @(
        'msvcp140.dll',
        'msvcp140_1.dll',
        'vcruntime140.dll',
        'vcruntime140_1.dll'
    )
    foreach ($runtimeFile in $runtimeFiles) {
        $runtimeSource = Join-Path $crtRoot $runtimeFile
        if (!(Test-Path -LiteralPath $runtimeSource -PathType Leaf)) {
            throw "Visual C++ x64 运行库缺少必需 DLL：$runtimeSource"
        }
        Copy-Item -LiteralPath $runtimeSource -Destination (Join-Path $output $runtimeFile) -Force
    }
    foreach ($runtimeFile in $runtimeFiles) {
        if (!(Test-Path -LiteralPath (Join-Path $output $runtimeFile) -PathType Leaf)) {
            throw "未部署 Visual C++ x64 运行库 DLL：$runtimeFile"
        }
    }

    $licenseSource = Join-Path $nativeSource 'Qt-LICENSE.txt'
    if (!(Test-Path -LiteralPath $licenseSource -PathType Leaf)) {
        throw "Qt 运行时许可文件缺失：$licenseSource"
    }
    $licenseDirectory = Join-Path $output 'licenses'
    New-Item -ItemType Directory -Path $licenseDirectory -Force | Out-Null
    $licensePath = Join-Path $licenseDirectory 'Qt-LICENSE.txt'
    Copy-Item -LiteralPath $licenseSource -Destination $licensePath -Force

    $completed = $true
    [pscustomobject]@{
        Configuration = $Configuration
        OutputDirectory = $output
        NativeDll = $nativeDll
        QtCore = $qtCore
        QtNetwork = $qtNetwork
        TlsPlugin = $tlsPlugin
        VcRuntimeFiles = $runtimeFiles
        QtLicense = $licensePath
    } | ConvertTo-Json -Compress
}
catch {
    throw "原生后端构建失败。CMake 暂存目录已保留：$buildDirectory。$($_.Exception.Message)"
}
finally {
    if ($completed -and (Test-Path -LiteralPath $buildDirectory)) {
        Remove-Item -LiteralPath $buildDirectory -Recurse -Force
    }
}
