#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$QtBuildDir,

    [string]$QtRoot = $env:CHUANGJIE_QT_ROOT,
    [string]$WebView2SdkRoot = $env:WEBVIEW2_SDK_ROOT,
    [string]$CrtRoot = $env:CHUANGJIE_VC_CRT_ROOT,
    [string]$WebPPlugin,
    [string]$IsccPath,
    [string]$WebView2Bootstrapper,
    [string]$WebView2Runtime,
    [string]$Cloudflared,
    [string]$StageDirectory,
    [switch]$StageOnly,
    [string]$LegacyPayload,
    [string]$OutputRoot,
    [switch]$SkipInstallValidation
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$sourceRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$projectRoot = [IO.Path]::GetFullPath((Join-Path $sourceRoot '..'))
$utf8 = New-Object Text.UTF8Encoding($false)

function Resolve-RequiredPath {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$Name,
        [Parameter(Mandatory = $true)][ValidateSet('Leaf', 'Container')][string]$Type
    )

    if ([string]::IsNullOrWhiteSpace($Path)) {
        throw "$Name 路径未提供。"
    }
    $resolved = [IO.Path]::GetFullPath($Path)
    if (!(Test-Path -LiteralPath $resolved -PathType $Type)) {
        throw "$Name 不存在：$resolved"
    }
    if ((Get-Item -LiteralPath $resolved -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "$Name 不允许是重解析点：$resolved"
    }
    return $resolved
}

function Get-VersionFromProps {
    param([Parameter(Mandatory = $true)][string]$PropsPath)

    [xml]$props = Get-Content -LiteralPath $PropsPath -Raw
    $version = $props.Project.PropertyGroup | ForEach-Object { $_.Version } | Where-Object { $_ } | Select-Object -First 1
    if (!$version -or $version -notmatch '^\d+\.\d+\.\d+$') {
        throw "Directory.Build.props 缺少有效 Version：$PropsPath"
    }
    return [string]$version
}

function Get-VersionFromCMake {
    param([Parameter(Mandatory = $true)][string]$CMakePath)

    $text = Get-Content -LiteralPath $CMakePath -Raw
    $match = [regex]::Match($text, '(?m)^\s*project\s*\(\s*ChuangJie\.Launcher\.Qt\s+VERSION\s+(\d+\.\d+\.\d+)')
    if (!$match.Success) {
        throw "Qt CMakeLists.txt 缺少 PROJECT_VERSION：$CMakePath"
    }
    return $match.Groups[1].Value
}

