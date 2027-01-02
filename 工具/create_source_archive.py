"""Create the matching source archive from Git HEAD or a verified file manifest."""

import argparse
import hashlib
import io
import json
from pathlib import Path, PurePosixPath
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
import zipfile


SECRET_MARKERS = re.compile(
    r'-----BEGIN (?:[A-Z ]+ )?PRIVATE KEY-----|'
    r'\b(?:gh[pousr]_[a-z0-9]{25,}|github_pat_[a-z0-9_]{30,}|sk-[a-z0-9_-]{20,}|'
    r'AKIA[a-z0-9]{16}|ASIA[a-z0-9]{16}|AIza[a-z0-9_-]{30,}|hf_[a-z0-9]{20,}|'
    r'xox[baprs]-[a-z0-9-]{15,}|eyJ[a-z0-9_-]+\.[a-z0-9_-]+\.[a-z0-9_-]+)\b|'
    r'https?://[^/:\s"\']+:[^/@\s"\']+@[^/\s"\']+', re.I)
SECRET_ASSIGNMENTS = re.compile(
    r"""(?i)\b(?:password|api[_-]?key|access[_-]?token|client[_-]?secret)\b["']?\s*[:=]\s*["']([^"'\\\r\n]{8,})["']""")
TEST_VALUES = {'secret-key', 'fixture-key'}
TEST_FIXTURE_FILES = {
    'ChuangJie.Launcher.Tests/AiTests.cs',
    'ChuangJie.Launcher.App/bridge/tests/test_lora_bridge.py',
    'ChuangJie.Launcher.App/bridge/tests/test_model_bridge.py',
    'ChuangJie.Launcher.Native/business/ai/tests/ai_tests.cpp',
    'ChuangJie.Launcher.Native/core_services/environment/tests/environment_tests.cpp',
    'ChuangJie.Launcher.Native/core_services/repositories/tests/repositories_tests.cpp',
    'ChuangJie.Launcher.Native/tests/network_transport_tests.cpp',
    '工具/tests/test_publish_release.py',
}
REQUIRED_PATHS = {
    '.gitignore',
    'Directory.Build.props',
    'README.md',
    '文档/使用说明.md',
    '文档/发布记录/0.9.4/发布说明.md',
    'ChuangJie.Launcher.Qt/CMakeLists.txt',
    'ChuangJie.Launcher.Qt/main.cpp',
    'ChuangJie.Launcher.Native/CMakeLists.txt',
    'ChuangJie.Launcher.App/ChuangJie.Launcher.App.csproj',
    'ChuangJie.Launcher.App/bridge/model_bridge.py',
    'ChuangJie.Launcher.App/bridge/lora_bridge.py',
    'frontend/package.json',
    'frontend/package-lock.json',
    'bundles/ComfyUI-ChuangJie-Material-Image/nodes.py',
    '工具/构建成品.ps1',
    '工具/安装程序/启动器.iss',
    '工具/create_source_archive.py',
    '工具/tests/test_publish_release.py',
}


