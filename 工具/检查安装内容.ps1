[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Root,
    [string]$Version
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$Root = (Resolve-Path -LiteralPath $Root).Path
$sourceRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$nodeName = 'ComfyUI-ChuangJie-Material-Image'
$nodeSource = Join-Path $sourceRoot "bundles/$nodeName"
$nodeFiles = @('__init__.py', 'nodes.py', 'locales/zh/nodeDefs.json')

if (!$Version) {
    [xml]$props = Get-Content -LiteralPath (Join-Path $sourceRoot 'Directory.Build.props') -Raw
    $Version = [string]($props.Project.PropertyGroup | ForEach-Object { $_.Version } | Where-Object { $_ } | Select-Object -First 1)
}
if ($Version -notmatch '^\d+\.\d+\.\d+$') { throw "安装内容版本无效：$Version" }

$actual = @(Get-ChildItem -LiteralPath $Root -Recurse -Force -File | ForEach-Object {
    [IO.Path]::GetRelativePath($Root, $_.FullName).Replace('\', '/')
})
$rootEntries = @(Get-ChildItem -LiteralPath $Root -Force | Select-Object -ExpandProperty Name)
if (@(Compare-Object @('app') $rootEntries).Count) {
    throw "载荷根目录只能包含 app：$($rootEntries -join ', ')"
}
if (@($actual | Where-Object { $_ -notlike 'app/*' }).Count) {
    throw "安装载荷存在 app 目录外的文件：$($actual -join ', ')"
}

$required = @(
    'app/创界ComfyUI启动器.exe',
    'app/ChuangJie.Launcher.Native.dll',
    'app/使用说明.txt',
    'app/bridge/lora_bridge.py',
    'app/bridge/model_bridge.py',
    'app/share/cloudflared.json',
    'app/share/index.html',
    'app/share/share.css',
    'app/share/share.js',
    'app/dependencies/MicrosoftEdgeWebView2Setup.exe',
    'app/dependencies/cloudflared.exe',
    'app/extension-host/ChuangJie.Launcher.ExtensionHost.exe',
    'app/extension-host/coreclr.dll',
    'app/extension-host/hostfxr.dll',
    'app/extension-host/hostpolicy.dll',
    'app/share-protector/ChuangJie.Launcher.ShareProtector.exe',
    'app/share-protector/coreclr.dll',
    'app/share-protector/hostfxr.dll',
    'app/share-protector/hostpolicy.dll',
    'app/Qt6Core.dll',
    'app/Qt6Gui.dll',
    'app/Qt6Network.dll',
    'app/Qt6Qml.dll',
    'app/Qt6Quick.dll',
    'app/Qt6QuickControls2.dll',
    'app/Qt6QuickDialogs2.dll',
    'app/Qt6Multimedia.dll',
    'app/platforms/qwindows.dll',
    'app/tls/qschannelbackend.dll',
    'app/imageformats/qwebp.dll',
    'app/msvcp140.dll',
    'app/msvcp140_1.dll',
    'app/vcruntime140.dll',
    'app/vcruntime140_1.dll',
    'app/licenses/Qt-LICENSE.txt',
    'app/licenses/THIRD_PARTY_NOTICES.txt',
    'app/licenses/WebView2-LICENSE.txt',
    'app/licenses/WebView2-NOTICE.txt',
    'app/licenses/Microsoft-VC-Runtime.txt'
)
foreach ($relative in $required) {
    if ($relative -notin $actual) { throw "安装内容缺少必需文件：$relative" }
}

$entryNames = @($actual | Where-Object { $_ -match '^app/[^/]+\.exe$' })
if ($entryNames.Count -ne 1 -or $entryNames[0] -ne 'app/创界ComfyUI启动器.exe') {
    throw "app 根目录必须且只能有一个启动入口：$($entryNames -join ', ')"
}
if ('app/ChuangJie.Launcher.Qt.exe' -in $actual) {
    throw '安装内容禁止保留内部英文目标 EXE 副本。'
}

$expectedNodePaths = @($nodeFiles | ForEach-Object { "app/comfy_nodes/$nodeName/$_" })
$actualNodePaths = @($actual | Where-Object { $_ -like 'app/comfy_nodes/*' })
if (!$actualNodePaths.Count -or @(Compare-Object $expectedNodePaths $actualNodePaths).Count) {
    throw '内置素材图像节点载荷文件清单不匹配'
}
foreach ($file in $nodeFiles) {
    $builtHash = (Get-FileHash -LiteralPath (Join-Path $Root "app/comfy_nodes/$nodeName/$file") -Algorithm SHA256).Hash
    $sourceHash = (Get-FileHash -LiteralPath (Join-Path $nodeSource $file) -Algorithm SHA256).Hash
    if ($builtHash -ne $sourceHash) {
        throw "内置素材图像节点载荷 SHA-256 不匹配：$file"
    }
}

$cloudflaredManifest = Get-Content -LiteralPath (Join-Path $Root 'app/share/cloudflared.json') -Raw | ConvertFrom-Json
$cloudflaredHash = (Get-FileHash -LiteralPath (Join-Path $Root 'app/dependencies/cloudflared.exe') -Algorithm SHA256).Hash.ToLowerInvariant()
if ($cloudflaredHash -ne $cloudflaredManifest.sha256.ToLowerInvariant()) {
    throw '内置 cloudflared SHA-256 校验失败'
}

$forbiddenExact = @(
    'app/ui/index.html',
    'app/ui/app.js',
    'app/ui/lora.js',
    'app/ui/lora.css',
    'app/ui/responsive.css',
    'app/ui/assets',
    'app/light.webp',
    'app/scenery/light.webp',
    'app/MicrosoftEdgeWebView2Setup.exe',
    'app/cloudflared.exe',
    'app/WebView2Loader.dll',
    'app/Magick.Native-Q8-x64.dll',
    'app/D3DCompiler_47_cor3.dll',
    'app/PenImc_cor3.dll',
    'app/PresentationNative_cor3.dll',
    'app/vcruntime140_cor3.dll',
    'app/wpfgfx_cor3.dll',
    'app/vc_redist.x64.exe',
    'app/THIRD_PARTY_NOTICES.txt',
    'app/license.txt'
)
foreach ($legacy in $forbiddenExact) {
    if ($legacy -in $actual) { throw "安装内容禁止包含旧宿主或重复运行文件：$legacy" }
}
if (@($actual | Where-Object { $_ -match '(?:^|/)(?:preview-host\.js|LoraHostProbe(?:\.exe|\.dll)|scenario\.json|light\.webp)$' }).Count) {
    throw '安装内容意外包含旧界面资源、浏览器模拟宿主或验收夹具。'
}
if (@($actual | Where-Object { $_ -match '(?:^|/)(?:\.env|settings\.local\.json|credentials?\.(?:json|txt)|private\.key)$' }).Count) {
    throw '安装内容意外包含本地敏感配置或凭据文件。'
}

foreach ($directory in Get-ChildItem -LiteralPath $Root -Recurse -Force -Directory) {
    $relative = [IO.Path]::GetRelativePath($Root, $directory.FullName)
    if ($relative -match '[^\x00-\x7F]') {
        throw "安装目录包含非英文目录名：$relative"
    }
}
foreach ($relative in $actual) {
    if ((Get-Item -LiteralPath (Join-Path $Root $relative)).Length -eq 0) {
        throw "安装文件为空：$relative"
    }
}

$qmlFiles = @($actual | Where-Object { $_ -like 'app/qml/*' })
if ($qmlFiles.Count -lt 10) { throw '安装内容缺少 Qt QML 部署文件。' }
$webpVersion = (Get-Item -LiteralPath (Join-Path $Root 'app/imageformats/qwebp.dll')).VersionInfo.FileVersion
if ($webpVersion -and $webpVersion -notmatch '^6\.12\.') {
    throw "qwebp.dll 版本与 Qt 6.12 不匹配：$webpVersion"
}
Write-Output "安装目录白名单通过（$Version）：$($actual.Count) 个程序文件全部位于 app；Qt/QML/qwebp/TLS、自包含 sidecar、运行库与许可证齐全。"
