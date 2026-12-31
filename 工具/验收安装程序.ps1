#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Installer,
    [Parameter(Mandatory = $true)][string]$Payload,
    [Parameter(Mandatory = $true)][string]$Evidence,
    [string]$Version,
    [string]$PortableZip,
    [string]$LegacyPayload,
    [string]$ExistingValidationInstall,
    [switch]$SkipPortable
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$Installer = (Resolve-Path -LiteralPath $Installer).Path
$Payload = (Resolve-Path -LiteralPath $Payload).Path
$sourceRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if (!$Version) {
    [xml]$props = Get-Content -LiteralPath (Join-Path $sourceRoot 'Directory.Build.props') -Raw
    $Version = [string]($props.Project.PropertyGroup | ForEach-Object { $_.Version } | Where-Object { $_ } | Select-Object -First 1)
}
$Evidence = [IO.Path]::GetFullPath($Evidence)
if (Test-Path -LiteralPath $Evidence) {
    throw "验收证据目录已存在，拒绝覆盖：$Evidence"
}
$installerInfo = Get-Item -LiteralPath $Installer
if ($installerInfo.VersionInfo.FileDescription.Trim() -ne 'ChuangJie Launcher VALIDATION') {
    throw '仅允许隔离验证安装器，禁止操作正式安装身份。'
}

