param([Parameter(Mandatory)][string]$Installer, [Parameter(Mandatory)][string]$Payload, [Parameter(Mandatory)][string]$Evidence)
$ErrorActionPreference = 'Stop'
$Installer = (Resolve-Path -LiteralPath $Installer).Path
$Payload = (Resolve-Path -LiteralPath $Payload).Path
if ((Get-Item -LiteralPath $Installer).VersionInfo.FileDescription.Trim() -ne 'ChuangJie Launcher VALIDATION') { throw '仅允许隔离验证安装器，禁止操作正式安装身份' }
$Evidence = [IO.Path]::GetFullPath($Evidence)
$install = Join-Path $Evidence 'English Install Folder'
$evidencePrefix = $Evidence.TrimEnd('\') + '\'
foreach ($relative in @('','app','data','extensions','程序','数据','扩展','data/logs','data/日志')) {
    $target = [IO.Path]::GetFullPath((Join-Path $install $relative))
    if (!$target.StartsWith($evidencePrefix,[StringComparison]::OrdinalIgnoreCase)) { throw "隔离验收目标越界：$target" }
}
$ancestor = $Evidence
while ($ancestor) {
    if ((Test-Path -LiteralPath $ancestor) -and ((Get-Item -LiteralPath $ancestor -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "隔离验收路径包含重解析点：$ancestor" }
    $parent = Split-Path $ancestor -Parent
    if ($parent -eq $ancestor) { break }; $ancestor = $parent
}
$key = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{5F989C7F-5E0C-48B0-8318-9E1971F79A55}_is1'
$shortcuts = @((Join-Path ([Environment]::GetFolderPath('Programs')) 'ChuangJie Launcher Validation.lnk'), (Join-Path ([Environment]::GetFolderPath('DesktopDirectory')) 'ChuangJie Launcher Validation.lnk'))
if (Test-Path -LiteralPath $key) { throw '已有正式安装注册，拒绝覆盖；请在无此安装的隔离账户验收' }
foreach ($shortcut in $shortcuts) { if (Test-Path -LiteralPath $shortcut) { throw "已有快捷方式，拒绝覆盖：$shortcut" } }
if (Test-Path -LiteralPath $install) { throw '验收目录已存在，拒绝覆盖' }
New-Item -ItemType Directory -Path $Evidence -Force | Out-Null
$tempRoot = Join-Path $Evidence 'Temp'
New-Item -ItemType Directory -Path $tempRoot -Force | Out-Null
$env:TEMP = $tempRoot
$env:TMP = $tempRoot
$records = [ordered]@{InstallerSHA256=(Get-FileHash -LiteralPath $Installer).Hash; InstallDirectory=$install}
function Run-Hidden([string]$Exe, [string[]]$Arguments) {
    $p = Start-Process -FilePath $Exe -ArgumentList $Arguments -WorkingDirectory $env:TEMP -WindowStyle Hidden -PassThru
    if (!$p.WaitForExit(120000)) { $p.Kill(); throw "验收进程超时：$Exe" }
    if ($p.ExitCode -ne 0) { throw "验收进程失败：$Exe，退出码 $($p.ExitCode)" }
}
function Install-Test([string]$LogName) {
    Run-Hidden $Installer @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART','/TASKS="desktopicon"',('/DIR="'+$install+'"'),('/LOG="'+(Join-Path $Evidence $LogName)+'"'))
}
try {
    Install-Test '安装.log'
    foreach ($relative in @('materials','materials/image_library','materials/output_images')) {
        if (!(Test-Path -LiteralPath (Join-Path $install $relative) -PathType Container)) { throw "安装根目录缺少 $relative" }
    }
    if (!(Test-Path -LiteralPath (Join-Path $install 'mods') -PathType Container)) { throw '安装根目录缺少 mods 共享模型目录' }
    if (!(Test-Path -LiteralPath $key)) { throw '未创建当前用户卸载注册' }
    $records.RegistryVersion = (Get-ItemProperty -LiteralPath $key).DisplayVersion
    $files = @(Get-ChildItem -LiteralPath $install -Recurse -File | ForEach-Object { [IO.Path]::GetRelativePath($install,$_.FullName).Replace('\','/') })
    $payloadFiles = @(Get-ChildItem -LiteralPath $Payload -Recurse -File | ForEach-Object { [IO.Path]::GetRelativePath($Payload, $_.FullName).Replace('\','/') })
    $expected = @($payloadFiles | Sort-Object) + @('app/unins000.exe','app/unins000.dat')
    if (@(Compare-Object $expected @($files | Sort-Object)).Count) { throw "安装出现额外或缺失文件：$($files -join ', ')" }
    foreach ($relative in $payloadFiles) {
        if ((Get-FileHash -LiteralPath (Join-Path $install $relative)).Hash -ne (Get-FileHash -LiteralPath (Join-Path $Payload $relative)).Hash) { throw "安装哈希不匹配：$relative" }
    }
    $records.InstalledFiles = $files
    $records.TempRoot = $tempRoot
    $shell = New-Object -ComObject WScript.Shell
    foreach ($shortcut in $shortcuts) {
        if (!(Test-Path -LiteralPath $shortcut)) { throw "缺少快捷方式：$shortcut" }
        $link = $shell.CreateShortcut($shortcut)
        if ($link.TargetPath -ne (Join-Path $install 'app/创界ComfyUI启动器.exe') -or $link.WorkingDirectory -ne (Join-Path $install 'app')) { throw "快捷方式指向异常：$shortcut" }
    }
    $records.ShortcutsVerified = $true
    New-Item -ItemType Directory -Path (Join-Path $install 'data'),(Join-Path $install 'extensions') -Force | Out-Null
    Set-Content -LiteralPath (Join-Path $install 'data/保留测试.txt') -Value '用户数据保留' -Encoding utf8
    Set-Content -LiteralPath (Join-Path $install 'extensions/保留测试.txt') -Value '用户扩展保留' -Encoding utf8
    $outputFixture = Join-Path $install 'materials/output_images/卸载保留测试.png'
    $validPng = [Convert]::FromBase64String('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAAAAAA6fptVAAAACklEQVR4nGNgAAAAAgABSK+kcQAAAABJRU5ErkJggg==')
    [IO.File]::WriteAllBytes($outputFixture,$validPng)
    $outputFixtureHash = (Get-FileHash -LiteralPath $outputFixture -Algorithm SHA256).Hash
    New-Item -ItemType Directory -Path (Join-Path $install 'mods/loras') -Force | Out-Null
    Set-Content -LiteralPath (Join-Path $install 'mods/loras/keep.safetensors') -Value 'keep model' -Encoding utf8
    Set-Content -LiteralPath (Join-Path $install 'data/settings.json') -Value '{}' -Encoding utf8
    $dataHash = (Get-FileHash -LiteralPath (Join-Path $install 'data/settings.json')).Hash
    Run-Hidden (Join-Path $install 'app/创界ComfyUI启动器.exe') @('--render-check',('"'+(Join-Path $Evidence '离屏页面')+'"'),'--data-root',('"'+(Join-Path $install 'data')+'"'),'--render-width','1040','--render-height','680')
    $pages = @(Get-Content -LiteralPath (Join-Path $Evidence '离屏页面/ui-check.json') -Raw | ConvertFrom-Json)
    if (Test-Path -LiteralPath (Join-Path $Evidence '离屏页面/react-host-check.json')) {
        $react = Get-Content -LiteralPath (Join-Path $Evidence '离屏页面/react-host-check.json') -Raw | ConvertFrom-Json
        $themeNames = @($pages.theme | Sort-Object -Unique) -join ','
        if (!$react.success -or $pages.Count -ne 80 -or @($pages.route | Sort-Object -Unique).Count -ne 20 -or $themeNames -ne 'aurora,gold,light,nebula') { throw '安装后 React 20页×4主题验收不完整' }
    } elseif ($pages.Count -ne 14) { throw '安装后页面数量异常' }
    $records.RenderedPages = $pages.Count
    New-Item -ItemType Directory -Path (Join-Path $install 'data/logs') -Force | Out-Null
    Set-Content -LiteralPath (Join-Path $install 'data/logs/keep.log') -Value 'keep logs' -Encoding utf8
    Move-Item -LiteralPath (Join-Path $install 'data/logs') -Destination (Join-Path $install 'data/日志')
    # WebView2 的浏览器子进程在宿主退出后异步释放用户数据锁。
    for ($attempt=0; $attempt -lt 40; $attempt++) {
        try { [IO.Directory]::Move((Join-Path $install 'data'),(Join-Path $install '数据')); break }
        catch [IO.IOException] { if ($attempt -eq 39) { throw }; Start-Sleep -Milliseconds 250 }
    }
    Move-Item -LiteralPath (Join-Path $install 'extensions') -Destination (Join-Path $install '扩展')
    Move-Item -LiteralPath (Join-Path $install 'app') -Destination (Join-Path $install '程序')
    $emptyImageLibrary = Join-Path $install 'materials/image_library'
    $newInstallState = @(Get-ChildItem -LiteralPath $emptyImageLibrary -Force)
    $unexpectedState = @($newInstallState | Where-Object { $_.Name -notin @('.transactions','.library.json','.library.lock') })
    $unfinishedTransactions = @(Get-ChildItem -LiteralPath (Join-Path $emptyImageLibrary '.transactions') -Force -ErrorAction SilentlyContinue)
    if ($unexpectedState.Count -gt 0 -or $unfinishedTransactions.Count -gt 0) {
        throw '新安装图库含有意外内容，无法建立旧版升级夹具'
    }
    foreach ($entry in @($newInstallState | Where-Object { !$_.PSIsContainer })) {
        Remove-Item -LiteralPath $entry.FullName
    }
    $transactionDirectory = Join-Path $emptyImageLibrary '.transactions'
    if (Test-Path -LiteralPath $transactionDirectory -PathType Container) {
        [IO.Directory]::Delete($transactionDirectory)
    }
    [IO.Directory]::Delete($emptyImageLibrary)
    $materialFixtures = @(
        @{ Legacy='素材库/.library.json'; Installed='materials/image_library/.library.json'; Bytes=[Text.Encoding]::UTF8.GetBytes('{"schemaVersion":1}') },
        @{ Legacy='素材库/风景/图片.png'; Installed='materials/image_library/风景/图片.png'; Bytes=$validPng },
        @{ Legacy='素材库/保留测试.txt'; Installed='materials/image_library/保留测试.txt'; Bytes=[Text.Encoding]::UTF8.GetBytes('用户素材保留') }
    )
    foreach ($fixture in $materialFixtures) {
        $legacyFile = Join-Path $install $fixture.Legacy
        New-Item -ItemType Directory -Path (Split-Path $legacyFile -Parent) -Force | Out-Null
        [IO.File]::WriteAllBytes($legacyFile,$fixture.Bytes)
        $fixture.SHA256 = (Get-FileHash -LiteralPath $legacyFile -Algorithm SHA256).Hash
    }
    Install-Test '旧目录升级.log'
    Run-Hidden (Join-Path $install 'app/创界ComfyUI启动器.exe') @('--render-check',('"'+(Join-Path $Evidence '迁移后页面')+'"'),'--data-root',('"'+(Join-Path $install 'data')+'"'),'--render-width','1040','--render-height','680')
    foreach ($legacy in @('程序','数据','扩展','data/日志','素材库')) { if (Test-Path -LiteralPath (Join-Path $install $legacy)) { throw "旧目录未迁移：$legacy" } }
    foreach ($relative in @('materials/image_library','materials/output_images')) {
        if (!(Test-Path -LiteralPath (Join-Path $install $relative) -PathType Container)) { throw "升级后缺少 $relative" }
    }
    foreach ($fixture in $materialFixtures) {
        $installedFile = Join-Path $install $fixture.Installed
        if (!(Test-Path -LiteralPath $installedFile -PathType Leaf) -or (Get-FileHash -LiteralPath $installedFile -Algorithm SHA256).Hash -ne $fixture.SHA256) { throw "旧素材库迁移内容哈希不匹配：$($fixture.Legacy)" }
    }
    $records.LegacyMaterialsMigrated = $true
    if ((Get-FileHash -LiteralPath $outputFixture -Algorithm SHA256).Hash -ne $outputFixtureHash) { throw '图片输出目录内容在升级中发生变化' }
    if (!(Test-Path -LiteralPath (Join-Path $install 'data/logs/keep.log'))) { throw '旧日志迁移失败' }
    foreach ($folder in Get-ChildItem -LiteralPath $install -Recurse -Directory) {
        $relative = [IO.Path]::GetRelativePath($install,$folder.FullName)
        if ($relative -eq 'materials\image_library' -or $relative.StartsWith('materials\image_library\',[StringComparison]::OrdinalIgnoreCase)) { continue }
        if ($relative -match '[^\x00-\x7F]') { throw "安装子目录非英文：$($folder.FullName)" }
    }
    $records.LegacyDirectoriesMigrated = $true
    $legacyRuntimeFiles = @('创界ComfyUI启动器.exe','D3DCompiler_47_cor3.dll','PenImc_cor3.dll','PresentationNative_cor3.dll','vcruntime140_cor3.dll','wpfgfx_cor3.dll')
    foreach ($name in $legacyRuntimeFiles) {
        Copy-Item -LiteralPath (Join-Path $install ('app/' + $name)) -Destination (Join-Path $install $name)
    }
    Install-Test '覆盖升级.log'
    foreach ($name in $legacyRuntimeFiles) { if (Test-Path -LiteralPath (Join-Path $install $name)) { throw "旧根目录运行文件未归位：$name" } }
    $records.LegacyRootRuntimeFilesRemoved = $true
    if (!(Test-Path -LiteralPath (Join-Path $install 'data/保留测试.txt')) -or !(Test-Path -LiteralPath (Join-Path $install 'extensions/保留测试.txt')) -or (Get-FileHash -LiteralPath (Join-Path $install 'data/settings.json')).Hash -ne $dataHash) { throw '覆盖安装破坏用户数据或扩展' }
    $records.UpgradePreservesData = $true
    foreach ($fixture in $materialFixtures) {
        if ((Get-FileHash -LiteralPath (Join-Path $install $fixture.Installed) -Algorithm SHA256).Hash -ne $fixture.SHA256) { throw "覆盖安装破坏素材库内容：$($fixture.Legacy)" }
    }
    if ((Get-FileHash -LiteralPath $outputFixture -Algorithm SHA256).Hash -ne $outputFixtureHash) { throw '覆盖安装破坏图片输出' }
    $records.UpgradePreservesMaterials = $true
    if ((Get-Content -LiteralPath (Join-Path $install 'mods/loras/keep.safetensors') -Raw).Trim() -ne 'keep model') { throw '覆盖安装破坏 mods 共享模型' }
    $records.UpgradePreservesMods = $true
} finally {
    $uninstall = Join-Path $install 'app/unins000.exe'
    if (!(Test-Path -LiteralPath $uninstall)) { $uninstall = Join-Path $install '程序/unins000.exe' }
    if (Test-Path -LiteralPath $uninstall) { Run-Hidden $uninstall @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART',('/LOG="'+(Join-Path $Evidence '卸载.log')+'"')) }
}
# 卸载器的自删除助手可能稍后退出，最多等待10秒。
for ($i=0; $i -lt 40 -and ((Test-Path -LiteralPath (Join-Path $install 'app/unins000.exe')) -or (Test-Path -LiteralPath (Join-Path $install '程序/unins000.exe'))); $i++) { Start-Sleep -Milliseconds 250 }
$remainingProgram = (Test-Path -LiteralPath (Join-Path $install 'app/创界ComfyUI启动器.exe')) -or (Test-Path -LiteralPath (Join-Path $install 'app')) -or (Test-Path -LiteralPath (Join-Path $install '程序/创界ComfyUI启动器.exe')) -or (Test-Path -LiteralPath (Join-Path $install '程序'))
if ($remainingProgram -or (Test-Path -LiteralPath $key)) { throw '卸载未清除程序或注册' }
foreach ($shortcut in $shortcuts) { if (Test-Path -LiteralPath $shortcut) { throw "卸载未清除测试快捷方式：$shortcut" } }
if (!(Test-Path -LiteralPath (Join-Path $install 'data/保留测试.txt')) -or !(Test-Path -LiteralPath (Join-Path $install 'extensions/保留测试.txt')) -or (Get-FileHash -LiteralPath (Join-Path $install 'data/settings.json')).Hash -ne $dataHash) { throw '卸载破坏用户数据或扩展' }
$records.UninstallPreservesData = $true
foreach ($fixture in $materialFixtures) {
    if ((Get-FileHash -LiteralPath (Join-Path $install $fixture.Installed) -Algorithm SHA256).Hash -ne $fixture.SHA256) { throw "卸载破坏素材库内容：$($fixture.Legacy)" }
}
if ((Get-FileHash -LiteralPath $outputFixture -Algorithm SHA256).Hash -ne $outputFixtureHash) { throw '卸载破坏图片输出' }
$records.UninstallPreservesMaterials = $true
if ((Get-Content -LiteralPath (Join-Path $install 'mods/loras/keep.safetensors') -Raw).Trim() -ne 'keep model') { throw '卸载破坏 mods 共享模型' }
$records.UninstallPreservesMods = $true
$records.Passed = $true
$records | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $Evidence '安装验收.json') -Encoding utf8
Write-Output "安装/重复安装/$($records.RenderedPages)页主题离屏/逐文件哈希/卸载保留数据验收通过。"