function Get-Sha256 {
    param([Parameter(Mandatory = $true)][string]$Path)
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Copy-FileVerified {
    param(
        [Parameter(Mandatory = $true)][string]$Source,
        [Parameter(Mandatory = $true)][string]$Destination
    )

    $parent = Split-Path -Parent $Destination
    if (!(Test-Path -LiteralPath $parent -PathType Container)) {
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
    }
    Copy-Item -LiteralPath $Source -Destination $Destination -Force
    if ((Get-Sha256 $Source) -ne (Get-Sha256 $Destination)) {
        throw "文件复制校验失败：$Destination"
    }
}

function Invoke-DotNetPublish {
    param(
        [Parameter(Mandatory = $true)][string]$Project,
        [Parameter(Mandatory = $true)][string]$Output,
        [Parameter(Mandatory = $true)][string]$Description
    )

    & dotnet publish $Project -c Release -r win-x64 --self-contained true `
        -p:PublishSingleFile=false -p:DebugType=None -p:DebugSymbols=false `
        -o $Output --nologo
    if ($LASTEXITCODE) { throw "$Description 发布失败。" }
}

$propsPath = Join-Path $sourceRoot 'Directory.Build.props'
$version = Get-VersionFromProps $propsPath
$qtCMakeVersion = Get-VersionFromCMake (Join-Path $sourceRoot 'ChuangJie.Launcher.Qt/CMakeLists.txt')
if ($qtCMakeVersion -ne $version) {
    throw "Qt CMake 版本 $qtCMakeVersion 与 Directory.Build.props 版本 $version 不一致。"
}
$frontendPackage = Get-Content -LiteralPath (Join-Path $sourceRoot 'frontend/package.json') -Raw | ConvertFrom-Json
$frontendLock = Get-Content -LiteralPath (Join-Path $sourceRoot 'frontend/package-lock.json') -Raw | ConvertFrom-Json -AsHashtable
if ($frontendPackage.version -ne $version -or $frontendLock['version'] -ne $version -or $frontendLock['packages']['']['version'] -ne $version) {
    throw '前端 package.json / package-lock.json 版本与 Directory.Build.props 不一致。'
}

$QtBuildDir = Resolve-RequiredPath $QtBuildDir 'Qt 构建目录' 'Container'
$QtRoot = Resolve-RequiredPath $QtRoot 'QtRoot' 'Container'
$WebView2SdkRoot = Resolve-RequiredPath $WebView2SdkRoot 'WebView2 SDK' 'Container'
$CrtRoot = Resolve-RequiredPath $CrtRoot 'Visual C++ x64 运行库目录' 'Container'

$qtExe = Join-Path $QtBuildDir 'bin/ChuangJie.Launcher.Qt.exe'
$nativeDll = Join-Path $QtBuildDir 'bin/ChuangJie.Launcher.Native.dll'
$qtExe = Resolve-RequiredPath $qtExe 'Qt 宿主可执行文件' 'Leaf'
$nativeDll = Resolve-RequiredPath $nativeDll 'Native 后端 DLL' 'Leaf'
$windeployqt = Resolve-RequiredPath (Join-Path $QtRoot 'bin/windeployqt.exe') 'windeployqt' 'Leaf'
$qmlSourceRoot = Resolve-RequiredPath (Join-Path $sourceRoot 'ChuangJie.Launcher.Qt/qml') 'QML 源码目录' 'Container'

if ($WebPPlugin) {
    $WebPPlugin = Resolve-RequiredPath $WebPPlugin 'qwebp.dll' 'Leaf'
}

$runtimeRoot = [IO.Path]::GetFullPath((Join-Path $sourceRoot '.runtime')).TrimEnd('\') + '\'
$stamp = [DateTimeOffset]::UtcNow.ToOffset([TimeSpan]::FromHours(8)).ToString('yyyyMMdd-HHmmss-fff')
$staging = if ($StageDirectory) {
    [IO.Path]::GetFullPath($StageDirectory)
} else {
    Join-Path $sourceRoot ".runtime/r093/standalone/stage-$stamp"
}
$payload = Join-Path $staging 'payload'
$appPayload = Join-Path $payload 'app'
$dependencies = Join-Path $appPayload 'dependencies'
$licenses = Join-Path $appPayload 'licenses'
$workRoot = Join-Path $staging 'work'

if ($StageDirectory) {
    $resolvedStaging = [IO.Path]::GetFullPath($staging)
    if (Test-Path -LiteralPath $resolvedStaging) {
        throw "指定暂存目录已存在，拒绝覆盖：$resolvedStaging"
    }
    $ancestor = $resolvedStaging
    while ($ancestor) {
        if ((Test-Path -LiteralPath $ancestor) -and ((Get-Item -LiteralPath $ancestor -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "暂存路径包含重解析点：$ancestor"
        }
        $parent = Split-Path -Parent $ancestor
        if ($parent -eq $ancestor) { break }
        $ancestor = $parent
    }
} else {
    $resolvedStaging = [IO.Path]::GetFullPath($staging)
    if (!$resolvedStaging.StartsWith($runtimeRoot, [StringComparison]::OrdinalIgnoreCase)) {
        throw "构建暂存目录越出隔离运行目录：$resolvedStaging"
    }
}

if (Test-Path -LiteralPath $staging) { throw "构建暂存目录已存在：$staging" }
New-Item -ItemType Directory -Path $payload, $appPayload, $dependencies, $licenses, $workRoot -Force | Out-Null

# 1. 主程序：只保留中文正式入口，不复制内部英文目标名。
$entryName = '创界ComfyUI启动器.exe'
$entryPath = Join-Path $appPayload $entryName
Copy-FileVerified $qtExe $entryPath
Copy-FileVerified $nativeDll (Join-Path $appPayload 'ChuangJie.Launcher.Native.dll')

# 2. Qt 运行时与 QML 插件由 windeployqt 部署，再显式校验关键组件。
$deployLog = Join-Path $workRoot 'windeployqt.log'
$deployErrorLog = Join-Path $workRoot 'windeployqt.err.log'
& $windeployqt '--release' '--qmldir' $qmlSourceRoot '--compiler-runtime' $entryPath `
    1> $deployLog 2> $deployErrorLog
$deployExit = $LASTEXITCODE
if ($deployExit) {
    $detail = (Get-Content -LiteralPath $deployErrorLog -Raw -ErrorAction SilentlyContinue)
    throw "windeployqt 部署失败（退出码 $deployExit）：$detail"
}

$requiredQtDlls = @(
    'Qt6Core.dll', 'Qt6Gui.dll', 'Qt6Network.dll', 'Qt6Qml.dll', 'Qt6Quick.dll',
    'Qt6QuickControls2.dll', 'Qt6QuickDialogs2.dll', 'Qt6Multimedia.dll'
)
foreach ($dll in $requiredQtDlls) {
    if (!(Test-Path -LiteralPath (Join-Path $appPayload $dll) -PathType Leaf)) {
        throw "Qt 运行时缺少必需 DLL：$dll"
    }
}
foreach ($directory in @('platforms', 'imageformats', 'qml', 'tls', 'networkinformation', 'multimedia')) {
    if (!(Test-Path -LiteralPath (Join-Path $appPayload $directory) -PathType Container)) {
        throw "Qt 运行时缺少必需插件目录：$directory"
    }
}
$qschannel = Join-Path $appPayload 'tls/qschannelbackend.dll'
if (!(Test-Path -LiteralPath $qschannel -PathType Leaf)) {
    throw 'Qt 运行时缺少 Windows Schannel TLS 插件：tls/qschannelbackend.dll'
}
if (!(Test-Path -LiteralPath (Join-Path $appPayload 'platforms/qwindows.dll') -PathType Leaf)) {
    throw 'Qt 运行时缺少 Windows 平台插件：platforms/qwindows.dll'
}
if (!(Test-Path -LiteralPath (Join-Path $appPayload 'imageformats/qwebp.dll') -PathType Leaf)) {
    if (!$WebPPlugin) {
        throw 'Qt 套件未部署 imageformats/qwebp.dll，请通过 -WebPPlugin 提供匹配版本的 qwebp.dll。'
    }
    Copy-FileVerified $WebPPlugin (Join-Path $appPayload 'imageformats/qwebp.dll')
}
$webpVersion = (Get-Item -LiteralPath (Join-Path $appPayload 'imageformats/qwebp.dll')).VersionInfo.FileVersion
if ($webpVersion -and $webpVersion -notmatch '^6\.12\.') {
    throw "qwebp.dll 版本与 Qt 6.12 不匹配：$webpVersion"
}

# 3. Visual C++ x64 运行库（显式复制，不依赖目标机预装）。
$crtFiles = @('msvcp140.dll', 'msvcp140_1.dll', 'vcruntime140.dll', 'vcruntime140_1.dll')
foreach ($crtFile in $crtFiles) {
    $crtSource = Join-Path $CrtRoot $crtFile
    if (!(Test-Path -LiteralPath $crtSource -PathType Leaf)) {
        throw "Visual C++ x64 运行库缺少必需 DLL：$crtSource"
    }
    Copy-FileVerified $crtSource (Join-Path $appPayload $crtFile)
}

# 4. 自包含 .NET sidecar（内置运行时，不依赖目标机安装 .NET）。
$extensionProject = Join-Path $sourceRoot 'ChuangJie.Launcher.Native/business/extensions/sidecar/ChuangJie.Launcher.ExtensionHost.csproj'
$shareProject = Join-Path $sourceRoot 'ChuangJie.Launcher.Native/business/sharing/compat/ChuangJie.Launcher.ShareProtector.csproj'
$extensionOutput = Join-Path $workRoot 'extension-host'
$shareOutput = Join-Path $workRoot 'share-protector'
Invoke-DotNetPublish $extensionProject $extensionOutput '扩展宿主'
Invoke-DotNetPublish $shareProject $shareOutput '分享密码兼容工具'
foreach ($sidecar in @(
    @{ Path = $extensionOutput; Dest = (Join-Path $appPayload 'extension-host'); Exe = 'ChuangJie.Launcher.ExtensionHost.exe' },
    @{ Path = $shareOutput; Dest = (Join-Path $appPayload 'share-protector'); Exe = 'ChuangJie.Launcher.ShareProtector.exe' }
)) {
    foreach ($required in @($sidecar.Exe, 'coreclr.dll', 'hostfxr.dll', 'hostpolicy.dll')) {
        if (!(Test-Path -LiteralPath (Join-Path $sidecar.Path $required) -PathType Leaf)) {
            throw "自包含 sidecar 缺少 $required：$($sidecar.Path)"
        }
    }
    New-Item -ItemType Directory -Path $sidecar.Dest -Force | Out-Null
    Copy-Item -Path (Join-Path $sidecar.Path '*') -Destination $sidecar.Dest -Recurse -Force
}

# 5. 随包 Python 桥、分享页面、素材节点与仓库内使用说明。
$bridgeSource = Join-Path $sourceRoot 'ChuangJie.Launcher.App/bridge'
foreach ($file in @('lora_bridge.py', 'model_bridge.py')) {
    Copy-FileVerified (Join-Path $bridgeSource $file) (Join-Path $appPayload "bridge/$file")
}
$shareSource = Join-Path $sourceRoot 'ChuangJie.Launcher.App/share'
foreach ($file in @('cloudflared.json', 'index.html', 'share.css', 'share.js')) {
    Copy-FileVerified (Join-Path $shareSource $file) (Join-Path $appPayload "share/$file")
}
$nodeName = 'ComfyUI-ChuangJie-Material-Image'
$nodeSource = Join-Path $sourceRoot "bundles/$nodeName"
foreach ($file in @('__init__.py', 'nodes.py', 'locales/zh/nodeDefs.json')) {
    Copy-FileVerified (Join-Path $nodeSource $file) (Join-Path $appPayload "comfy_nodes/$nodeName/$file")
}
Copy-FileVerified (Join-Path $sourceRoot '文档/使用说明.md') (Join-Path $appPayload '使用说明.txt')

# 6. 外部工具：WebView2 引导程序与 cloudflared（仅打包一份）。
$webViewBootstrapperPath = if ($WebView2Bootstrapper) {
    Resolve-RequiredPath $WebView2Bootstrapper 'WebView2 引导程序' 'Leaf'
} else {
    $localBootstrapper = Join-Path $sourceRoot '.runtime/tools/MicrosoftEdgeWebView2Setup.exe'
    if (Test-Path -LiteralPath $localBootstrapper -PathType Leaf) {
        Resolve-RequiredPath $localBootstrapper 'WebView2 引导程序' 'Leaf'
    } else {
        throw '未找到 WebView2 引导程序；请通过 -WebView2Bootstrapper 指定已校验的 Microsoft 官方安装器。'
    }
}
if ((Get-Item -LiteralPath $webViewBootstrapperPath).Length -gt 10MB) {
    throw 'WebView2 安装引导程序大小异常。'
}
$bootstrapperSignature = Get-AuthenticodeSignature -LiteralPath $webViewBootstrapperPath
if ($bootstrapperSignature.Status -ne 'Valid' -or $bootstrapperSignature.SignerCertificate.Subject -notmatch 'Microsoft Corporation') {
    throw 'WebView2 安装引导程序缺少有效 Microsoft 数字签名。'
}
Copy-FileVerified $webViewBootstrapperPath (Join-Path $dependencies 'MicrosoftEdgeWebView2Setup.exe')
if ($WebView2Runtime) {
    $runtimeInstaller = Resolve-RequiredPath $WebView2Runtime 'WebView2 x64 离线安装程序' 'Leaf'
    $runtimeSignature = Get-AuthenticodeSignature -LiteralPath $runtimeInstaller
    if ($runtimeSignature.Status -ne 'Valid' -or $runtimeSignature.SignerCertificate.Subject -notmatch 'Microsoft Corporation' -or
        (Get-Item -LiteralPath $runtimeInstaller).Length -lt 10MB -or
        (Split-Path $runtimeInstaller -Leaf) -ne 'MicrosoftEdgeWebView2RuntimeInstallerX64.exe') {
        throw '请提供有效且已签名的 Microsoft WebView2 x64 Evergreen 离线安装程序。'
    }
    Copy-FileVerified $runtimeInstaller (Join-Path $dependencies 'MicrosoftEdgeWebView2RuntimeInstallerX64.exe')
}

$cloudflaredManifest = Get-Content -LiteralPath (Join-Path $appPayload 'share/cloudflared.json') -Raw | ConvertFrom-Json
$cloudflaredPath = if ($Cloudflared) {
    Resolve-RequiredPath $Cloudflared 'cloudflared' 'Leaf'
} else {
    $localCloudflared = Join-Path $sourceRoot '.runtime/tools/cloudflared-2026.12.0.exe'
    if (Test-Path -LiteralPath $localCloudflared -PathType Leaf) {
        Resolve-RequiredPath $localCloudflared 'cloudflared' 'Leaf'
    } else {
        throw '未找到 cloudflared；请通过 -Cloudflared 指定与 share/cloudflared.json SHA-256 一致的文件。'
    }
}
if ((Get-Sha256 $cloudflaredPath) -ne $cloudflaredManifest.sha256.ToLowerInvariant()) {
    throw 'cloudflared SHA-256 与 share/cloudflared.json 不一致。'
}
Copy-FileVerified $cloudflaredPath (Join-Path $dependencies 'cloudflared.exe')

# 7. 许可证：Qt、第三方声明、WebView2 SDK、Microsoft 运行库。
Copy-FileVerified (Join-Path $sourceRoot 'ChuangJie.Launcher.Native/Qt-LICENSE.txt') (Join-Path $licenses 'Qt-LICENSE.txt')
Copy-FileVerified (Join-Path $sourceRoot 'frontend/THIRD_PARTY_NOTICES.txt') (Join-Path $licenses 'THIRD_PARTY_NOTICES.txt')
$webViewLicense = Join-Path $WebView2SdkRoot 'LICENSE.txt'
$webViewNotice = Join-Path $WebView2SdkRoot 'NOTICE.txt'
foreach ($file in @($webViewLicense, $webViewNotice)) {
    if (Test-Path -LiteralPath $file -PathType Leaf) {
        Copy-FileVerified $file (Join-Path $licenses ("WebView2-" + (Split-Path -Leaf $file)))
    }
}
$dotnetLicense = Join-Path $extensionOutput 'LICENSE.txt'
if (Test-Path -LiteralPath $dotnetLicense -PathType Leaf) {
    Copy-FileVerified $dotnetLicense (Join-Path $licenses 'dotnet-LICENSE.txt')
}
$thirdPartyLicense = Join-Path $extensionOutput 'THIRD-PARTY-NOTICES.TXT'
if (Test-Path -LiteralPath $thirdPartyLicense -PathType Leaf) {
    Copy-FileVerified $thirdPartyLicense (Join-Path $licenses 'dotnet-THIRD-PARTY-NOTICES.txt')
}
$crtNotice = @"
Microsoft Visual C++ 2022 x64 Runtime

本安装包随附 msvcp140.dll、msvcp140_1.dll、vcruntime140.dll 与 vcruntime140_1.dll。
这些文件来自 Microsoft Visual Studio Build Tools 的 Microsoft.VC145.CRT 可再发行组件，
受 Microsoft Visual C++ Redistributable 许可条款约束：
https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist
"@
[IO.File]::WriteAllText((Join-Path $licenses 'Microsoft-VC-Runtime.txt'), $crtNotice, $utf8)
$dotnetNotice = @"
.NET 10 self-contained runtime

extension-host 与 share-protector 目录包含 .NET 10 运行时文件。
.NET 依据 MIT License 分发：
https://github.com/dotnet/runtime/blob/main/LICENSE.TXT
"@
[IO.File]::WriteAllText((Join-Path $licenses 'dotnet-README.txt'), $dotnetNotice, $utf8)

# 8. 拒绝 -LegacyPayload 带入用户数据；仅允许显式旧验收/资源来源且不复制用户目录。
if ($LegacyPayload) {
    $legacyRoot = Resolve-RequiredPath $LegacyPayload 'LegacyPayload' 'Container'
    if (!(Test-Path -LiteralPath (Join-Path $legacyRoot 'app/创界ComfyUI启动器.exe') -PathType Leaf)) {
        throw 'LegacyPayload 需要指向解包后的旧版安装根目录。'
    }
}

# 9. 白名单与清单。
& (Join-Path $PSScriptRoot '检查安装内容.ps1') -Root $payload -Version $version

$entries = @(Get-ChildItem -LiteralPath $payload -Recurse -File | Sort-Object FullName | ForEach-Object {
    [pscustomobject]@{
        Path = [IO.Path]::GetRelativePath($payload, $_.FullName).Replace('\', '/')
        Size = $_.Length
        SHA256 = Get-Sha256 $_.FullName
    }
})
$entries | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $staging '安装内容.json') -Encoding utf8

$portableRoot = Join-Path $staging 'portable'
New-Item -ItemType Directory -Path $portableRoot -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $payload 'app') -Destination (Join-Path $portableRoot 'app') -Recurse -Force
$portableReadme = @"
# 创界 ComfyUI 启动器 $version 便携版

解压到非 C 盘目录后运行 app\创界ComfyUI启动器.exe。
首次启动会在便携目录下创建 data、extensions、materials、mods、tools。
完整说明见 app\使用说明.txt。
"@
[IO.File]::WriteAllText((Join-Path $portableRoot '使用说明.txt'), $portableReadme, $utf8)

if ($StageOnly) {
    Write-Output "STAGE=$staging"
    Write-Output "PAYLOAD=$payload"
    Write-Output "ENTRY=$(Join-Path $appPayload $entryName)"
    Write-Output "PORTABLE=$portableRoot"
    return
}

if (!$IsccPath) {
    $candidates = @(
        (Join-Path $sourceRoot '.runtime/r093/temp/innosetup-6.7.4/bin/ISCC.exe'),
        (Join-Path $sourceRoot '.runtime/tools/innosetup/ISCC.exe'),
        'C:/Program Files (x86)/Inno Setup 6/ISCC.exe',
        'C:/Program Files/Inno Setup 6/ISCC.exe'
    )
    $IsccPath = $candidates | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
}
if (!$IsccPath -or !(Test-Path -LiteralPath $IsccPath -PathType Leaf)) {
    throw "未找到 Inno Setup 6 编译器；请通过 -IsccPath 指定。待安装目录：$payload"
}
$IsccPath = Resolve-RequiredPath $IsccPath 'ISCC.exe' 'Leaf'

$setupName = "ChuangJie-ComfyUI-Launcher-$version-win-x64-Setup.exe"
$portableName = "ChuangJie-ComfyUI-Launcher-$version-win-x64-Portable.zip"
$sourceName = "ChuangJie-ComfyUI-Launcher-$version-Source.zip"
$issPath = Join-Path $PSScriptRoot '安装程序/启动器.iss'

# Inno 的 /F 参数会自动追加 .exe，这里只传基名，避免生成 .exe.exe。
$setupBaseName = [IO.Path]::GetFileNameWithoutExtension($setupName)
& $IsccPath "/DAppVersion=$version" "/DPayloadDir=$payload" "/O$staging" "/F$setupBaseName" $issPath
if ($LASTEXITCODE) { throw '正式安装程序编译失败；现有成品未改动。' }
$setupPath = Join-Path $staging $setupName
if (!(Test-Path -LiteralPath $setupPath -PathType Leaf) -or (Get-Item -LiteralPath $setupPath).Length -lt 1MB) {
    throw '正式安装程序缺失或大小异常。'
}

# ValidationBuild 使用固定测试身份，用于隔离安装验收，不触碰正式卸载登记。
& $IsccPath "/DAppVersion=$version" "/DPayloadDir=$payload" '/DValidationBuild=1' "/O$staging" '/FValidationSetup' $issPath
if ($LASTEXITCODE) { throw 'ValidationBuild 安装程序编译失败；现有成品未改动。' }
$validationSetup = Join-Path $staging 'ValidationSetup.exe'

$portableZip = Join-Path $staging $portableName
if (Test-Path -LiteralPath $portableZip) { Remove-Item -LiteralPath $portableZip -Force }
Compress-Archive -LiteralPath (Join-Path $portableRoot 'app'), (Join-Path $portableRoot '使用说明.txt') -DestinationPath $portableZip -CompressionLevel Optimal

$releaseNotesSource = Join-Path $sourceRoot "文档/发布记录/$version/发布说明.md"
if (!(Test-Path -LiteralPath $releaseNotesSource -PathType Leaf)) {
    throw "缺少发布说明源文档：$releaseNotesSource"
}
$releaseNotesBody = (Get-Content -LiteralPath $releaseNotesSource -Raw).TrimEnd()
$updateMetadata = "CHUANGJIE_UPDATE_V1|$version|$setupName|$((Get-Item -LiteralPath $setupPath).Length)|$(Get-Sha256 $setupPath)"
$releaseNotesOutput = $releaseNotesBody + "`n`n## 校验信息`n`n``````text`n$updateMetadata`n```````n"
$releaseNotesPath = Join-Path $staging '发布说明.md'
[IO.File]::WriteAllText($releaseNotesPath, $releaseNotesOutput, $utf8)

if (!$SkipInstallValidation) {
    & (Join-Path $PSScriptRoot '验收安装程序.ps1') `
        -Installer $validationSetup `
        -Payload $payload `
        -Evidence (Join-Path $staging '安装验收') `
        -Version $version `
        -PortableZip $portableZip `
        -LegacyPayload $LegacyPayload
    if ($LASTEXITCODE) { throw '隔离安装验收失败；现有成品未改动。' }
}

# 10. 版本化成品目录；绝不删除其他版本或历史文件。
$deliveries = if ($OutputRoot) {
    [IO.Path]::GetFullPath($OutputRoot)
} else {
    Join-Path $projectRoot "成品/$version"
}
if (Test-Path -LiteralPath $deliveries -PathType Leaf) { throw "成品输出路径不是目录：$deliveries" }
New-Item -ItemType Directory -Path $deliveries -Force | Out-Null

$pendingRoot = Join-Path $deliveries (".pending-$stamp-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $pendingRoot -Force | Out-Null
try {
    Copy-Item -LiteralPath $setupPath -Destination (Join-Path $pendingRoot $setupName)
    Copy-Item -LiteralPath $portableZip -Destination (Join-Path $pendingRoot $portableName)
    Copy-Item -LiteralPath (Join-Path $sourceRoot '文档/使用说明.md') -Destination (Join-Path $pendingRoot '使用说明.md')
    Copy-Item -LiteralPath (Join-Path $staging '安装内容.json') -Destination (Join-Path $pendingRoot '安装内容.json')
    Copy-Item -LiteralPath $releaseNotesPath -Destination (Join-Path $pendingRoot '发布说明.md')

    $sourceArchive = Join-Path $pendingRoot $sourceName
    & python -B (Join-Path $PSScriptRoot 'create_source_archive.py') `
        --source-root $sourceRoot `
        --version $version `
        --output $sourceArchive
    if ($LASTEXITCODE) { throw '源码归档生成失败；现有成品未改动。' }

    $deliveredFiles = @($setupName, $portableName, $sourceName)
    $shaLines = foreach ($name in $deliveredFiles) {
        "$(Get-Sha256 (Join-Path $pendingRoot $name))  $name"
    }
    [IO.File]::WriteAllLines((Join-Path $pendingRoot 'SHA256.txt'), $shaLines, $utf8)

    $setupInfo = Get-Item -LiteralPath (Join-Path $pendingRoot $setupName)
    $portableInfo = Get-Item -LiteralPath (Join-Path $pendingRoot $portableName)
    $sourceInfo = Get-Item -LiteralPath (Join-Path $pendingRoot $sourceName)
    $manifest = [ordered]@{
        Version = $version
        SourceCommit = (git -C $sourceRoot rev-parse HEAD 2>$null | Out-String).Trim()
        Setup = [ordered]@{ Path = $setupName; Size = $setupInfo.Length; SHA256 = Get-Sha256 $setupInfo.FullName }
        Installer = [ordered]@{ Path = $setupName; Size = $setupInfo.Length; SHA256 = Get-Sha256 $setupInfo.FullName }
        Portable = [ordered]@{ Path = $portableName; Size = $portableInfo.Length; SHA256 = Get-Sha256 $portableInfo.FullName }
        SourceArchive = [ordered]@{ Path = $sourceName; Size = $sourceInfo.Length; SHA256 = Get-Sha256 $sourceInfo.FullName }
        UpdateMetadata = $updateMetadata
        InstalledFiles = $entries
    }
    $manifest | ConvertTo-Json -Depth 7 | Set-Content -LiteralPath (Join-Path $pendingRoot '文件清单.json') -Encoding utf8

    foreach ($file in Get-ChildItem -LiteralPath $pendingRoot -File) {
        $target = Join-Path $deliveries $file.Name
        if (Test-Path -LiteralPath $target) {
            if ((Get-Sha256 $target) -ne (Get-Sha256 $file.FullName)) {
                throw "成品目录已有同名不同内容文件，拒绝覆盖：$target"
            }
        }
    }
    foreach ($file in Get-ChildItem -LiteralPath $pendingRoot -File) {
        $target = Join-Path $deliveries $file.Name
        Copy-Item -LiteralPath $file.FullName -Destination $target -Force
        if ((Get-Sha256 $target) -ne (Get-Sha256 $file.FullName)) {
            throw "成品复制校验失败：$target"
        }
    }
    Remove-Item -LiteralPath $pendingRoot -Recurse -Force
}
catch {
    throw "成品输出失败；旧成品与历史版本保持不动，中间目录保留：$pendingRoot。$($_.Exception.Message)"
}

Write-Output "VERSION=$version"
Write-Output "OUTPUT=$deliveries"
Write-Output "SETUP=$(Join-Path $deliveries $setupName)"
Write-Output "PORTABLE=$(Join-Path $deliveries $portableName)"
Write-Output "SOURCE=$(Join-Path $deliveries $sourceName)"
Write-Output "STAGE=$staging"
Write-Output "ENTRY=$(Join-Path $appPayload $entryName)"
