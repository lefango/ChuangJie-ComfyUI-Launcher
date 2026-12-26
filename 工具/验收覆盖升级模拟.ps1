param([Parameter(Mandatory)][string]$Installer)
$ErrorActionPreference='Stop'
$Installer=(Resolve-Path -LiteralPath $Installer).Path
if((Get-Item -LiteralPath $Installer).VersionInfo.FileDescription.Trim() -ne 'ChuangJie Launcher VALIDATION'){throw '只允许隔离验证构建'}
$workspace=(Get-Location).Path
$root=Join-Path $workspace ('.runtime/upgrade-sim-'+[DateTime]::Now.ToString('HHmmss'))
$install=Join-Path $root 'Launcher'
$key='HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{5F989C7F-5E0C-48B0-8318-9E1971F79A55}_is1'
$shortcuts=@((Join-Path ([Environment]::GetFolderPath('Programs')) 'ChuangJie Launcher Validation.lnk'),(Join-Path ([Environment]::GetFolderPath('DesktopDirectory')) 'ChuangJie Launcher Validation.lnk'))
if((Test-Path -LiteralPath $root) -or (Test-Path -LiteralPath $key)){throw '隔离目录或注册已存在'}
foreach($shortcut in $shortcuts){if(Test-Path -LiteralPath $shortcut){throw "隔离快捷方式已存在：$shortcut"}}
New-Item -ItemType Directory -Path $root | Out-Null
function Run-Setup([string]$Exe,[string[]]$Arguments,[int]$Timeout=120000){
    $process=Start-Process -FilePath $Exe -ArgumentList $Arguments -WindowStyle Hidden -Wait -PassThru -ErrorAction Stop
    if(!$process.WaitForExit($Timeout)){$process.Kill();throw "进程超时：$Exe"}
    if($process.ExitCode -ne 0){throw "进程失败：$Exe，退出码 $($process.ExitCode)"}
}
try{
    Run-Setup $Installer @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART',('/DIR="'+$install+'"'))
    $app=Join-Path $install 'app'
    $appFull=[IO.Path]::GetFullPath($app)
    if(!$appFull.StartsWith([IO.Path]::GetFullPath($root)+'\',[StringComparison]::OrdinalIgnoreCase)){throw '安装路径越界'}
    # 模拟升级前的旧版：没有分享页和内置 cloudflared。
    Remove-Item -LiteralPath (Join-Path $app 'share') -Recurse -Force
    Remove-Item -LiteralPath (Join-Path $app 'dependencies/cloudflared.exe') -Force
    New-Item -ItemType Directory -Path (Join-Path $install 'data/shares') -Force | Out-Null
    $keep=Join-Path $install 'data/shares/keep.json'
    Set-Content -LiteralPath $keep -Value '{"schemaVersion":1,"shares":[]}' -Encoding utf8
    $before=(Get-FileHash -LiteralPath $keep -Algorithm SHA256).Hash
    Run-Setup $Installer @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART',('/DIR="'+$install+'"'))
    $manifest=Get-Content -LiteralPath (Join-Path $app 'share/cloudflared.json') -Raw | ConvertFrom-Json
    $result=[pscustomobject]@{
        CloudflaredRestored=(Test-Path -LiteralPath (Join-Path $app 'dependencies/cloudflared.exe'))
        ShareRestored=(Test-Path -LiteralPath (Join-Path $app 'share/index.html'))
        HashMatches=((Get-FileHash -LiteralPath (Join-Path $app 'dependencies/cloudflared.exe') -Algorithm SHA256).Hash -eq $manifest.sha256)
        DataPreserved=((Get-FileHash -LiteralPath $keep -Algorithm SHA256).Hash -eq $before)
    }
    if(!$result.CloudflaredRestored -or !$result.ShareRestored -or !$result.HashMatches -or !$result.DataPreserved){throw '覆盖升级验收失败'}
    Run-Setup (Join-Path $app 'unins000.exe') @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART')
    $result | Add-Member -NotePropertyName DataAfterUninstall -NotePropertyValue (Test-Path -LiteralPath $keep)
    $result | ConvertTo-Json | Write-Output
    if(!$result.DataAfterUninstall){throw '卸载未保留分享数据'}
}
finally{
    $uninstaller=Join-Path $install 'app/unins000.exe'
    if(Test-Path -LiteralPath $uninstaller){try{Run-Setup $uninstaller @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART')}catch{}}
    foreach($shortcut in $shortcuts){if(Test-Path -LiteralPath $shortcut){Remove-Item -LiteralPath $shortcut -Force}}
    $resolved=[IO.Path]::GetFullPath($root)
    $prefix=[IO.Path]::GetFullPath((Join-Path $workspace '.runtime'))+'\'
    if($resolved.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase) -and (Split-Path $resolved -Leaf) -like 'upgrade-sim-*'){Remove-Item -LiteralPath $resolved -Recurse -Force}
}