$install = Join-Path $Evidence 'English Install Folder'
$evidencePrefix = $Evidence.TrimEnd('\') + '\'
$ancestor = $Evidence
while ($ancestor) {
    if ((Test-Path -LiteralPath $ancestor) -and ((Get-Item -LiteralPath $ancestor -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "隔离验收路径包含重解析点：$ancestor"
    }
    $parent = Split-Path -Parent $ancestor
    if ($parent -eq $ancestor) { break }
    $ancestor = $parent
}
$key = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{5F989C7F-5E0C-48B0-8318-9E1971F79A55}_is1'
$shortcuts = @(
    (Join-Path ([Environment]::GetFolderPath('Programs')) 'ChuangJie Launcher Validation.lnk'),
    (Join-Path ([Environment]::GetFolderPath('DesktopDirectory')) 'ChuangJie Launcher Validation.lnk')
)
$records = [ordered]@{
    InstallerSHA256 = (Get-FileHash -LiteralPath $Installer -Algorithm SHA256).Hash.ToLowerInvariant()
    Version = $Version
    InstallDirectory = $install
}
$existingValidationRestore = $null
if (Test-Path -LiteralPath $key) {
    $existingKey = Get-ItemProperty -LiteralPath $key
    $existingInstall = [string]$existingKey.InstallLocation
    if (!$ExistingValidationInstall -or
        [IO.Path]::GetFullPath($ExistingValidationInstall).TrimEnd('\') -ne
        [IO.Path]::GetFullPath($existingInstall).TrimEnd('\')) {
        throw "已有 Validation 安装注册，拒绝覆盖：$existingInstall"
    }
    # 联合构建期间 update_qa 使用的隔离安装：只读记录信息，不修改其注册、快捷方式或文件。
    $existingUninstaller = Join-Path $existingInstall 'app/unins000.exe'
    if (!(Test-Path -LiteralPath $existingUninstaller -PathType Leaf)) {
        throw "已有 Validation 安装缺少卸载器：$existingUninstaller"
    }
    New-Item -ItemType Directory -Path $Evidence -Force | Out-Null
    $records.ExistingValidationPreserved = $existingInstall
    $existingValidationRestore = $true
}
foreach ($shortcut in $shortcuts) {
    if ((Test-Path -LiteralPath $shortcut) -and !$existingValidationRestore) {
        throw "已有测试快捷方式，拒绝覆盖：$shortcut"
    }
}
if (Test-Path -LiteralPath $install) { throw '验收安装目录已存在，拒绝覆盖。' }

New-Item -ItemType Directory -Path $Evidence -Force | Out-Null
$tempRoot = Join-Path $Evidence 'Temp'
New-Item -ItemType Directory -Path $tempRoot -Force | Out-Null
$oldTemp = $env:TEMP
$oldTmp = $env:TMP
$env:TEMP = $tempRoot
$env:TMP = $tempRoot

function Run-Hidden {
    param(
        [Parameter(Mandatory = $true)][string]$Exe,
        [Parameter(Mandatory = $true)][string[]]$Arguments,
        [int]$TimeoutMilliseconds = 180000
    )

    $process = Start-Process -FilePath $Exe -ArgumentList $Arguments -WorkingDirectory $env:TEMP -WindowStyle Hidden -PassThru
    if (!$process.WaitForExit($TimeoutMilliseconds)) {
        $process.Kill()
        throw "验收进程超时：$Exe"
    }
    if ($process.ExitCode -ne 0) {
        throw "验收进程失败：$Exe，退出码 $($process.ExitCode)"
    }
}

function Install-Test {
    param([string]$LogName)
    Run-Hidden $Installer @(
        '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/TASKS="desktopicon"',
        ('/DIR="' + $install + '"'),
        ('/LOG="' + (Join-Path $Evidence $LogName) + '"')
    )
}

function Assert-InstalledPayload {
    param([string]$Phase)

    $files = @(Get-ChildItem -LiteralPath $install -Recurse -File | ForEach-Object {
        [IO.Path]::GetRelativePath($install, $_.FullName).Replace('\', '/')
    })
    $payloadFiles = @(Get-ChildItem -LiteralPath $Payload -Recurse -File | ForEach-Object {
        [IO.Path]::GetRelativePath($Payload, $_.FullName).Replace('\', '/')
    })
    $expected = @($payloadFiles | Sort-Object) + @('app/unins000.exe', 'app/unins000.dat')
    $actualProgram = @($files | Where-Object { $_ -like 'app/*' } | Sort-Object)
    if (@(Compare-Object ($expected | Sort-Object) $actualProgram).Count) {
        $diff = @(Compare-Object ($expected | Sort-Object) $actualProgram | ForEach-Object { "$($_.SideIndicator)$($_.InputObject)" }) -join ', '
        throw "${Phase}：app 程序文件集合不符：$diff"
    }
    foreach ($relative in $payloadFiles) {
        $installed = Join-Path $install $relative
        if (!(Test-Path -LiteralPath $installed -PathType Leaf)) { throw "${Phase}：缺少文件 $relative" }
        if ((Get-FileHash -LiteralPath $installed -Algorithm SHA256).Hash -ne
            (Get-FileHash -LiteralPath (Join-Path $Payload $relative) -Algorithm SHA256).Hash) {
            throw "${Phase}：文件哈希不匹配 $relative"
        }
    }
    $entry = Join-Path $install 'app/创界ComfyUI启动器.exe'
    $exeFiles = @(Get-ChildItem -LiteralPath (Join-Path $install 'app') -Recurse -File -Filter '*.exe' |
        Where-Object { $_.Name -notin @('ChuangJie.Launcher.ExtensionHost.exe', 'ChuangJie.Launcher.ShareProtector.exe', 'cloudflared.exe', 'MicrosoftEdgeWebView2Setup.exe', 'MicrosoftEdgeWebView2RuntimeInstallerX64.exe', 'unins000.exe', 'createdump.exe') })
    if ($exeFiles.Count -ne 1 -or $exeFiles[0].FullName -ne $entry) {
        throw "${Phase}：安装后出现多份宿主入口：$($exeFiles.FullName -join ', ')"
    }
    $records["${Phase}Files"] = $actualProgram.Count
}

function Assert-Shortcuts {
    $shell = New-Object -ComObject WScript.Shell
    $expectedTarget = Join-Path $install 'app/创界ComfyUI启动器.exe'
    $expectedWorkDir = Join-Path $install 'app'
    foreach ($shortcut in $shortcuts) {
        if (!(Test-Path -LiteralPath $shortcut)) { throw "缺少快捷方式：$shortcut" }
        $link = $shell.CreateShortcut($shortcut)
        if ($link.TargetPath -ne $expectedTarget -or $link.WorkingDirectory -ne $expectedWorkDir) {
            throw "快捷方式指向异常：$shortcut -> $($link.TargetPath)"
        }
    }
}

function Assert-ColdStart {
    param([string]$DataRoot, [string]$Phase, [string]$Root = $install)

    $entry = Join-Path $Root 'app/创界ComfyUI启动器.exe'
    # 清洁 PATH：仅保留系统目录，验证随包 Qt/CRT/.NET 与资源不依赖开发环境。
    $oldPath = $env:PATH
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    try {
        $process = Start-Process -FilePath $entry -ArgumentList @('--skip-launcher-update-once', '--data-root', ('"' + $DataRoot + '"')) -WorkingDirectory (Join-Path $Root 'app') -PassThru
        if ($process.WaitForExit(12000)) {
            throw "${Phase}：启动器冷启动提前退出，退出码 $($process.ExitCode)"
        }
        $process.Refresh()
        if (!$process.MainWindowHandle) { throw "${Phase}：启动器未创建主窗口" }
        $null = $process.CloseMainWindow()
        if (!$process.WaitForExit(15000)) { throw "${Phase}：启动器未能正常退出" }
        if ($process.ExitCode) { throw "${Phase}：退出码 $($process.ExitCode)" }
    }
    finally {
        if ((Test-Path Variable:process) -and $process -and !$process.HasExited) { $process.Kill($true) }
        $env:PATH = $oldPath
    }
    $state = Join-Path $DataRoot 'state'
    if (!(Test-Path -LiteralPath $state -PathType Container)) {
        throw "${Phase}：启动器未在隔离数据根创建 state 目录"
    }
    $records["${Phase}ColdStart"] = $true
}

function Write-Fixtures {
    $validPng = [Convert]::FromBase64String('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAAAAAA6fptVAAAACklEQVR4nGNgAAAAAgABSK+kcQAAAABJRU5ErkJggg==')
    New-Item -ItemType Directory -Path (Join-Path $install 'data'), (Join-Path $install 'extensions'), (Join-Path $install 'materials/image_library'), (Join-Path $install 'materials/output_images'), (Join-Path $install 'mods/loras') -Force | Out-Null
    Set-Content -LiteralPath (Join-Path $install 'data/保留测试.txt') -Value '用户数据保留' -Encoding utf8
    Set-Content -LiteralPath (Join-Path $install 'data/settings.json') -Value '{"SchemaVersion":1,"Theme":"Light","Profiles":[],"LegacyField":"现有配置"}' -Encoding utf8
    Set-Content -LiteralPath (Join-Path $install 'extensions/保留测试.txt') -Value '用户扩展保留' -Encoding utf8
    [IO.File]::WriteAllBytes((Join-Path $install 'materials/output_images/卸载保留测试.png'), $validPng)
    [IO.File]::WriteAllBytes((Join-Path $install 'materials/image_library/保留素材.png'), $validPng)
    Set-Content -LiteralPath (Join-Path $install 'mods/loras/keep.safetensors') -Value 'keep model' -Encoding utf8
    $fixtures = @(
        'data/保留测试.txt', 'data/settings.json', 'extensions/保留测试.txt',
        'materials/output_images/卸载保留测试.png', 'materials/image_library/保留素材.png',
        'mods/loras/keep.safetensors'
    )
    $hashes = [ordered]@{}
    foreach ($relative in $fixtures) {
        $hashes[$relative] = (Get-FileHash -LiteralPath (Join-Path $install $relative) -Algorithm SHA256).Hash
    }
    return $hashes
}

function Assert-Fixtures {
    param([hashtable]$Hashes, [string]$Phase)
    foreach ($relative in $Hashes.Keys) {
        $path = Join-Path $install $relative
        if (!(Test-Path -LiteralPath $path -PathType Leaf)) { throw "${Phase}：用户数据缺失 $relative" }
        if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $Hashes[$relative]) {
            throw "${Phase}：用户数据内容变化 $relative"
        }
    }
}

$fixtures = $null
$uninstallAttempted = $false
try {
    Install-Test '首次安装.log'
    foreach ($relative in @('materials', 'materials/image_library', 'materials/output_images', 'mods', 'tools', 'data', 'extensions')) {
        if (!(Test-Path -LiteralPath (Join-Path $install $relative) -PathType Container)) {
            throw "安装根目录缺少 $relative"
        }
    }
    if (!(Test-Path -LiteralPath $key)) { throw '未创建当前用户卸载注册' }
    $registry = Get-ItemProperty -LiteralPath $key
    if ($registry.DisplayVersion -ne $Version) { throw "卸载注册版本异常：$($registry.DisplayVersion)" }
    $records.RegistryVersion = $registry.DisplayVersion
    Assert-InstalledPayload '首次安装'
    Assert-Shortcuts
    $records.ShortcutsVerified = $true
    Assert-ColdStart (Join-Path $install 'data') '首次安装'
    $fixtures = Write-Fixtures

    # 覆盖安装同版本验证，不改变用户数据。
    Install-Test '同版本覆盖安装.log'
    Assert-InstalledPayload '同版本覆盖安装'
    Assert-Fixtures $fixtures '同版本覆盖安装'
    $records.UpgradePreservesData = $true

    if ($LegacyPayload) {
        $oldApp = (Resolve-Path -LiteralPath (Join-Path $LegacyPayload 'app')).Path
        $oldEntry = Get-Item -LiteralPath (Join-Path $oldApp '创界ComfyUI启动器.exe')
        if ([version]$oldEntry.VersionInfo.FileVersion -ge [version]$Version) { throw '请提供较早版本的解包程序文件。' }
        if (Get-ChildItem -LiteralPath $oldApp -Recurse -Force -Attributes ReparsePoint) { throw '旧版程序目录包含重解析点。' }
        if (Get-ChildItem -LiteralPath $oldApp -Filter 'unins*' -File) { throw '请使用解包后的旧版载荷。' }
        Run-Hidden (Join-Path $install 'app/unins000.exe') @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART')
        for ($i = 0; $i -lt 40 -and (Test-Path -LiteralPath (Join-Path $install 'app')); $i++) { Start-Sleep -Milliseconds 250 }
        if ((Test-Path -LiteralPath (Join-Path $install 'app')) -or (Test-Path -LiteralPath $key)) { throw '原程序未完全卸载。' }
        Assert-Fixtures $fixtures '旧载荷部署前'
        Copy-Item -LiteralPath $oldApp -Destination (Join-Path $install 'app') -Recurse
        $records.LegacyVersion = $oldEntry.VersionInfo.FileVersion
        $records.LegacyExeSHA256 = (Get-FileHash -LiteralPath $oldEntry.FullName).Hash
        Install-Test '旧版载荷覆盖升级.log'
        Assert-InstalledPayload '旧版载荷覆盖升级'
        Assert-Shortcuts
        Assert-ColdStart (Join-Path $install 'data') '旧版载荷覆盖升级'
        Assert-Fixtures $fixtures '旧版载荷覆盖升级'
        $records.LegacyPayloadUpgrade = $true
    }

    # 构造旧版中文目录布局：程序/数据/扩展/素材库，验证迁移与新数据根兼容。
    $legacyApp = Join-Path $install '程序'
    $legacyData = Join-Path $install '数据'
    $legacyExtensions = Join-Path $install '扩展'
    $legacyLibrary = Join-Path $install '素材库'
    foreach ($target in @($legacyApp, $legacyData, $legacyExtensions, $legacyLibrary)) {
        if (![IO.Path]::GetFullPath($target).StartsWith($evidencePrefix, [StringComparison]::OrdinalIgnoreCase)) {
            throw "旧布局夹具路径越界：$target"
        }
    }
    # 先卸载程序文件，仅保留用户数据夹具，再构造旧中文目录，模拟 0.9.2 安装形态。
    Run-Hidden (Join-Path $install 'app/unins000.exe') @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', ('/LOG="' + (Join-Path $Evidence '构造旧布局卸载.log') + '"'))
    $uninstallAttempted = $true
    for ($i = 0; $i -lt 40 -and (Test-Path -LiteralPath (Join-Path $install 'app/unins000.exe')); $i++) { Start-Sleep -Milliseconds 250 }
    Assert-Fixtures $fixtures '构造旧布局前卸载'
    if ((Test-Path -LiteralPath (Join-Path $install 'app')) -or (Test-Path -LiteralPath $key)) {
        throw '构造旧布局前卸载未清理程序目录或注册'
    }
    Move-Item -LiteralPath (Join-Path $install 'data') -Destination $legacyData
    Move-Item -LiteralPath (Join-Path $install 'extensions') -Destination $legacyExtensions
    Move-Item -LiteralPath (Join-Path $install 'materials/image_library') -Destination $legacyLibrary
    # 保留 materials/output_images 与 mods/loras 用户夹具，验证迁移和覆盖不会破坏它们。
    # 卸载已删除 app；建立旧 程序 目录，验证旧目录改名逻辑。
    New-Item -ItemType Directory -Path $legacyApp -Force | Out-Null
    Copy-Item -Path (Join-Path $Payload 'app/*') -Destination $legacyApp -Recurse -Force

    Install-Test '旧中文目录升级.log'
    foreach ($legacy in @('程序', '数据', '扩展', '素材库')) {
        if (Test-Path -LiteralPath (Join-Path $install $legacy)) { throw "旧目录未迁移：$legacy" }
    }
    foreach ($relative in @('data/保留测试.txt', 'data/settings.json', 'extensions/保留测试.txt',
            'materials/image_library/保留素材.png', 'materials/output_images', 'mods')) {
        if (!(Test-Path -LiteralPath (Join-Path $install $relative))) { throw "旧布局升级后缺少：$relative" }
    }
    $migratedHashes = [ordered]@{
        'data/保留测试.txt' = $fixtures['data/保留测试.txt']
        'data/settings.json' = $fixtures['data/settings.json']
        'extensions/保留测试.txt' = $fixtures['extensions/保留测试.txt']
        'materials/image_library/保留素材.png' = $fixtures['materials/image_library/保留素材.png']
    }
    Assert-Fixtures $migratedHashes '旧中文目录升级'
    if ((Get-Content -LiteralPath (Join-Path $install 'mods/loras/keep.safetensors') -Raw).Trim() -ne 'keep model') {
        throw '旧布局升级破坏 mods 共享模型'
    }
    Assert-InstalledPayload '旧中文目录升级'
    Assert-ColdStart (Join-Path $install 'data') '旧中文目录升级'
    $records.LegacyDirectoriesMigrated = $true
    $records.LegacyDataRootReadable = $true
    $uninstallAttempted = $false

    # 便携 ZIP：解压到隔离目录，验证目录结构与冷启动。
    if ($PortableZip -and !$SkipPortable) {
        $portableZipPath = (Resolve-Path -LiteralPath $PortableZip).Path
        $portableDir = Join-Path $Evidence 'Portable Extract'
        Expand-Archive -LiteralPath $portableZipPath -DestinationPath $portableDir -Force
        $portableEntry = Join-Path $portableDir 'app/创界ComfyUI启动器.exe'
        if (!(Test-Path -LiteralPath $portableEntry -PathType Leaf)) { throw '便携 ZIP 缺少 app/创界ComfyUI启动器.exe' }
        $portableExeCount = @(Get-ChildItem -LiteralPath (Join-Path $portableDir 'app') -File -Filter '*.exe').Count
        if ($portableExeCount -ne 1) { throw '便携 ZIP app 根目录存在多个 EXE' }
        Assert-ColdStart (Join-Path $portableDir 'data') 'Portable' $portableDir
    }
}
finally {
    $uninstall = Join-Path $install 'app/unins000.exe'
    if (Test-Path -LiteralPath $uninstall) {
        try {
            Run-Hidden $uninstall @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', ('/LOG="' + (Join-Path $Evidence '卸载.log') + '"'))
            $uninstallAttempted = $true
        }
        catch {
            $records.UninstallError = $_.Exception.Message
        }
    }
    $env:TEMP = $oldTemp
    $env:TMP = $oldTmp
    # 已有 update_qa 隔离安装未改动，无需恢复。
}

if (!$uninstallAttempted) { throw '未执行卸载验收。' }
for ($i = 0; $i -lt 40 -and (Test-Path -LiteralPath (Join-Path $install 'app/unins000.exe')); $i++) {
    Start-Sleep -Milliseconds 250
}
if (Test-Path -LiteralPath (Join-Path $install 'app/unins000.exe')) {
    throw '卸载未移除卸载器'
}
$remainingFiles = @(Get-ChildItem -LiteralPath (Join-Path $install 'app') -Recurse -File -Force -ErrorAction SilentlyContinue)
if ($remainingFiles.Count) {
    throw "卸载后 app 目录残留文件：$($remainingFiles.FullName -join ', ')"
}
if (!$existingValidationRestore -and (Test-Path -LiteralPath $key)) {
    throw '卸载未清除当前用户卸载注册'
}
foreach ($shortcut in $shortcuts) {
    if ((Test-Path -LiteralPath $shortcut) -and !$existingValidationRestore) {
        throw "卸载未清除测试快捷方式：$shortcut"
    }
}
if (!$fixtures) { throw '验收夹具未建立' }
$uninstallHashes = [ordered]@{
    'data/保留测试.txt' = $fixtures['data/保留测试.txt']
    'data/settings.json' = $fixtures['data/settings.json']
    'extensions/保留测试.txt' = $fixtures['extensions/保留测试.txt']
    'materials/image_library/保留素材.png' = $fixtures['materials/image_library/保留素材.png']
}
Assert-Fixtures $uninstallHashes '卸载'
if ((Get-Content -LiteralPath (Join-Path $install 'mods/loras/keep.safetensors') -Raw).Trim() -ne 'keep model') {
    throw '卸载破坏 mods 共享模型'
}
$records.UninstallPreservesData = $true
$records.UninstallPreservesMaterials = $true
$records.UninstallPreservesMods = $true
$records.Passed = $true
$records | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $Evidence '安装验收.json') -Encoding utf8
Write-Output "安装/同版本覆盖/旧目录迁移/冷启动/便携/逐文件哈希/卸载保留数据验收通过。"
