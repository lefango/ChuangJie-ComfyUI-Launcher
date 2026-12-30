param([string]$EvidenceRoot, [string]$BuiltRoot, [switch]$UseExistingDist, [switch]$SkipBuild, [switch]$Quick,
    [ValidateSet('light-1280','legacy-dark-1040','graphite-1280','ink-native-1040')][string[]]$CaseNames)
$ErrorActionPreference = 'Stop'
$sourceRoot = [IO.Path]::GetFullPath((Split-Path $PSScriptRoot -Parent))
$stamp = [DateTimeOffset]::UtcNow.ToOffset([TimeSpan]::FromHours(8)).ToString('yyyyMMdd-HHmmss-fff')
if (!$EvidenceRoot) { $EvidenceRoot = Join-Path $sourceRoot ".runtime/react-host-$stamp" }
$evidence = [IO.Path]::GetFullPath($EvidenceRoot)
# Every invocation owns a fresh directory. Never point the test at an existing user installation/data.
if (Test-Path -LiteralPath $evidence) { throw "验收目录必须是全新目录：$evidence" }
$ancestor = Split-Path $evidence -Parent
while ($ancestor) {
    if ((Test-Path -LiteralPath $ancestor) -and ((Get-Item -LiteralPath $ancestor -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "验收路径包含重解析点：$ancestor" }
    $parent = Split-Path $ancestor -Parent
    if ($parent -eq $ancestor) { break }; $ancestor = $parent
}
New-Item -ItemType Directory -Path $evidence -Force | Out-Null
$app = Join-Path $evidence 'app'
if ($SkipBuild) {
    $built = if ($BuiltRoot) { [IO.Path]::GetFullPath($BuiltRoot) } else { Join-Path $sourceRoot '.runtime/bin/ChuangJie.Launcher.App/Release/net10.0-windows' }
    if (!(Test-Path -LiteralPath $built -PathType Container)) { throw "隔离构建目录不存在：$built" }
    New-Item -ItemType Directory -Path $app | Out-Null
    Get-ChildItem -LiteralPath $built -Force | Copy-Item -Destination $app -Recurse -Force
} else {
    $buildArgs = @('build',(Join-Path $sourceRoot 'ChuangJie.Launcher.App'),'-c','Release','--nologo','-o',$app)
    if ($UseExistingDist) { $buildArgs += '-p:LauncherBuildFrontend=false' }
    & dotnet @buildArgs 2>&1 | Tee-Object -FilePath (Join-Path $evidence 'build.log')
    if ($LASTEXITCODE) { throw "隔离宿主构建失败：$evidence" }
}
$exe = Join-Path $app '创界ComfyUI启动器.exe'
if (!(Test-Path -LiteralPath $exe -PathType Leaf)) { throw '隔离宿主程序缺失' }
$cases = @(
    @{ Name='light-1280'; Theme='Light'; Width=1280; Height=800; Native=$false },
    @{ Name='legacy-dark-1040'; Theme='dArK'; Width=1040; Height=680; Native=$false },
    @{ Name='graphite-1280'; Theme='Graphite'; Width=1280; Height=800; Native=$false },
    @{ Name='ink-native-1040'; Theme='Ink'; Width=1040; Height=680; Native=$true }
)
if ($Quick) { $cases = @($cases[0]) }
if ($CaseNames) { $cases = @($cases | Where-Object { $_.Name -in $CaseNames }) }
if (!$cases.Count) { throw '验收选择没有匹配项' }
$results = @()
foreach ($case in $cases) {
    $caseRoot = Join-Path $evidence $case.Name
    $data = Join-Path $caseRoot 'data'
    $pages = Join-Path $caseRoot 'pages'
    New-Item -ItemType Directory -Path $data,$pages -Force | Out-Null
    $config = Join-Path $data 'settings.json'
    # Retired theme aliases must render as Gold on the first frame and keep their bytes untouched.
    $initial = @{ Theme=$case.Theme } | ConvertTo-Json -Compress
    [IO.File]::WriteAllText($config,$initial,[Text.UTF8Encoding]::new($false))
    $configHash = (Get-FileHash -LiteralPath $config -Algorithm SHA256).Hash
    $arguments = @('--render-check',('"'+$pages+'"'),'--data-root',('"'+$data+'"'),'--render-width',[string]$case.Width,'--render-height',[string]$case.Height)
    if ($case.Native) { $arguments += '--simulate-legacy-window-regions' }
    $process = Start-Process -FilePath $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru
    $watch = [Diagnostics.Stopwatch]::StartNew()
    while (!$process.WaitForExit(500)) {
        if ($watch.Elapsed.TotalSeconds -gt 240) {
            $process.Kill(); throw "隔离 React 宿主验收超时（只终止本次启动的 PID $($process.Id)）：$caseRoot"
        }
    }
    $process.Refresh()
    if ($process.ExitCode -ne 0) {
        $errorFile = Join-Path $pages 'ui-error.txt'
        $detail = if (Test-Path -LiteralPath $errorFile) { Get-Content -LiteralPath $errorFile -Raw } else { "ExitCode=$($process.ExitCode)" }
        throw "React 宿主验收失败 $($case.Name)：$detail`n证据：$caseRoot"
    }
    $report = Get-Content -LiteralPath (Join-Path $pages 'react-host-check.json') -Raw | ConvertFrom-Json
    $pageRecords = @(Get-Content -LiteralPath (Join-Path $pages 'ui-check.json') -Raw | ConvertFrom-Json)
    $themeNames = @($pageRecords.theme | Sort-Object -Unique) -join ','
    if (!$report.success -or $pageRecords.Count -ne 60 -or @($pageRecords.route | Sort-Object -Unique).Count -ne 20 -or $themeNames -ne 'aurora,gold,nebula') { throw "React 20页×3主题矩阵不完整：$caseRoot" }
    if ($case.Theme -eq 'Light' -and ($report.initialTheme -ne 'gold' -or $report.diagnostics.firstTheme -ne 'gold')) { throw "旧 Light 配置未在首帧映射为 Gold：$caseRoot" }
    if ((Get-FileHash -LiteralPath $config -Algorithm SHA256).Hash -ne $configHash) { throw "宿主检查未恢复原配置字节：$caseRoot" }
    $results += [pscustomobject]@{ Case=$case.Name; ConfiguredTheme=$case.Theme; InitialTheme=$report.initialTheme; FirstFrameTheme=$report.diagnostics.firstTheme; Pages=$pageRecords.Count; ConfigSHA256=$configHash.ToLowerInvariant(); ConfigPreserved=$true; ElapsedSeconds=$watch.Elapsed.TotalSeconds; Evidence=$caseRoot }
    Write-Output "PASS $($case.Name)：$($pageRecords.Count) 页面/主题组合，配置字节恢复，透明非激活 WPF/WebView2"
}
$results | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $evidence 'react-host-summary.json') -Encoding utf8
Write-Output "React 宿主隔离验收完成：$evidence"
