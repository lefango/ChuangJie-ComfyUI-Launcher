"""Package a verified version snapshot and attach it to its published Release."""

import argparse
import ast
import hashlib
import io
import json
from pathlib import Path, PurePosixPath
import re
import sys
import xml.etree.ElementTree as ET
import zipfile

import publish_release as releases


BACKUPS = releases.ROOT.parent / '全部备份/创界启动器备份'
SOURCE_ROOTS = {'ChuangJie.Launcher.App', 'ChuangJie.Launcher.Core', 'ChuangJie.Launcher.Native',
                'ChuangJie.Launcher.SampleExtension',
                'ChuangJie.Launcher.Tests', 'frontend', '工具'}
TEXT_EXTENSIONS = {'.cs', '.csproj', '.css', '.html', '.isl', '.iss', '.js', '.manifest',
                   '.cpp', '.cxx', '.h', '.hpp', '.md', '.mjs', '.props', '.ps1', '.py', '.svg',
                   '.cmake', '.ts', '.tsx', '.txt', '.xaml'}
BUILD_CONFIGS = {'ChuangJie.Launcher.App/share/cloudflared.json', 'frontend/components.json',
                 'frontend/package-lock.json', 'frontend/package.json', 'frontend/shadcn-sources.json',
                 'frontend/tsconfig.json', 'frontend/.gitignore'}
BUNDLE_FILES = {
    'bundles/ComfyUI-ChuangJie-Material-Image/__init__.py',
    'bundles/ComfyUI-ChuangJie-Material-Image/nodes.py',
    'bundles/ComfyUI-ChuangJie-Material-Image/locales/zh/nodeDefs.json',
    'bundles/ComfyUI-ChuangJie-Material-Image/README.md',
}
IMAGE_ASSETS = {'ChuangJie.Launcher.App/ui/launcher.ico': b'\x00\x00\x01\x00',
                'ChuangJie.Launcher.App/ui/launcher.png': b'\x89PNG\r\n\x1a\n',
                'frontend/public/launcher.png': b'\x89PNG\r\n\x1a\n',
                **{f'frontend/public/scenery/{name}.webp': b'RIFF' for name in ('gold','aurora','nebula','light')}}
EXCLUDED_DIRS = {'.git', '.planning', '.runtime', '.vs', 'bin', 'obj', 'dist', 'node_modules',
                 'data', 'logs', 'extensions', 'testresults', '__pycache__'}
SECRET_MARKERS = re.compile(
    r'-----BEGIN (?:[A-Z ]+ )?PRIVATE KEY-----|'
    r'\b(?:gh[pousr]_[a-z0-9]{25,}|github_pat_[a-z0-9_]{30,}|sk-[a-z0-9_-]{20,}|'
    r'AKIA[a-z0-9]{16}|ASIA[a-z0-9]{16}|AIza[a-z0-9_-]{30,}|hf_[a-z0-9]{20,}|'
    r'xox[baprs]-[a-z0-9-]{15,}|eyJ[a-z0-9_-]+\.[a-z0-9_-]+\.[a-z0-9_-]+)\b|'
    r'https?://[^/:\s"\']+:[^/@\s"\']+@[^/\s"\']+|'
    r'\b[A-Z]:[/\\]+(?:Users|software)[/\\]+[^\\/"\'\s%<]+', re.I)
SECRET_ASSIGNMENTS = re.compile(
    r"""(?i)\b(?:password|api[_-]?key|access[_-]?token|client[_-]?secret)\b["']?\s*[:=]\s*["']([^"'\\\r\n]{8,})["']""")
TEST_VALUES = {'secret-key', 'fixture-key'}
TEST_URL_SHA256 = 'd7f67dd733205411c6e25c727184ee94511f58e6e5a1403130f9d74eb299c53f'


def public_source(path):
    relative = path.as_posix()
    if relative in BUNDLE_FILES:
        return True
    if relative in {'.gitignore', 'Directory.Build.props'}:
        return True
    return (len(path.parts) > 1 and path.parts[0] in SOURCE_ROOTS
            and not any(part.casefold() in EXCLUDED_DIRS or part.startswith('.') for part in path.parts[1:-1])
            and (relative in BUILD_CONFIGS or relative in IMAGE_ASSETS
                 or (not path.name.startswith('.') and path.suffix.lower() in TEXT_EXTENSIONS
                     and not re.search(r'(?i)(?:^settings|(?:^|[._-])(?:local|private|secrets?|credentials?))(?:[._-]|$)',
                                       path.name))))


def checked_file(snapshot, relative, record):
    actual = snapshot / relative
    if actual.resolve() != actual or not actual.is_file():
        raise ValueError(f'备份文件缺失或重定向：{relative}')
    payload = actual.read_bytes()
    if len(payload) != record['Size'] or hashlib.sha256(payload).hexdigest() != record['SHA256']:
        raise ValueError(f'备份文件校验失败：{relative}')
    return payload


