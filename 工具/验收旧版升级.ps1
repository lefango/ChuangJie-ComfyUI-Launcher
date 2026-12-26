param([Parameter(Mandatory)][string]$LegacyInstaller,[Parameter(Mandatory)][string]$NewInstaller,[Parameter(Mandatory)][string]$Evidence,[string]$ExpectedLegacyVersion='0.1.1')
$ErrorActionPreference='Stop'
$LegacyInstaller=(Resolve-Path -LiteralPath $LegacyInstaller).Path
$NewInstaller=(Resolve-Path -LiteralPath $NewInstaller).Path
if ((Get-Item -LiteralPath $NewInstaller).VersionInfo.FileDescription.Trim() -ne 'ChuangJie Launcher VALIDATION') { throw '只允许隔离验证构建' }
if ([version]$ExpectedLegacyVersion -ge [version]'0.3.0' -and (Get-Item -LiteralPath $LegacyInstaller).VersionInfo.FileDescription.Trim() -ne 'ChuangJie Launcher VALIDATION') { throw '此旧版本也必须使用隔离验证构建' }
$Evidence=[IO.Path]::GetFullPath($Evidence)
$install=Join-Path $Evidence 'Legacy Upgrade'
$expectedVersion=([xml](Get-Content -Raw (Join-Path (Split-Path $PSScriptRoot -Parent) 'ChuangJie.Launcher.App/ChuangJie.Launcher.App.csproj'))).Project.PropertyGroup.Version
$key='HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{5F989C7F-5E0C-48B0-8318-9E1971F79A55}_is1'
if ((Test-Path -LiteralPath $install) -or (Test-Path -LiteralPath $key)) { throw '隔离验收目录或注册已存在，拒绝覆盖' }
$links=@((Join-Path ([Environment]::GetFolderPath('Programs')) 'ChuangJie Launcher Validation.lnk'),(Join-Path ([Environment]::GetFolderPath('DesktopDirectory')) 'ChuangJie Launcher Validation.lnk'))
foreach($link in $links){if(Test-Path -LiteralPath $link){throw '隔离快捷方式已存在，拒绝覆盖'}}
New-Item -ItemType Directory -Path $Evidence | Out-Null
function Run-Hidden([string]$Exe,[string[]]$Arguments){
    $p=Start-Process -FilePath $Exe -ArgumentList $Arguments -WindowStyle Hidden -WorkingDirectory $env:TEMP -PassThru
    if(!$p.WaitForExit(120000)){$p.Kill();throw '旧版升级验收超时'}
    if($p.ExitCode){throw "旧版升级验收进程失败：$($p.ExitCode)"}
}
function Install-Hidden([string]$Exe,[string]$Log){Run-Hidden $Exe @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART','/TASKS="desktopicon"',('/DIR="'+$install+'"'),('/LOG="'+(Join-Path $Evidence $Log)+'"'))}
try{
    Install-Hidden $LegacyInstaller 'legacy-install.log'
    if((Get-ItemProperty -LiteralPath $key).DisplayVersion -ne $ExpectedLegacyVersion){throw "前置安装版本不是$ExpectedLegacyVersion"}
    $modernFixture = [version]$ExpectedLegacyVersion -ge [version]'0.3.0'
    if($modernFixture){
        $fixturePairs=@(@('data/settings.json','data/settings.json'),@('data/logs/keep.log','data/logs/keep.log'),@('extensions/keep.txt','extensions/keep.txt'))
        New-Item -ItemType Directory -Force -Path (Join-Path $install 'data/logs'),(Join-Path $install 'extensions') | Out-Null
    } else {
        $fixturePairs=@(@('数据/settings.json','data/settings.json'),@('数据/日志/keep.log','data/logs/keep.log'),@('扩展/keep.txt','extensions/keep.txt'))
        New-Item -ItemType Directory -Force -Path (Join-Path $install '数据/日志'),(Join-Path $install '扩展') | Out-Null
    }
    Set-Content -LiteralPath (Join-Path $install $fixturePairs[0][0]) -Value '{}' -Encoding utf8
    Set-Content -LiteralPath (Join-Path $install $fixturePairs[1][0]) -Value 'legacy log' -Encoding utf8
    Set-Content -LiteralPath (Join-Path $install $fixturePairs[2][0]) -Value 'legacy extension' -Encoding utf8
    $validPng = [Convert]::FromBase64String('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAAAAAA6fptVAAAACklEQVR4nGNgAAAAAgABSK+kcQAAAABJRU5ErkJggg==')
    $dataDirectory = if($modernFixture){'data'}else{'数据'}
    New-Item -ItemType Directory -Force -Path (Join-Path $install "$dataDirectory/shares") | Out-Null
    Set-Content -LiteralPath (Join-Path $install "$dataDirectory/shares/keep.json") -Value '{"schemaVersion":1}' -Encoding utf8
    $fixturePairs += ,@("$dataDirectory/shares/keep.json",'data/shares/keep.json')
    New-Item -ItemType Directory -Force -Path (Join-Path $install '素材库/风景') | Out-Null
    Set-Content -LiteralPath (Join-Path $install '素材库/.library.json') -Value '{"schemaVersion":1}' -Encoding utf8
    [IO.File]::WriteAllBytes((Join-Path $install '素材库/风景/图片.png'),$validPng)
    Set-Content -LiteralPath (Join-Path $install '素材库/keep.txt') -Value 'legacy material' -Encoding utf8
    $fixturePairs += ,@('素材库/.library.json','materials/image_library/.library.json')
    $fixturePairs += ,@('素材库/风景/图片.png','materials/image_library/风景/图片.png')
    $fixturePairs += ,@('素材库/keep.txt','materials/image_library/keep.txt')
    New-Item -ItemType Directory -Force -Path (Join-Path $install 'materials/output_images') | Out-Null
    [IO.File]::WriteAllBytes((Join-Path $install 'materials/output_images/keep.png'),$validPng)
    $fixturePairs += ,@('materials/output_images/keep.png','materials/output_images/keep.png')
    if (Test-Path -LiteralPath (Join-Path $install 'app/dependencies/cloudflared.exe')) { throw '前置安装已包含 cloudflared' }
    $originalHashes=@{}
    foreach($pair in $fixturePairs){$originalHashes[$pair[1]]=(Get-FileHash -LiteralPath (Join-Path $install $pair[0])).Hash}
    Install-Hidden $NewInstaller 'upgrade-install.log'
    $cloudflared = Join-Path $install 'app/dependencies/cloudflared.exe'
    $cloudflaredManifest = Get-Content -LiteralPath (Join-Path $install 'app/share/cloudflared.json') -Raw | ConvertFrom-Json
    if(!(Test-Path -LiteralPath $cloudflared)){throw '升级后缺少内置 cloudflared'}
    if((Get-FileHash -LiteralPath $cloudflared -Algorithm SHA256).Hash -ne $cloudflaredManifest.sha256){throw '升级后内置 cloudflared 校验失败'}
    Run-Hidden (Join-Path $install 'app/创界ComfyUI启动器.exe') @('--render-check',('"'+(Join-Path $Evidence 'pages')+'"'),'--data-root',('"'+(Join-Path $install 'data')+'"'),'--render-width','1040','--render-height','680')
    if(Test-Path -LiteralPath (Join-Path $install '素材库')){throw '旧素材库目录仍存在'}
    foreach($relative in @('materials/image_library','materials/output_images')){if(!(Test-Path -LiteralPath (Join-Path $install $relative) -PathType Container)){throw "升级后缺少 $relative"}}
    foreach($relative in $originalHashes.Keys){if((Get-FileHash -LiteralPath (Join-Path $install $relative)).Hash -ne $originalHashes[$relative]){throw "迁移内容发生变化：$relative"}}
    foreach($folder in Get-ChildItem -LiteralPath $install -Recurse -Directory){
        $relative=[IO.Path]::GetRelativePath($install,$folder.FullName)
        if($relative -notmatch '^materials\\image_library(?:\\|$)' -and $relative -match '[^\x00-\x7F]'){throw "遗留中文目录：$($folder.FullName)"}
    }
    if((Get-ItemProperty -LiteralPath $key).DisplayVersion -ne $expectedVersion){throw '升级版本注册异常'}
}finally{
    $uninstaller=Join-Path $install 'app/unins000.exe'
    if(!(Test-Path -LiteralPath $uninstaller)){$uninstaller=Join-Path $install '程序/unins000.exe'}
    if(Test-Path -LiteralPath $uninstaller){Run-Hidden $uninstaller @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART',('/LOG="'+(Join-Path $Evidence 'uninstall.log')+'"'))}
}
for($i=0;$i -lt 40 -and (Test-Path -LiteralPath (Join-Path $install 'app/unins000.exe'));$i++){Start-Sleep -Milliseconds 250}
if((Test-Path -LiteralPath $key) -or (Test-Path -LiteralPath (Join-Path $install 'app')) -or (Test-Path -LiteralPath (Join-Path $install '创界ComfyUI启动器.exe'))){throw '旧版升级后卸载不完整'}
foreach($relative in $originalHashes.Keys){if((Get-FileHash -LiteralPath (Join-Path $install $relative)).Hash -ne $originalHashes[$relative]){throw '卸载破坏迁移数据'}}
foreach($link in $links){if(Test-Path -LiteralPath $link){throw '升级卸载后遗留测试快捷方式'}}
[pscustomobject]@{From=$ExpectedLegacyVersion;To=$expectedVersion;ValidationIdentity=$true;Hashes=$originalHashes;LegacyMaterialsMigrated=$true;UninstallPreservesData=$true;Passed=$true}|ConvertTo-Json -Depth 5|Set-Content -LiteralPath (Join-Path $Evidence 'upgrade-result.json') -Encoding utf8
Write-Output "真实$ExpectedLegacyVersion安装布局升级到$expectedVersion、目录全英文、内容哈希与卸载保留数据通过（独立安装身份）。"
