param([Parameter(Mandatory)][string]$Root)
$ErrorActionPreference = 'Stop'
$nodeName = 'ComfyUI-ChuangJie-Material-Image'
$nodeSource = Join-Path (Split-Path $PSScriptRoot -Parent) "bundles/$nodeName"
$nodeFiles = @('__init__.py', 'nodes.py', 'locales/zh/nodeDefs.json')
$actual = @(Get-ChildItem -LiteralPath $Root -Recurse -Force -File | ForEach-Object {
    [IO.Path]::GetRelativePath($Root, $_.FullName).Replace('\', '/')
})
$rootEntries = @(Get-ChildItem -LiteralPath $Root -Force | Select-Object -ExpandProperty Name)
if (@(Compare-Object @('app') $rootEntries).Count) { throw "载荷根目录只能包含 app：$($rootEntries -join ', ')" }
if (@($actual | Where-Object { $_ -notlike 'app/*' }).Count) { throw "安装载荷存在 app 目录外的文件：$($actual -join ', ')" }
$required = @(
    'app/创界ComfyUI启动器.exe',
    'app/使用说明.txt',
    'app/ui/index.html',
    'app/bridge/lora_bridge.py',
    'app/ui/launcher.png',
    'app/ui/launcher.ico',
    'app/dependencies/MicrosoftEdgeWebView2Setup.exe',
    'app/dependencies/cloudflared.exe',
    'app/share/cloudflared.json',
    'app/share/index.html',
    'app/share/share.css',
    'app/share/share.js'
)
foreach ($relative in $required) { if ($relative -notin $actual) { throw "安装内容缺少必需文件：$relative" } }
$expectedNodePaths = @($nodeFiles | ForEach-Object { "app/comfy_nodes/$nodeName/$_" })
$actualNodePaths = @($actual | Where-Object { $_ -like 'app/comfy_nodes/*' })
if (!$actualNodePaths.Count -or @(Compare-Object $expectedNodePaths $actualNodePaths).Count) { throw '内置素材图像节点载荷文件清单不匹配' }
foreach ($file in $nodeFiles) {
    $builtHash = (Get-FileHash -LiteralPath (Join-Path $Root "app/comfy_nodes/$nodeName/$file") -Algorithm SHA256).Hash
    $sourceHash = (Get-FileHash -LiteralPath (Join-Path $nodeSource $file) -Algorithm SHA256).Hash
    if ($builtHash -ne $sourceHash) { throw "内置素材图像节点载荷 SHA-256 不匹配：$file" }
}
$cloudflaredManifest = Get-Content -LiteralPath (Join-Path $Root 'app/share/cloudflared.json') -Raw | ConvertFrom-Json
if ((Get-FileHash -LiteralPath (Join-Path $Root 'app/dependencies/cloudflared.exe') -Algorithm SHA256).Hash -ne $cloudflaredManifest.sha256) {
    throw '内置 cloudflared SHA-256 校验失败'
}
$html = Get-Content -LiteralPath (Join-Path $Root 'app/ui/index.html') -Raw
if ($html -notmatch 'type="module"' -or $html -match '/src/') { throw '安装内容必须使用 Vite 生产构建' }
foreach ($legacy in @('app.js','lora.js','lora.css','responsive.css')) {
    if ("app/ui/$legacy" -in $actual) { throw "安装内容禁止混入旧运行 UI：$legacy" }
}
if (!@($actual | Where-Object { $_ -match '^app/ui/assets/.+\.js$' }).Count -or
    !@($actual | Where-Object { $_ -match '^app/ui/assets/.+\.css$' }).Count) { throw '安装内容缺少 Vite JS/CSS 资源' }
if (@($actual | Where-Object { $_ -match '(?:^|/)(?:preview-host\.js|LoraHostProbe(?:\.exe|\.dll)|scenario\.json)$' }).Count) { throw '安装内容意外包含浏览器模拟宿主或验收夹具' }
if ((Get-Content -LiteralPath (Join-Path $Root 'app/ui/index.html') -Raw) -match 'preview-host\.js') { throw '正式界面禁止引用浏览器模拟宿主' }
foreach ($directory in Get-ChildItem -LiteralPath $Root -Recurse -Force -Directory) {
    if ([IO.Path]::GetRelativePath($Root,$directory.FullName) -match '[^\x00-\x7F]') { throw "安装目录包含非英文目录名：$($directory.FullName)" }
}
foreach ($relative in $actual) {
    if ((Get-Item -LiteralPath (Join-Path $Root $relative)).Length -eq 0) { throw "安装文件为空：$relative" }
}
Write-Output "安装目录白名单通过：$($actual.Count) 个程序文件全部位于 app；含完整 HTML/CSS 页面、应用图标和经 Microsoft 签名校验的 WebView2 安装引导程序。"
