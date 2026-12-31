param(
    [Parameter(Mandatory)][string]$SourceRoot,
    [Parameter(Mandatory)][string]$ProjectRoot,
    [Parameter(Mandatory)][string]$Version,
    [Parameter(Mandatory)][string]$Installer
)

$ErrorActionPreference = 'Stop'
$sourceRootPath = (Resolve-Path -LiteralPath $SourceRoot).Path
$projectRootPath = (Resolve-Path -LiteralPath $ProjectRoot).Path
$installerPath = (Resolve-Path -LiteralPath $Installer).Path
$currentPackage = [IO.Path]::GetFileName($installerPath) -eq "ChuangJie-ComfyUI-Launcher-$Version-win-x64-Setup.exe"
$expectedName = if ($currentPackage) {
    "ChuangJie-ComfyUI-Launcher-$Version-win-x64-Setup.exe"
} else {
    "创界ComfyUI启动器-$Version-win-x64-安装程序.exe"
}
if ([IO.Path]::GetFileName($installerPath) -ne $expectedName) { throw "安装器名称与版本不匹配：$installerPath" }

$projectVersion = ([xml](Get-Content -Raw -LiteralPath (Join-Path $sourceRootPath 'Directory.Build.props'))).Project.PropertyGroup.Version
if ($projectVersion -ne $Version) { throw "源码版本 $projectVersion 与待备份版本 $Version 不匹配" }

$deliveryRoot = if ($currentPackage) { Split-Path $installerPath -Parent } else { Join-Path $projectRootPath '成品' }
$manifestPath = Join-Path $deliveryRoot '文件清单.json'
$checksumPath = Join-Path $deliveryRoot 'SHA256.txt'
$guidePath = Join-Path $deliveryRoot '使用说明.md'
foreach ($required in @($manifestPath, $checksumPath, $guidePath)) {
    if (!(Test-Path -LiteralPath $required -PathType Leaf)) { throw "成品配套文件缺失：$required" }
}
$manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
$setup = if ($currentPackage) { $manifest.Setup } else { $manifest.Installer }
if ($manifest.Version -ne $Version -or $setup.Path -ne $expectedName) { throw '成品清单与待备份版本不匹配' }
$installerHash = (Get-FileHash -LiteralPath $installerPath -Algorithm SHA256).Hash.ToLowerInvariant()
$installerSize = (Get-Item -LiteralPath $installerPath).Length
if ($setup.Size -ne $installerSize -or $setup.SHA256 -ne $installerHash) { throw '成品清单中的安装器大小或 SHA-256 不匹配' }
$checksumText = Get-Content -LiteralPath $checksumPath -Raw
if ($checksumText -notmatch [regex]::Escape("$installerHash  $expectedName")) { throw 'SHA256.txt 与待备份安装器不匹配' }

