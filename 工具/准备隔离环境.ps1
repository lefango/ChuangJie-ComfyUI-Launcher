$ErrorActionPreference = 'Stop'
$sourceRoot = Split-Path $PSScriptRoot -Parent
$hostRoot = Join-Path $sourceRoot '.runtime/host'
$referenceRoot = 'E:/aigongju/aihuihua/ComfyUI-aki-v3'
$comfyRoot = Join-Path $hostRoot 'ComfyUI'
$env:PYTHONDONTWRITEBYTECODE = '1'
$env:PIP_CACHE_DIR = Join-Path $hostRoot 'cache/pip'
$env:TEMP = Join-Path $hostRoot 'temp'
$env:TMP = $env:TEMP
New-Item -ItemType Directory -Force $hostRoot,$env:TEMP | Out-Null
$git = Join-Path $referenceRoot 'git/cmd/git.exe'
if (!(Test-Path $git)) { $git = 'git' }
if (!(Test-Path (Join-Path $comfyRoot 'main.py'))) {
    $archive = Join-Path $hostRoot 'comfy-source.tar'
    & $git -C (Join-Path $referenceRoot 'ComfyUI') archive HEAD -o $archive
    if ($LASTEXITCODE) { throw '只读导出 ComfyUI 源码失败' }
    New-Item -ItemType Directory -Force $comfyRoot | Out-Null
    tar -xf $archive -C $comfyRoot
    if ($LASTEXITCODE) { throw '解包 ComfyUI 源码失败' }
}
$python = Join-Path $hostRoot '.venv/Scripts/python.exe'
if (!(Test-Path $python)) {
    & (Join-Path $referenceRoot 'python/python.exe') -B -m venv --system-site-packages (Join-Path $hostRoot '.venv')
    if ($LASTEXITCODE) { throw '创建隔离 venv 失败' }
}
foreach ($folder in @('input','output','user','temp','cache')) { New-Item -ItemType Directory -Force (Join-Path $hostRoot $folder) | Out-Null }
& $python -B -c 'import sys, torch; print(sys.executable); print(torch.__version__); print("CUDA available:",torch.cuda.is_available())'
if ($LASTEXITCODE) { throw '隔离解释器依赖检查失败' }
Write-Output ('隔离目录：' + $hostRoot)
Write-Output 'venv 只读复用原环境基础包；未安装或升级原环境依赖。'
