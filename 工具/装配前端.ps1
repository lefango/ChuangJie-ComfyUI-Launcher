param([Parameter(Mandatory)][string]$OutputRoot)
$ErrorActionPreference = 'Stop'
$sourceRoot = [IO.Path]::GetFullPath((Split-Path $PSScriptRoot -Parent))
$dist = Join-Path $sourceRoot 'frontend/dist'
$brand = Join-Path $sourceRoot 'ChuangJie.Launcher.App/ui'
$output = [IO.Path]::GetFullPath($OutputRoot)
$destination = [IO.Path]::GetFullPath((Join-Path $output 'ui'))
if (!(Test-Path -LiteralPath (Join-Path $dist 'index.html') -PathType Leaf)) { throw '前端 dist/index.html 缺失' }
$html = Get-Content -LiteralPath (Join-Path $dist 'index.html') -Raw
if ($html -notmatch 'type="module"' -or $html -match 'preview-host\.js|/src/') { throw '必须装配 Vite 生产构建，禁止模拟宿主或开发入口' }
foreach ($name in @('launcher.png','launcher.ico')) {
    if (!(Test-Path -LiteralPath (Join-Path $brand $name) -PathType Leaf)) { throw "品牌资源缺失：$name" }
}
# Verify the exact resolved deletion target, and never allow output to overlap source/reference UI.
$outputPrefix = $output.TrimEnd('\','/') + [IO.Path]::DirectorySeparatorChar
if (!$destination.StartsWith($outputPrefix,[StringComparison]::OrdinalIgnoreCase) -or
    (Split-Path $destination -Leaf) -ne 'ui' -or
    $sourceRoot.StartsWith($outputPrefix,[StringComparison]::OrdinalIgnoreCase) -or
    $output.Equals($sourceRoot,[StringComparison]::OrdinalIgnoreCase) -or
    $output.StartsWith((Join-Path $sourceRoot 'ChuangJie.Launcher.App'),[StringComparison]::OrdinalIgnoreCase) -or
    $output.StartsWith((Join-Path $sourceRoot 'frontend'),[StringComparison]::OrdinalIgnoreCase)) {
    throw "拒绝对源码或无法验证的输出目录装配：$destination"
}
# Checking only ui itself is insufficient when an ancestor is a junction.
foreach ($checkedPath in @($output,$dist,$brand)) {
    $ancestor = $checkedPath
    while ($ancestor) {
        if ((Test-Path -LiteralPath $ancestor) -and ((Get-Item -LiteralPath $ancestor -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "装配路径包含链接或重解析点：$ancestor" }
        $parent = Split-Path $ancestor -Parent
        if ($parent -eq $ancestor) { break }; $ancestor = $parent
    }
}
foreach ($entry in Get-ChildItem -LiteralPath $dist -Recurse -Force) {
    if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "前端 dist 不得包含链接或重解析点：$($entry.FullName)" }
}
if (Test-Path -LiteralPath $destination) {
    $item = Get-Item -LiteralPath $destination -Force
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw '输出 ui 不得为链接或重解析点' }
    foreach ($child in Get-ChildItem -LiteralPath $destination -Recurse -Force) {
        if ($child.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw '输出 ui 内不得包含链接或重解析点' }
    }
    Remove-Item -LiteralPath $destination -Recurse -Force
}
New-Item -ItemType Directory -Path $destination -Force | Out-Null
Get-ChildItem -LiteralPath $dist -Force | Copy-Item -Destination $destination -Recurse -Force
foreach ($name in @('launcher.png','launcher.ico')) { Copy-Item -LiteralPath (Join-Path $brand $name) -Destination $destination -Force }
foreach ($entry in Get-ChildItem -LiteralPath $dist -Recurse -File) {
    $relative = [IO.Path]::GetRelativePath($dist,$entry.FullName)
    if ($relative -in @('launcher.png','launcher.ico')) { continue }
    if ((Get-FileHash -LiteralPath $entry.FullName).Hash -ne (Get-FileHash -LiteralPath (Join-Path $destination $relative)).Hash) { throw "前端装配校验失败：$relative" }
}
foreach ($legacy in @('app.js','lora.js','lora.css','responsive.css')) {
    if (Test-Path -LiteralPath (Join-Path $destination $legacy)) { throw "禁止混入旧运行 UI：$legacy" }
}
foreach ($name in @('launcher.png','launcher.ico')) {
    if ((Get-FileHash -LiteralPath (Join-Path $brand $name)).Hash -ne (Get-FileHash -LiteralPath (Join-Path $destination $name)).Hash) { throw "品牌资源装配校验失败：$name" }
}
Write-Output "React 前端已装配并逐文件 SHA-256 校验：$destination"