$deliveryFiles = @($installerPath, $manifestPath, $checksumPath, $guidePath)
if ($currentPackage) {
    $archiveNames = @("ChuangJie-ComfyUI-Launcher-$Version-win-x64-Portable.zip", "ChuangJie-ComfyUI-Launcher-$Version-Source.zip")
    $packages = @($manifest.Portable, $manifest.SourceArchive)
    for ($index = 0; $index -lt $packages.Count; $index++) {
        $package = $packages[$index]
        if ($package.Path -ne $archiveNames[$index]) { throw '归档文件名与版本不匹配' }
        $artifact = Join-Path $deliveryRoot $package.Path
        $hash = (Get-FileHash -LiteralPath $artifact -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($hash -ne $package.SHA256 -or (Get-Item -LiteralPath $artifact).Length -ne $package.Size -or
            $checksumText -notmatch [regex]::Escape("$hash  $($package.Path)")) {
            throw "成品与清单内容不符：$artifact"
        }
        $deliveryFiles += $artifact
    }
    $deliveryFiles += (Join-Path $deliveryRoot '发布说明.md'), (Join-Path $deliveryRoot '安装内容.json')
}
$repositoryRoot = Split-Path $projectRootPath -Parent
$backupRoot = Join-Path $repositoryRoot '全部备份/创界启动器备份'
New-Item -ItemType Directory -Path $backupRoot -Force | Out-Null
$stamp = [DateTimeOffset]::UtcNow.ToOffset([TimeSpan]::FromHours(8)).ToString('yyyy-MM-dd_HH-mm-ss')
$finalPath = Join-Path $backupRoot "${stamp}_北京时间"
if (Test-Path -LiteralPath $finalPath) { throw "备份目标已存在，拒绝覆盖：$finalPath" }
$stagingPath = Join-Path $backupRoot ".pending-$stamp-$([guid]::NewGuid().ToString('N'))"
$sourceBackup = Join-Path $stagingPath '源码'
$deliveryBackup = Join-Path $stagingPath '成品'
New-Item -ItemType Directory -Path $sourceBackup,$deliveryBackup -Force | Out-Null

try {
    $excludedPath = '(?:^|[\\/])(?:\.git|\.runtime|bin|obj|\.vs|TestResults|node_modules|__pycache__|\.pytest_cache)(?:[\\/]|$)'
    if ($currentPackage) {
        # 还原已校验的源码 ZIP，以生成成品时的 Git 提交为准。
        $archive = Join-Path $deliveryRoot $manifest.SourceArchive.Path
        $unpack = Join-Path $stagingPath 'archive'
        [IO.Compression.ZipFile]::ExtractToDirectory($archive, $unpack)
        $tree = Join-Path $unpack "ChuangJie-ComfyUI-Launcher-$Version-Source"
        foreach ($item in Get-ChildItem -LiteralPath $tree -Force) {
            Move-Item -LiteralPath $item.FullName -Destination $sourceBackup
        }
        [IO.Directory]::Delete($tree)
        [IO.Directory]::Delete($unpack)
    } else {
        foreach ($file in Get-ChildItem -LiteralPath $sourceRootPath -Recurse -Force -File) {
            $relative = [IO.Path]::GetRelativePath($sourceRootPath, $file.FullName)
            if ($relative -match $excludedPath) { continue }
            $target = Join-Path $sourceBackup $relative
            New-Item -ItemType Directory -Path (Split-Path $target -Parent) -Force | Out-Null
            Copy-Item -LiteralPath $file.FullName -Destination $target
        }
    }

    foreach ($file in $deliveryFiles) {
        $target = Join-Path $deliveryBackup (Split-Path -Leaf $file)
        Copy-Item -LiteralPath $file -Destination $target
        if ((Get-FileHash -LiteralPath $file).Hash -ne (Get-FileHash -LiteralPath $target).Hash) {
            throw "成品备份内容不符：$file"
        }
    }

    $files = @(
        Get-ChildItem -LiteralPath $sourceBackup,$deliveryBackup -Recurse -Force -File | ForEach-Object {
            $relative = [IO.Path]::GetRelativePath($stagingPath, $_.FullName).Replace('/', '\')
            [pscustomobject]@{
                Path = $relative
                Size = $_.Length
                SHA256 = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
            }
        }
    )
    if (!$files.Count) { throw '备份中没有文件' }
    $files | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $stagingPath '备份校验.json') -Encoding utf8

    $recorded = @(Get-Content -LiteralPath (Join-Path $stagingPath '备份校验.json') -Raw | ConvertFrom-Json)
    foreach ($entry in $recorded) {
        $path = Join-Path $stagingPath $entry.Path
        if (!(Test-Path -LiteralPath $path -PathType Leaf)) { throw "备份文件缺失：$($entry.Path)" }
        $actual = Get-Item -LiteralPath $path
        $actualHash = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($actual.Length -ne $entry.Size -or $actualHash -ne $entry.SHA256) { throw "备份校验失败：$($entry.Path)" }
    }
    if (!(Test-Path -LiteralPath (Join-Path $sourceBackup '工具/备份当前版本.ps1'))) { throw '备份中缺少自动备份脚本' }
    if (@(Get-ChildItem -LiteralPath $sourceBackup -Recurse -Force | Where-Object { [IO.Path]::GetRelativePath($sourceBackup, $_.FullName) -match $excludedPath }).Count) { throw '备份意外包含运行环境或构建输出' }
    Move-Item -LiteralPath $stagingPath -Destination $finalPath
    Write-Output "版本 $Version 备份：$finalPath；$($files.Count) 个文件已逐项校验大小和 SHA-256。"
}
catch {
    throw "版本备份失败；未清理旧成品。中间目录保留供检查：$stagingPath。$($_.Exception.Message)"
}