def audit_content(relative, payload):
    signature = IMAGE_ASSETS.get(relative)
    if signature:
        if relative.endswith('.webp') and (payload[8:12] != b'WEBP' or int.from_bytes(payload[4:8], 'little') + 8 != len(payload)):
            raise ValueError(f'WebP 格式或长度异常：{relative}')
        if not payload.startswith(signature):
            raise ValueError(f'图标或图片格式异常：{relative}')
        return
    text = payload.decode('utf-8-sig')
    test_fixture = relative == 'ChuangJie.Launcher.Tests/AiTests.cs'
    matches = SECRET_MARKERS.finditer(text)
    if '\x00' in text or any(not test_fixture or hashlib.sha256(match[0].encode()).hexdigest() != TEST_URL_SHA256
                             for match in matches):
        raise ValueError(f'发现需要人工复核的敏感内容：{relative}')
    for match in SECRET_ASSIGNMENTS.finditer(text):
        if not test_fixture or match[1] not in TEST_VALUES:
            raise ValueError(f'发现需要人工复核的凭据赋值：{relative}')


def prepare_source(snapshot, version, *, project_root=None):
    entries = json.loads((snapshot / '备份校验.json').read_text(encoding='utf-8-sig'))
    records = {}
    for entry in entries:
        relative = PurePosixPath(entry['Path'].replace('\\', '/'))
        if (relative.is_absolute() or '..' in relative.parts or ':' in relative.as_posix()
                or relative in records):
            raise ValueError('备份清单路径无效或重复')
        records[relative] = entry
    files = {}
    for relative, entry in records.items():
        if relative.parts[0] == '源码' and public_source(PurePosixPath(*relative.parts[1:])):
            files[relative.as_posix()] = checked_file(snapshot, relative, entry)
    bundled = {'源码/' + path for path in BUNDLE_FILES}
    missing_bundle_files = bundled - files.keys()
    if missing_bundle_files:
        names = '、'.join(sorted(missing_bundle_files))
        raise ValueError(f'版本备份缺少启动器内置节点源码：{names}')
    bundle_prefix = '源码/bundles/ComfyUI-ChuangJie-Material-Image/'
    try:
        for relative in ('__init__.py', 'nodes.py'):
            ast.parse(files[bundle_prefix + relative].decode('utf-8-sig'))
        locale = json.loads(files[bundle_prefix + 'locales/zh/nodeDefs.json'])
    except (UnicodeError, SyntaxError, json.JSONDecodeError) as error:
        raise ValueError(f'启动器内置素材节点源码或中文定义格式无效：{error}') from error
    node_definition = locale.get('ChuangJieMaterialImage') if isinstance(locale, dict) else None
    if (not isinstance(node_definition, dict) or not isinstance(node_definition.get('inputs'), dict)
            or not isinstance(node_definition.get('outputs'), dict)):
        raise ValueError('启动器内置素材节点缺少有效的中文输入或输出定义')
    if not files[bundle_prefix + 'README.md'].strip():
        raise ValueError('启动器内置素材节点缺少源码说明')
    canonical = (Path(project_root).resolve() if project_root is not None else releases.ROOT.parents[1])
    canonical_node = canonical / '模块节点/创界素材图像节点开发/源码/ComfyUI-ChuangJie-Material-Image/nodes.py'
    bundle_node = '源码/bundles/ComfyUI-ChuangJie-Material-Image/nodes.py'
    if canonical_node.is_symlink():
        raise ValueError('素材图像节点权威源码路径重定向')
    if canonical_node.exists():
        if canonical_node.is_symlink() or canonical_node.resolve() != canonical_node:
            raise ValueError('素材图像节点权威源码路径重定向')
        bundled_digest = hashlib.sha256(files[bundle_node]).digest()
        canonical_digest = hashlib.sha256(canonical_node.read_bytes()).digest()
        if bundled_digest != canonical_digest:
            raise ValueError('启动器节点分发副本与模块权威源码 SHA-256 不一致')
    guide = PurePosixPath('成品/使用说明.md')
    files['文档/使用说明.md'] = checked_file(snapshot, guide, records[guide])
    app = ET.fromstring(files['源码/ChuangJie.Launcher.App/ChuangJie.Launcher.App.csproj'])
    frontend = json.loads(files['源码/frontend/package.json'])
    lock = json.loads(files['源码/frontend/package-lock.json'])
    if {app.findtext('.//Version'), frontend['version'], lock['version'], lock['packages']['']['version']} != {version}:
        raise ValueError('备份应用及前端的版本不一致')
    installer_manifest = PurePosixPath('成品/文件清单.json')
    manifest = json.loads(checked_file(snapshot, installer_manifest, records[installer_manifest]))
    installer_name = f'创界ComfyUI启动器-{version}-win-x64-安装程序.exe'
    installer_entry = records[PurePosixPath('成品') / installer_name]
    if (manifest['Version'] != version or manifest['Installer'] != {
            'Path': installer_name, 'Size': installer_entry['Size'], 'SHA256': installer_entry['SHA256']}):
        raise ValueError('备份中的安装器清单与版本不符')
    installer = releases.Installer(version, snapshot / '成品' / installer_name,
                                   installer_entry['Size'], installer_entry['SHA256'], '')
    if installer.path.resolve() != installer.path:
        raise ValueError('备份中的安装器路径重定向')
    with installer.path.open('rb') as stream:
        releases.check_stream(stream, installer)
    stem = releases.source_asset_name(version).removesuffix('.zip')
    zipped = io.BytesIO()
    with zipfile.ZipFile(zipped, 'w', compression=zipfile.ZIP_DEFLATED) as archive:
        for relative, payload in sorted(files.items()):
            audit_content(relative.removeprefix('源码/'), payload)
            item = zipfile.ZipInfo(stem + '/' + relative)
            archive.writestr(item, payload, compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
    with zipfile.ZipFile(zipped) as archive:
        if (set(archive.namelist()) != {stem + '/' + name for name in files}
                or any(archive.read(stem + '/' + name) != content for name, content in files.items())):
            raise ValueError('ZIP 解包内容与经校验的源码不符')
    return installer, zipped.getvalue(), len(files)


def publish_source(api, installer, payload, *, verify_only):
    repo = api.request('GET', '')
    if repo.get('full_name') != releases.REPO or repo.get('private') is not False:
        raise ValueError('目标仓库与指定公开仓库不符')
    ref = api.request('GET', '/git/ref/tags/' + installer.tag)
    releases.require_empty_commit(api, ref['object'])
    endpoint = '/releases/tags/' + installer.tag
    item = api.request('GET', endpoint)
    release_id = item.get('id')
    metadata = f'CHUANGJIE_UPDATE_V1|{installer.version}|{installer.asset_name}|{installer.size}|{installer.sha256}'
    if (type(release_id) is not int or release_id <= 0 or item.get('tag_name') != installer.tag
            or item.get('draft') is not False or item.get('prerelease') is not False
            or metadata not in (item.get('body') or '')):
        raise ValueError('目标 Release 不是对应版本的已发布安装器 Release')
    archive = releases.SourceArchive(installer.version, payload, '', 0)

    def check_assets():
        assets = releases.list_assets(api, release_id)
        installers = [asset for asset in assets if asset.get('name') == installer.asset_name]
        sources = [asset for asset in assets if asset.get('name') == archive.asset_name]
        if len(installers) != 1 or len(sources) > 1 or len(assets) != len(installers) + len(sources):
            raise ValueError('目标 Release 附件与预期不符')
        releases.require_matching_asset(installers[0], installer)
        for source in sources:
            releases.require_matching_asset(source, archive)
        return sources[0] if sources else None

    asset = check_assets()
    if asset is None and not verify_only:
        releases.require_matching_asset(api.upload_source(release_id, archive), archive)
        asset = check_assets()
    if asset is None:
        raise ValueError('远端缺少经核验的源码附件')
    current = api.request('GET', endpoint)
    if any(current.get(key) != item.get(key) for key in ('id', 'tag_name', 'body', 'draft', 'prerelease')):
        raise ValueError('发布期间 Release 的身份或内容已变化')
    if api.request('GET', '/git/ref/tags/' + installer.tag)['object'] != ref['object']:
        raise ValueError('发布期间 Release 标签已变化')
    return {'Release': f'{releases.REPOSITORY_URL}/releases/tag/{installer.tag}',
            'SourceAsset': archive.asset_name, 'Size': archive.size, 'SHA256': archive.sha256,
            'Installer': installer.asset_name, 'InstallerSHA256': installer.sha256}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('version')
    parser.add_argument('snapshot', help='版本备份目录名')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--publish', metavar='REVIEWED_SHA256')
    mode.add_argument('--verify', action='store_true')
    args = parser.parse_args()
    releases.version_tuple(args.version)
    if not re.fullmatch(r'\d{4}-\d\d-\d\d_\d\d-\d\d-\d\d_北京时间', args.snapshot):
        raise ValueError('请输入版本备份目录名')
    snapshot = BACKUPS / args.snapshot
    if snapshot.resolve() != snapshot or not snapshot.is_dir():
        raise ValueError('版本备份目录不存在或重定向')
    installer, payload, count = prepare_source(snapshot, args.version)
    digest = hashlib.sha256(payload).hexdigest()
    if args.publish and args.publish != digest:
        raise ValueError('重新生成的 ZIP 与审核 SHA-256 不符')
    destination = releases.ROOT / '文档/发布记录' / args.version
    name = releases.source_asset_name(args.version)
    if args.publish or args.verify:
        result = publish_source(releases.GitHubClient(releases.credentials()), installer, payload,
                                verify_only=args.verify)
        result.update(Snapshot=args.snapshot, Files=count)
        (destination / 'GitHub源码附件校验.json').write_text(
            json.dumps(result, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    else:
        path = destination / name
        if path.exists():
            if path.resolve() != path or path.read_bytes() != payload:
                raise ValueError('已有本地 ZIP 与审核内容不符')
        else:
            with path.open('xb') as output:
                output.write(payload)
        result = {'SourceAsset': name, 'Path': str(path), 'Files': count, 'Size': len(payload), 'SHA256': digest}
    print(json.dumps(result, ensure_ascii=False))


if __name__ == '__main__':
    try:
        main()
    except (ValueError, KeyError, OSError, releases.GitHubError) as error:
        sys.exit(f'源码发布已停止：{error}')
