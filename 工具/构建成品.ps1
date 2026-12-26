param(
    [string]$IsccPath,
    [switch]$StageOnly,
    [string]$WebView2Bootstrapper,
    [string]$Cloudflared,
    [string]$QtRoot,
    [string]$ToolsRoot,
    [string]$VcVarsPath,
    [string]$CrtRoot,
    [switch]$MoveSupersededToDeletion
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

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
    return $resolved
}

$sourceRoot = Split-Path $PSScriptRoot -Parent
$projectRoot = Split-Path $sourceRoot -Parent
$version = ([xml](Get-Content -Raw (Join-Path $sourceRoot 'ChuangJie.Launcher.App/ChuangJie.Launcher.App.csproj'))).Project.PropertyGroup.Version
$QtRoot = Resolve-RequiredPath $QtRoot 'QtRoot' 'Container'
$ToolsRoot = Resolve-RequiredPath $ToolsRoot 'Qt 工具目录' 'Container'
$VcVarsPath = Resolve-RequiredPath $VcVarsPath 'Visual Studio x64 环境脚本' 'Leaf'
$CrtRoot = Resolve-RequiredPath $CrtRoot 'Visual C++ x64 运行库目录' 'Container'
$stamp = [DateTimeOffset]::UtcNow.ToOffset([TimeSpan]::FromHours(8)).ToString('yyyyMMdd-HHmmss-fff')
$staging = Join-Path $sourceRoot ".runtime/installer-$stamp"
$publish = Join-Path $staging 'publish'
$package = Join-Path $staging 'payload'
$appPayload = Join-Path $package 'app'
$dependencies = Join-Path $appPayload 'dependencies'
$nodeName = 'ComfyUI-ChuangJie-Material-Image'
$materialModule = Join-Path (Split-Path $projectRoot -Parent) "模块节点/创界素材图像节点开发/源码/$nodeName/nodes.py"
$materialBundle = Join-Path $sourceRoot "bundles/$nodeName/nodes.py"
if (Test-Path -LiteralPath $materialModule -PathType Leaf) {
    if ((Get-FileHash -LiteralPath $materialModule -Algorithm SHA256).Hash -ne (Get-FileHash -LiteralPath $materialBundle -Algorithm SHA256).Hash) {
        throw '内置素材图像节点与权威模块源码不一致，请同步 nodes.py 后重新构建。'
    }
}
$runtimeRoot = [IO.Path]::GetFullPath((Join-Path $sourceRoot '.runtime')).TrimEnd('\') + '\'
foreach ($target in @($staging,$publish,$package,$appPayload,$dependencies)) {
    $resolved = [IO.Path]::GetFullPath($target)
    if (!$resolved.StartsWith($runtimeRoot,[StringComparison]::OrdinalIgnoreCase)) { throw "构建目标越出隔离运行目录：$resolved" }
    $ancestor = $resolved
    while ($ancestor) {
        if ((Test-Path -LiteralPath $ancestor) -and ((Get-Item -LiteralPath $ancestor -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "构建路径包含重解析点：$ancestor" }
        $parent = Split-Path $ancestor -Parent
        if ($parent -eq $ancestor) { break }; $ancestor = $parent
    }
}
if (Test-Path -LiteralPath $staging) { throw "构建暂存目录已存在：$staging" }
New-Item -ItemType Directory -Path $publish,$dependencies -Force | Out-Null
# Reuse the reviewed brand assets; UI builds must not rewrite the legacy reference directory.
& dotnet publish (Join-Path $sourceRoot 'ChuangJie.Launcher.App') -c Release -r win-x64 --self-contained true -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=false -p:EnableCompressionInSingleFile=true -p:DebugType=None -p:DebugSymbols=false -p:LauncherBuildNativeBackend=false -o $publish --nologo
if ($LASTEXITCODE) { throw '启动器发布失败；现有成品未改动' }
& (Join-Path $PSScriptRoot '构建原生后端.ps1') -QtRoot $QtRoot -ToolsRoot $ToolsRoot -VcVarsPath $VcVarsPath -CrtRoot $CrtRoot -OutputDirectory $publish -Configuration Release
if ($LASTEXITCODE) { throw '原生后端构建失败；现有成品未改动' }
Get-ChildItem -LiteralPath $publish -Force | Move-Item -Destination $appPayload
$webViewBootstrapper = Join-Path $staging 'MicrosoftEdgeWebView2Setup.exe'
if ($WebView2Bootstrapper) {
    Copy-Item -LiteralPath (Resolve-Path -LiteralPath $WebView2Bootstrapper).Path -Destination $webViewBootstrapper
} else {
    Invoke-WebRequest -UseBasicParsing -Uri 'https://go.microsoft.com/fwlink/p/?LinkId=2124703' -OutFile $webViewBootstrapper -TimeoutSec 120
}
if ((Get-Item -LiteralPath $webViewBootstrapper).Length -gt 10MB) { throw 'WebView2 安装引导程序超过允许大小；现有成品未改动' }
$bootstrapperSignature = Get-AuthenticodeSignature -LiteralPath $webViewBootstrapper
if ($bootstrapperSignature.Status -ne 'Valid' -or $bootstrapperSignature.SignerCertificate.Subject -notmatch 'Microsoft Corporation') { throw 'WebView2 安装引导程序缺少有效 Microsoft 数字签名；现有成品未改动' }
Copy-Item -LiteralPath $webViewBootstrapper -Destination (Join-Path $dependencies 'MicrosoftEdgeWebView2Setup.exe')
Copy-Item -LiteralPath (Join-Path $projectRoot '文档/使用说明.md') -Destination (Join-Path $appPayload '使用说明.txt')
$cloudflaredManifest = Get-Content -LiteralPath (Join-Path $appPayload 'share/cloudflared.json') -Raw | ConvertFrom-Json
$cloudflaredPayload = Join-Path $dependencies 'cloudflared.exe'
$localCloudflared = Join-Path $sourceRoot '.runtime/tools/cloudflared-2026.12.0.exe'
if (!$Cloudflared -and (Test-Path -LiteralPath $localCloudflared)) { $Cloudflared = $localCloudflared }
if ($Cloudflared) {
    Copy-Item -LiteralPath (Resolve-Path -LiteralPath $Cloudflared).Path -Destination $cloudflaredPayload
} else {
    Invoke-WebRequest -UseBasicParsing -Uri $cloudflaredManifest.url -OutFile $cloudflaredPayload -TimeoutSec 300
}
& (Join-Path $PSScriptRoot '检查安装内容.ps1') -Root $package
$entries = @(Get-ChildItem -LiteralPath $package -Recurse -File | ForEach-Object {
    [pscustomobject]@{Path=[IO.Path]::GetRelativePath($package,$_.FullName).Replace('\','/');Size=$_.Length;SHA256=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()}
})
$entries | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $staging '安装内容.json') -Encoding utf8
if ($StageOnly) { Write-Output "待安装目录：$package"; return }
if (!$IsccPath) {
    $candidates = @((Join-Path $sourceRoot '.runtime/tools/innosetup/ISCC.exe'), 'C:/Program Files (x86)/Inno Setup 6/ISCC.exe', 'C:/Program Files/Inno Setup 6/ISCC.exe')
    $IsccPath = $candidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
}
if (!$IsccPath -or !(Test-Path -LiteralPath $IsccPath)) { throw "未找到 Inno Setup 6 编译器；请使用 -IsccPath 指定。单文件发布目录：$package" }
$name = "创界ComfyUI启动器-$version-win-x64-安装程序"
& $IsccPath "/DAppVersion=$version" "/DPayloadDir=$package" "/O$staging" "/F$name" (Join-Path $PSScriptRoot '安装程序/启动器.iss')
if ($LASTEXITCODE) { throw '安装程序编译失败；现有成品未改动' }
$installer = Join-Path $staging "$name.exe"
if (!(Test-Path -LiteralPath $installer) -or (Get-Item -LiteralPath $installer).Length -lt 1MB) { throw '安装程序缺失或大小异常' }
# 验证构建只改变安装身份、快捷方式与关闭进程策略，使用相同载荷；保护用户正式安装。
& $IsccPath "/DAppVersion=$version" "/DPayloadDir=$package" '/DValidationBuild=1' "/O$staging" '/FValidationSetup' (Join-Path $PSScriptRoot '安装程序/启动器.iss')
if ($LASTEXITCODE) { throw '隔离安装程序编译失败；现有成品未改动' }
& (Join-Path $PSScriptRoot '验收安装程序.ps1') -Installer (Join-Path $staging 'ValidationSetup.exe') -Payload $package -Evidence (Join-Path $staging '安装验收')
$deliveries = Join-Path $projectRoot '成品'
New-Item -ItemType Directory -Path $deliveries -Force | Out-Null
$destination = Join-Path $deliveries "$name.exe"
$pending = "$destination.pending"
Copy-Item -LiteralPath $installer -Destination $pending
$hash = (Get-FileHash -LiteralPath $installer).Hash.ToLowerInvariant()
if ((Get-FileHash -LiteralPath $pending).Hash.ToLowerInvariant() -ne $hash) { throw '成品复制校验失败；旧包保留' }
Move-Item -LiteralPath $pending -Destination $destination -Force
Set-Content -LiteralPath (Join-Path $deliveries 'SHA256.txt') -Value "$hash  $name.exe" -Encoding utf8
[pscustomobject]@{Version=$version;Installer=[pscustomobject]@{Path="$name.exe";Size=(Get-Item -LiteralPath $destination).Length;SHA256=$hash};InstalledFiles=$entries} | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $deliveries '文件清单.json') -Encoding utf8
Copy-Item -LiteralPath (Join-Path $projectRoot '文档/使用说明.md') -Destination $deliveries
# 版本构建和隔离安装验收均通过后，保存当前源码与这一版成品；失败时保留旧快照和旧包。
& (Join-Path $PSScriptRoot '备份当前版本.ps1') -SourceRoot $sourceRoot -ProjectRoot $projectRoot -Version $version -Installer $destination
# 仅删除本启动器命名规则内的旧成品；备份、未知文件与私人文件不处理。
$superseded = Get-ChildItem -LiteralPath $deliveries -File | Where-Object { $_.Name -match '^创界ComfyUI启动器-\d+\.\d+\.\d+-win-x64(?:-安装程序\.exe|\.zip)$' -and $_.Name -ne "$name.exe" }
if ($MoveSupersededToDeletion) {
    $deletion = Get-Item -LiteralPath (Join-Path $projectRoot '删除') -ErrorAction Stop
    if (!$deletion.PSIsContainer -or ($deletion.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw '待删除目录必须是项目内的实体目录。' }
    foreach ($file in $superseded) {
        $target = Join-Path $deletion.FullName $file.Name
        Move-Item -LiteralPath $file.FullName -Destination $target -ErrorAction Stop
        Write-Output "已移入删除目录：$target"
    }
} else {
    $superseded | ForEach-Object { Remove-Item -LiteralPath $_.FullName }
}
Write-Output "安装内容：$($entries.Count) 文件；SHA256=$hash"
Write-Output "成品：$destination"
Write-Output "待安装目录：$package"