def run_git(source_root: Path, *args: str) -> bytes:
    result = subprocess.run(
        ['git', '-C', str(source_root), *args],
        check=False, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if result.returncode != 0:
        detail = result.stderr.decode('utf-8', errors='replace').strip()
        raise ValueError(f'Git 读取失败（{args[0]}）：{detail}')
    return result.stdout


def git_head_files(source_root: Path) -> tuple[dict[str, bytes], dict[str, str]]:
    commit = run_git(source_root, 'rev-parse', 'HEAD').decode('ascii').strip()
    if not re.fullmatch(r'[0-9a-f]{40}', commit):
        raise ValueError(f'无效 Git HEAD：{commit}')
    raw = run_git(source_root, 'ls-tree', '-r', '-z', commit)
    entries: dict[str, str] = {}
    for record in raw.split(b'\x00'):
        if not record:
            continue
        header, separator, raw_path = record.partition(b'\t')
        fields = header.split(b' ')
        if (not separator or len(fields) != 3 or fields[1] != b'blob'
                or not re.fullmatch(rb'[0-9a-f]{40}', fields[2])):
            raise ValueError('git ls-tree 输出格式异常')
        oid = fields[2]
        path = raw_path.decode('utf-8')
        normalized = PurePosixPath(path)
        if (normalized.is_absolute() or '..' in normalized.parts or '\\' in path
                or path in entries):
            raise ValueError(f'Git 路径无效或重复：{path}')
        entries[path] = oid.decode('ascii')
    if not entries:
        raise ValueError('Git HEAD 没有已跟踪文件')
    blobs: dict[str, bytes] = {}
    batch = subprocess.run(
        ['git', '-C', str(source_root), 'cat-file', '--batch'], check=True,
        input=''.join(f'{oid}\n' for oid in entries.values()).encode('ascii'),
        stdout=subprocess.PIPE)
    contents = io.BytesIO(batch.stdout)
    for path, oid in entries.items():
        header = contents.readline().split()
        if len(header) != 3 or header[:2] != [oid.encode('ascii'), b'blob']:
            raise ValueError(f'Git blob 读取失败：{path}')
        blob = contents.read(int(header[2]))
        if contents.read(1) != b'\n':
            raise ValueError(f'Git blob 长度异常：{path}')
        if hashlib.sha1(f'blob {len(blob)}\x00'.encode() + blob).hexdigest() != oid:
            raise ValueError(f'Git blob 校验失败：{path}')
        blobs[path] = blob
    return blobs, {'Mode': 'git', 'Commit': commit}


def manifest_files(source_root: Path, manifest_path: Path) -> tuple[dict[str, bytes], dict[str, str]]:
    manifest = json.loads(manifest_path.read_text(encoding='utf-8-sig'))
    entries = manifest.get('Files') if isinstance(manifest, dict) else None
    if not isinstance(entries, list) or not entries:
        raise ValueError('源码清单缺少 Files 列表')
    files: dict[str, bytes] = {}
    for entry in entries:
        relative = PurePosixPath(str(entry.get('Path', '')))
        if (not relative.parts or relative.is_absolute() or '..' in relative.parts
                or ':' in relative.as_posix() or relative.as_posix() in files):
            raise ValueError(f'源码清单路径无效：{entry.get("Path")}')
        source = source_root / relative
        if source.resolve() != source or not source.is_file():
            raise ValueError(f'源码清单文件缺失或重定向：{relative}')
        payload = source.read_bytes()
        if (len(payload) != entry.get('Size')
                or hashlib.sha256(payload).hexdigest() != entry.get('SHA256')):
            raise ValueError(f'源码清单文件大小或 SHA-256 不匹配：{relative}')
        files[relative.as_posix()] = payload
    return files, {'Mode': 'manifest', 'ManifestSHA256': hashlib.sha256(manifest_path.read_bytes()).hexdigest()}


def audit_content(relative: str, payload: bytes) -> None:
    suffix = PurePosixPath(relative).suffix.lower()
    if suffix == '.png':
        if not payload.startswith(b'\x89PNG\r\n\x1a\n'):
            raise ValueError(f'PNG 格式异常：{relative}')
        return
    if suffix == '.ico':
        if not payload.startswith(b'\x00\x00\x01\x00'):
            raise ValueError(f'ICO 格式异常：{relative}')
        return
    if suffix == '.webp':
        if len(payload) < 12 or payload[:4] != b'RIFF' or payload[8:12] != b'WEBP':
            raise ValueError(f'WebP 格式异常：{relative}')
        if int.from_bytes(payload[4:8], 'little') + 8 != len(payload):
            raise ValueError(f'WebP 长度异常：{relative}')
        return
    try:
        text = payload.decode('utf-8-sig')
    except UnicodeDecodeError:
        if b'\x00' in payload[:1024]:
            raise ValueError(f'发现未分类的二进制文件：{relative}')
        return
    fixture = relative in TEST_FIXTURE_FILES
    for match in SECRET_MARKERS.finditer(text):
        if not fixture:
            raise ValueError(f'发现需要人工复核的敏感内容：{relative}')
    for match in SECRET_ASSIGNMENTS.finditer(text):
        if not fixture or match[1] not in TEST_VALUES:
            raise ValueError(f'发现需要人工复核的凭据赋值：{relative}')


def validate_versions(files: dict[str, bytes], version: str) -> None:
    missing = REQUIRED_PATHS - files.keys()
    if missing:
        raise ValueError(f'源码归档缺少必需文件：{", ".join(sorted(missing))}')
    props = ET.fromstring(files['Directory.Build.props'])
    props_version = next((item.text for item in props.findall('.//Version') if item.text), None)
    cmake_text = files['ChuangJie.Launcher.Qt/CMakeLists.txt'].decode('utf-8-sig')
    cmake_match = re.search(r'(?m)^\s*project\s*\(\s*ChuangJie\.Launcher\.Qt\s+VERSION\s+(\d+\.\d+\.\d+)', cmake_text)
    package = json.loads(files['frontend/package.json'])
    lock = json.loads(files['frontend/package-lock.json'])
    versions = {
        props_version,
        cmake_match.group(1) if cmake_match else None,
        package.get('version'),
        lock.get('version'),
        lock.get('packages', {}).get('', {}).get('version'),
    }
    if versions != {version}:
        raise ValueError(f'源码版本元数据不一致：{sorted(str(item) for item in versions)}')


def create_archive(source_root: Path, version: str, output: Path, manifest: Path | None) -> dict:
    if manifest is not None:
        files, metadata = manifest_files(source_root, manifest)
    else:
        files, metadata = git_head_files(source_root)
    validate_versions(files, version)
    for relative, payload in files.items():
        audit_content(relative, payload)
    if output.exists():
        raise ValueError(f'源码归档目标已存在：{output}')
    stem = f'ChuangJie-ComfyUI-Launcher-{version}-Source'
    output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(output, 'x', compression=zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for relative, payload in sorted(files.items()):
            info = zipfile.ZipInfo(f'{stem}/{relative}')
            info.external_attr = 0o100644 << 16
            archive.writestr(info, payload, compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
    with zipfile.ZipFile(output) as archive:
        expected = {f'{stem}/{relative}' for relative in files}
        if set(archive.namelist()) != expected:
            raise ValueError('源码 ZIP 条目与已锁定文件清单不一致')
        for relative, payload in files.items():
            if archive.read(f'{stem}/{relative}') != payload:
                raise ValueError(f'源码 ZIP 内容校验失败：{relative}')
    return {
        'Output': str(output),
        'Files': len(files),
        'Size': output.stat().st_size,
        'SHA256': hashlib.sha256(output.read_bytes()).hexdigest(),
        **metadata,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source-root', required=True)
    parser.add_argument('--version', required=True)
    parser.add_argument('--output', required=True)
    parser.add_argument('--manifest', help='无 Git 时使用的已校验源码清单 JSON（含 Path/Size/SHA256）')
    args = parser.parse_args()
    result = create_archive(
        Path(args.source_root).resolve(), args.version, Path(args.output),
        Path(args.manifest).resolve() if args.manifest else None)
    print(json.dumps(result, ensure_ascii=False))
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, ET.ParseError, zipfile.BadZipFile, subprocess.CalledProcessError) as error:
        sys.exit(f'源码归档生成已停止：{error}')
