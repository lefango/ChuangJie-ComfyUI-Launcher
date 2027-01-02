"""Publish the verified installer and its source snapshot to the existing repository.

Default: offline preview. --verify: remote reads only. --publish: release asset.
No repository creation, Git push, content writes, directory sync, or chunk uploads.
"""
import argparse
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET

REPO = 'lefango/ChuangJie-ComfyUI-Launcher'
REPOSITORY_URL = 'https://github.com/' + REPO
EMPTY_TREE = '4b825dc642cb6eb9a060e54bf8d69288fbee4904'
REPOSITORY_ROOT = Path(__file__).resolve().parents[1]
ROOT = REPOSITORY_ROOT.parent


def version_tuple(value):
    if not isinstance(value, str) or not re.fullmatch(r'(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)', value):
        raise ValueError('版本必须为正式的三段数字版本')
    return tuple(map(int, value.split('.')))


@dataclass(frozen=True)
class Installer:
    version: str
    path: Path
    size: int
    sha256: str
    notes: str

    @property
    def tag(self):
        return 'v' + self.version

    @property
    def asset_name(self):
        return f'ChuangJie-ComfyUI-Launcher-{self.version}-win-x64-Setup.exe'


@dataclass(frozen=True)
class SourceArchive:
    version: str
    payload: bytes
    snapshot: str
    files: int

    @property
    def asset_name(self):
        return source_asset_name(self.version)

    @property
    def size(self):
        return len(self.payload)

    @property
    def sha256(self):
        return hashlib.sha256(self.payload).hexdigest()


def release_body(plan):
    metadata = f'CHUANGJIE_UPDATE_V1|{plan.version}|{plan.asset_name}|{plan.size}|{plan.sha256}'
    return (plan.notes.rstrip() + '\n\n<details><summary>安装包校验信息</summary>\n\n'
            + metadata + '\n\n</details>')


def release_title(plan):
    return '创界 ComfyUI 启动器 ' + plan.version


def valid_release_body(body):
    match = re.search(
        r'<details><summary>安装包校验信息</summary>\s*CHUANGJIE_UPDATE_V1\|'
        r'(?P<version>(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*))\|'
        r'(?P<asset>[^|<>\s]+)\|(?P<size>[1-9]\d*)\|(?P<sha256>[0-9a-f]{64})\s*</details>', body or '')
    if not match:
        return False
    title = f'# 创界 ComfyUI 启动器 {match["version"]}'
    usage = re.search(r'(?ms)^## 软件用途\s*$(.*?)(?=^## |\Z)', body)
    changes = re.search(r'(?ms)^## 本次更新\s*$(.*?)(?=^## |\Z)', body)
    return (body.startswith(title) and usage is not None and usage[1].strip() and changes is not None and changes[1].strip()
            and match['asset'] == f"ChuangJie-ComfyUI-Launcher-{match['version']}-win-x64-Setup.exe"
            and version_tuple(match['version']) > (0, 0, 0))


def check_stream(stream, plan):
    stream.seek(0, 2)
    if stream.tell() != plan.size:
        raise ValueError('安装程序大小与清单不符')
    stream.seek(0)
    header = stream.read(64)
    if len(header) != 64 or header[:2] != b'MZ':
        raise ValueError('安装程序不是Windows EXE')
    stream.seek(int.from_bytes(header[60:64], 'little'))
    if stream.read(4) != b'PE\x00\x00':
        raise ValueError('安装程序缺少PE标识')
    stream.seek(0)
    actual = hashlib.file_digest(stream, 'sha256').hexdigest()
    if actual != plan.sha256:
        raise ValueError('安装程序SHA-256与清单不符')
    stream.seek(0)


def prepare_installer(root=ROOT):
    root = Path(root).resolve()
    source = REPOSITORY_ROOT if root == ROOT else root / '源码'
    props = source / 'Directory.Build.props'
    current = props.is_file()
    version_file = props if current else source / 'ChuangJie.Launcher.App/ChuangJie.Launcher.App.csproj'
    source_version = ET.parse(version_file).findtext('.//Version')
    version_tuple(source_version)
    product = root / '成品' / source_version if current else root / '成品'
    if product.is_symlink() or product.resolve() != product:
        raise ValueError('成品目录不能重定向到其他目录')
    manifest_file = product / '文件清单.json'
    if not manifest_file.is_file() or manifest_file.resolve() != manifest_file:
        raise ValueError('当前版本缺少有效的成品清单，请先构建安装程序')
    manifest = json.loads(manifest_file.read_text(encoding='utf-8-sig'))
    version = manifest['Version']
    version_tuple(version)
    if source_version != version:
        raise ValueError('成品版本与当前源码版本不符，请先构建最新安装程序')
    expected = (f'ChuangJie-ComfyUI-Launcher-{version}-win-x64-Setup.exe' if current else
                f'创界ComfyUI启动器-{version}-win-x64-安装程序.exe')
    info = manifest['Installer']
    if info['Path'] != expected:
        raise ValueError('只允许当前版本标准名称的EXE安装程序，禁止其他路径或文件')
    path = product / expected
    if path.is_symlink() or path.resolve() != path or not path.is_file():
        raise ValueError('安装程序必须是成品目录内的普通文件')
    exes = [p.name for p in product.iterdir() if p.suffix.lower() == '.exe']
    if exes != [expected]:
        raise ValueError('成品中存在多个EXE，无法确定唯一最新安装程序')
    if type(info['Size']) is not int or info['Size'] <= 0 or not re.fullmatch('[0-9a-f]{64}', info['SHA256']):
        raise ValueError('安装程序清单中的大小或SHA-256无效')
    notes_path = (source if current else root) / '文档/发布记录' / version / '发布说明.md'
    if notes_path.is_symlink() or not notes_path.is_file():
        raise ValueError('缺少本地审核的当前版本发布说明')
    notes = notes_path.read_text(encoding='utf-8-sig').strip()
    if not notes.startswith(f'# 创界 ComfyUI 启动器 {version}') or not all(
            section in notes and notes.split(section, 1)[1].strip().split('\n', 1)[0].strip()
            for section in ('## 软件用途', '## 本次更新')):
        raise ValueError('发布说明版本不符，或软件用途/本次更新内容为空')
    plan = Installer(version, path, info['Size'], info['SHA256'], notes)
    with path.open('rb') as stream:
        check_stream(stream, plan)
    return plan


def prepare_release_source(plan, root=ROOT):
    from publish_source_release import prepare_source

    if plan.path.name == plan.asset_name:
        from create_source_archive import audit_content, git_head_files, validate_versions
        import zipfile
        import io

        directory = plan.path.parent
        manifest = json.loads((directory / '文件清单.json').read_text(encoding='utf-8-sig'))
        archive = directory / source_asset_name(plan.version)
        if archive.resolve() != archive or not archive.is_file():
            raise ValueError('源码归档路径无效')
        payload = archive.read_bytes()
        if manifest['SourceArchive'] != {'Path': archive.name, 'Size': len(payload),
                                         'SHA256': hashlib.sha256(payload).hexdigest()}:
            raise ValueError('源码归档与成品清单不符')
        files, metadata = git_head_files(Path(__file__).resolve().parents[1])
        if manifest['SourceCommit'] != metadata['Commit']:
            raise ValueError('成品提交与当前源码提交不符')
        validate_versions(files, plan.version)
        with zipfile.ZipFile(io.BytesIO(payload)) as package:
            if len(package.namelist()) != len(files):
                raise ValueError('源码 ZIP 文件数与当前提交不符')
            for relative, data in files.items():
                audit_content(relative, data)
                if package.read(f'{archive.stem}/{relative}') != data:
                    raise ValueError(f'源码 ZIP 文件与当前提交不符：{relative}')
        return SourceArchive(plan.version, payload, metadata['Commit'], len(files))

    backups = Path(root).parent / '全部备份/创界启动器备份'
    for snapshot in sorted(backups.glob('*_北京时间'), reverse=True):
        manifest = snapshot / '成品/文件清单.json'
        if (not re.fullmatch(r'\d{4}-\d\d-\d\d_\d\d-\d\d-\d\d_北京时间', snapshot.name)
                or manifest.resolve() != manifest or not manifest.is_file()):
            continue
        info = json.loads(manifest.read_text(encoding='utf-8-sig'))
        if info.get('Version') != plan.version or info.get('Installer') != {
            'Path': plan.path.name, 'Size': plan.size, 'SHA256': plan.sha256,
        }:
            continue
        installer, payload, files = prepare_source(snapshot, plan.version)
        if (installer.size, installer.sha256) != (plan.size, plan.sha256):
            raise ValueError('源码版本备份与待发布安装程序不符')
        return SourceArchive(plan.version, payload, snapshot.name, files)
    raise ValueError('没有与当前安装器大小和 SHA-256 一致的版本备份，请先完成正式构建和备份')


class GitHubError(RuntimeError):
    def __init__(self, status):
        self.status = status
        super().__init__(f'GitHub HTTP {status}')


class GitHubClient:
    def __init__(self, token):
        import requests
        self.session = requests.Session()
        self.session.trust_env = False
        self.headers = {'Authorization': 'Bearer ' + token, 'Accept': 'application/vnd.github+json',
                        'User-Agent': 'ChuangJie-Installer-Only', 'X-GitHub-Api-Version': '2022-11-28'}

    @staticmethod
    def decode(response):
        if not response.ok:
            raise GitHubError(response.status_code)
        if response.status_code == 204 or not response.content:
            return {}
        return response.json()

    def request(self, method, path, payload=None):
        # The transport itself has no endpoint capable of uploading repository files.
        reads = r'(|/git/ref/(heads/[A-Za-z0-9._/-]+|tags/(v[0-9.]+|untagged-[0-9a-f]{20}))|/git/(commits|tags)/[0-9a-f]{40}|/releases/(latest|tags/v[0-9.]+)|/releases\?per_page=100&page=\d+|/releases/\d+/assets\?per_page=100&page=\d+|/releases/\d+)'
        allowed = method == 'GET' and re.fullmatch(reads, path)
        allowed = allowed or (method == 'POST' and path == '/releases')
        allowed = allowed or (method == 'PATCH' and re.fullmatch(r'/releases/\d+', path))
        allowed = allowed or (method == 'DELETE' and re.fullmatch(r'/releases/assets/\d+', path))
        allowed = allowed or (method == 'DELETE' and re.fullmatch(r'/releases/\d+', path))
        if not allowed:
            raise ValueError('发布接口禁止此操作；只允许固定仓库的Release操作')
        if method == 'POST':
            expected = {'tag_name', 'target_commitish', 'name', 'body', 'draft', 'prerelease'}
            if not isinstance(payload, dict) or set(payload) != expected or payload['draft'] is not True or payload['prerelease'] is not False:
                raise ValueError('仅允许创建待验证的安装程序Release草稿')
            if not re.fullmatch(r'[0-9a-f]{40}', payload['target_commitish']):
                raise ValueError('发布必须指定已验证的空树提交')
            version_tuple(payload['tag_name'].removeprefix('v'))
        if method == 'PATCH':
            if payload == {'draft': False, 'make_latest': 'true'}:
                pass
            elif not (isinstance(payload, dict) and set(payload) == {'body'} and valid_release_body(payload['body'])):
                raise ValueError('Release说明只能写入固定格式的EXE校验元数据，或在验证后公开Release')
        response = self.session.request(method, 'https://api.github.com/repos/' + REPO + path,
                                        headers=self.headers, json=payload, timeout=(20, 60), allow_redirects=False)
        return self.decode(response)

    def upload(self, release_id, plan):
        if type(release_id) is not int or release_id <= 0:
            raise ValueError('Release编号无效')
        # Rebuild the allowlist from the current local product, not caller-supplied paths.
        if plan != prepare_installer(ROOT):
            raise ValueError('拒绝上传不属于当前成品的文件')
        headers = dict(self.headers, **{'Content-Type': 'application/octet-stream', 'Content-Length': str(plan.size)})
        url = f'https://uploads.github.com/repos/{REPO}/releases/{release_id}/assets?name=' + urllib.parse.quote(plan.asset_name)
        with plan.path.open('rb') as stream:
            check_stream(stream, plan)
            env = dict(__import__('os').environ,
                        CJ_GITHUB_UPLOAD_TOKEN=self.headers['Authorization'].removeprefix('Bearer '),
                        CJ_GITHUB_UPLOAD_FILE=str(plan.path), CJ_GITHUB_UPLOAD_URL=url)
            upload_proxy = urllib.request.getproxies().get('https')
            if upload_proxy:
                env['HTTPS_PROXY'] = upload_proxy
                env['https_proxy'] = upload_proxy
            command = [
                'curl.exe', '--silent', '--show-error', '--fail-with-body', '--http1.1', '--ipv4',
                '--max-time', '45',
                '--variable', '%CJ_GITHUB_UPLOAD_TOKEN', '--expand-header', 'Authorization: Bearer {{CJ_GITHUB_UPLOAD_TOKEN}}',
                '--header', 'Accept: application/vnd.github+json', '--header', 'User-Agent: ChuangJie-Installer-Only',
                '--header', 'X-GitHub-Api-Version: 2022-11-28', '--header', 'Content-Type: application/octet-stream',
                '--header', 'Content-Length: ' + str(plan.size), '--header', 'Expect:',
                '--data-binary', '@' + str(plan.path),
                '--write-out', '\n%{http_code}', url,
            ]
            remote_assets_checked = False
            try:
                result = subprocess.run(command, capture_output=True, timeout=60, env=env)
            except subprocess.TimeoutExpired as error:
                curl_error = error.stderr.decode('utf-8', errors='replace')[-1000:] if error.stderr else ''
                curl_response = error.stdout.decode('utf-8', errors='replace')[-1000:] if error.stdout else ''
                existing = [asset for asset in list_assets(self, release_id) if asset.get('name') == plan.asset_name]
                remote_assets_checked = True
                if existing:
                    if len(existing) != 1:
                        raise ValueError('GitHub草稿中存在重复安装器附件')
                    if not remove_incomplete_asset(self, release_id, plan, existing[0]):
                        require_matching_asset(existing[0], plan)
                        return existing[0]
                elif not re.search(r'bytes sent:\s*0\b', curl_error, re.IGNORECASE):
                    raise RuntimeError(f'GitHub安装器上传状态不明确；curl错误：{curl_error}；HTTP响应：{curl_response}') from error
                # Continue after removing a matching incomplete placeholder, using the existing .NET stream.
                result = subprocess.CompletedProcess(command, 1, error.stdout or b'', error.stderr or b'')
        if result.returncode:
            existing = [] if remote_assets_checked else [
                asset for asset in list_assets(self, release_id) if asset.get('name') == plan.asset_name]
            if existing:
                if len(existing) != 1:
                    raise ValueError('GitHub草稿中存在重复安装器附件')
                if not remove_incomplete_asset(self, release_id, plan, existing[0]):
                    require_matching_asset(existing[0], plan)
                    return existing[0]
            result = upload_with_dotnet_fallback(env, result)
        try:
            body, status = result.stdout.rsplit(b'\n', 1)
            if status != b'201':
                raise ValueError('GitHub附件上传返回非创建状态')
            asset = json.loads(body)
            if remove_incomplete_asset(self, release_id, plan, asset):
                result = upload_with_dotnet_fallback(env, result)
                body, status = result.stdout.rsplit(b'\n', 1)
                if status != b'201':
                    raise ValueError('GitHub备用附件上传返回非创建状态')
                asset = json.loads(body)
                if remove_incomplete_asset(self, release_id, plan, asset):
                    raise RuntimeError('GitHub .NET 备用通道仍返回未完成的附件')
            return asset
        except (ValueError, json.JSONDecodeError) as error:
            raise RuntimeError('GitHub安装器上传响应无效') from error

    def upload_source(self, release_id, source):
        if type(release_id) is not int or release_id <= 0:
            raise ValueError('Release编号无效')
        url = f'https://uploads.github.com/repos/{REPO}/releases/{release_id}/assets'
        response = self.session.post(url + '?' + urllib.parse.urlencode({'name': source.asset_name}),
                                     headers={**self.headers, 'Content-Type': 'application/zip'},
                                     data=source.payload, timeout=(20, 120), allow_redirects=False)
        if response.status_code != 201:
            raise GitHubError(response.status_code)
        return self.decode(response)


def remove_incomplete_asset(api, release_id, plan, asset):
    if (asset.get('name') != plan.asset_name or asset.get('state') != 'starter'
            or asset.get('size') not in (0, plan.size) or asset.get('digest') is not None):
        return False
    asset_id = asset.get('id')
    if type(asset_id) is not int or asset_id <= 0:
        raise ValueError('GitHub未完成附件编号无效')
    api.request('DELETE', '/releases/assets/' + str(asset_id))
    return True


def upload_with_dotnet_fallback(env, curl_result):
    script = r"""
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Net.Http
$handler = [System.Net.Http.HttpClientHandler]::new()
$handler.AllowAutoRedirect = $false
$client = [System.Net.Http.HttpClient]::new($handler)
$client.Timeout = [TimeSpan]::FromMinutes(5)
$request = [System.Net.Http.HttpRequestMessage]::new([System.Net.Http.HttpMethod]::Post, $env:CJ_GITHUB_UPLOAD_URL)
$request.Headers.Authorization = [System.Net.Http.Headers.AuthenticationHeaderValue]::new('Bearer', $env:CJ_GITHUB_UPLOAD_TOKEN)
$request.Headers.Accept.ParseAdd('application/vnd.github+json')
$request.Headers.UserAgent.ParseAdd('ChuangJie-Installer-Only')
$request.Headers.Add('X-GitHub-Api-Version', '2022-11-28')
$request.Headers.ExpectContinue = $false
$stream = [System.IO.File]::OpenRead($env:CJ_GITHUB_UPLOAD_FILE)
$content = [System.Net.Http.StreamContent]::new($stream)
$content.Headers.ContentType = [System.Net.Http.Headers.MediaTypeHeaderValue]::Parse('application/octet-stream')
$content.Headers.ContentLength = $stream.Length
$request.Content = $content
try {
    $response = $client.SendAsync($request, [System.Net.Http.HttpCompletionOption]::ResponseHeadersRead).GetAwaiter().GetResult()
    [Console]::Out.WriteLine($response.Content.ReadAsStringAsync().GetAwaiter().GetResult())
    [Console]::Out.WriteLine([int]$response.StatusCode)
} catch {
    $exception = $_.Exception
    while ($exception) {
        [Console]::Error.WriteLine($exception.GetType().FullName + ': ' + $exception.Message)
        $exception = $exception.InnerException
    }
    exit 1
} finally {
    if ($response) { $response.Dispose() }
    $request.Dispose(); $client.Dispose(); $handler.Dispose(); $stream.Dispose()
}
"""
    fallback = subprocess.run(['powershell.exe', '-NoProfile', '-NonInteractive', '-Command', script],
                              capture_output=True, timeout=320, env=env)
    if fallback.returncode:
        curl_error = curl_result.stderr.decode('utf-8', errors='replace')[-1000:]
        curl_response = curl_result.stdout.decode('utf-8', errors='replace')[-1000:]
        dotnet_error = fallback.stderr.decode('utf-8', errors='replace')[-1000:]
        raise RuntimeError(
            f'GitHub安装器上传失败；curl退出码 {curl_result.returncode}，'
            f'curl错误：{curl_error}；HTTP响应：{curl_response}；.NET错误：{dotnet_error}')
    return fallback


def optional_get(api, path):
    try:
        return api.request('GET', path)
    except GitHubError as error:
        if error.status != 404:
            raise
        return None


def require_empty_commit(api, obj):
    for _ in range(8):
        if obj['type'] == 'commit':
            sha = obj['sha']
            commit = api.request('GET', '/git/commits/' + sha)
            if commit['tree']['sha'] != EMPTY_TREE:
                raise ValueError('仓库或发布标签含文件；为防止自动归档带入资料，已停止发布')
            return sha
        if obj['type'] != 'tag':
            break
        obj = api.request('GET', '/git/tags/' + obj['sha'])['object']
    raise ValueError('无法确认发布标签对应空树提交')


def list_assets(api, release_id):
    assets = []
    for page in range(1, 101):
        batch = api.request('GET', f'/releases/{release_id}/assets?per_page=100&page={page}')
        assets.extend(batch)
        if len(batch) < 100:
            return assets
    raise ValueError('Release附件数量异常')


def require_matching_asset(asset, plan):
    if (asset.get('name') != plan.asset_name or asset.get('state') != 'uploaded'
            or asset.get('size') != plan.size or asset.get('digest') != 'sha256:' + plan.sha256):
        raise ValueError('远端附件未完整上传或名称/大小/SHA-256不符；停止，不覆盖已有附件')


def source_asset_name(version):
    version_tuple(version)
    return f'ChuangJie-ComfyUI-Launcher-{version}-Source.zip'


def list_installer_assets(api, item, plan):
    assets = list_assets(api, item['id'])
    if item.get('draft') or len(assets) != 2:
        return assets
    installer = [asset for asset in assets if asset.get('name') == plan.asset_name]
    source = [asset for asset in assets if asset.get('name') == source_asset_name(plan.version)]
    if len(installer) == len(source) == 1:
        archive = source[0]
        if (archive.get('state') == 'uploaded' and type(archive.get('size')) is int
                and archive['size'] > 0 and re.fullmatch(r'sha256:[0-9a-f]{64}', archive.get('digest') or '')):
            return installer
    return assets


def find_release(api, tag):
    item = optional_get(api, '/releases/tags/' + tag)
    if item is not None:
        return item
    # Drafts may not be available through the by-tag endpoint until published.
    # Search the authenticated release list before creating anything.
    matches = []
    for page in range(1, 101):
        batch = api.request('GET', f'/releases?per_page=100&page={page}')
        matches.extend(item for item in batch if item.get('tag_name') == tag)
        if len(matches) > 1:
            raise ValueError('同版本存在多个Release，停止以避免重复发布')
        if len(batch) < 100:
            return matches[0] if matches else None
    raise ValueError('Release列表数量异常')


def remove_malformed_untagged_release(api, item, plan):
    tag = item.get('tag_name', '')
    if (not re.fullmatch(r'untagged-[0-9a-f]{20}', tag) or item.get('draft')
            or item.get('prerelease') or item.get('name') != release_title(plan)):
        raise ValueError('远端最新Release标签无效；不符合本次误上传特征，拒绝删除')
    body = item.get('body', '')
    metadata = re.findall(
        r'CHUANGJIE_UPDATE_V1\|([^|\s]+)\|([^|\s]+)\|([1-9]\d*)\|([0-9a-f]{64})', body)
    if (len(metadata) != 1 or metadata[0][:3] != (plan.version, plan.asset_name, str(plan.size))
            or metadata[0][3] == plan.sha256):
        raise ValueError('远端Release校验信息与本次误上传特征不符，拒绝删除')
    assets = list_assets(api, item['id'])
    expected_bad_name = f'ComfyUI.-{plan.version}-win-x64-.exe'
    if (len(assets) != 1 or assets[0].get('name') != expected_bad_name
            or assets[0].get('state') != 'uploaded' or assets[0].get('size') != plan.size
            or assets[0].get('digest') != 'sha256:' + plan.sha256):
        raise ValueError('远端Release附件与本次误上传特征不符，拒绝删除')
    ref = optional_get(api, '/git/ref/tags/' + urllib.parse.quote(tag, safe=''))
    if ref is None:
        raise ValueError('错误Release对应标签不可核验，拒绝删除')
    require_empty_commit(api, ref['object'])
    api.request('DELETE', '/releases/' + str(item['id']))


def publish(plan, api, verify_only=False, *, source=None):
    if source is not None and source.version != plan.version:
        raise ValueError('源码包与安装程序版本不符')
    repo = api.request('GET', '')
    if repo.get('full_name') != REPO or repo.get('private') is not False:
        raise ValueError('仅允许已有的指定公开仓库；不会新建仓库')
    main = api.request('GET', '/git/ref/heads/' + urllib.parse.quote(repo['default_branch'], safe='/'))
    target = require_empty_commit(api, main['object'])
    latest = optional_get(api, '/releases/latest')
    if latest and not re.fullmatch(r'v(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)', latest['tag_name']):
        if verify_only:
            raise ValueError('远端最新Release标签无效；只读核验不会删除Release')
        remove_malformed_untagged_release(api, latest, plan)
        latest = optional_get(api, '/releases/latest')
    if latest and version_tuple(latest['tag_name'].removeprefix('v')) > version_tuple(plan.version):
        raise ValueError('远端已有更高版本，拒绝上传旧安装程序')
    tag = optional_get(api, '/git/ref/tags/' + plan.tag)
    if tag:
        require_empty_commit(api, tag['object'])
    item = find_release(api, plan.tag)
    if item is None:
        if verify_only:
            raise ValueError('此版本尚未发布；只读验证不会新建Release')
        item = api.request('POST', '/releases', {'tag_name': plan.tag, 'target_commitish': target,
                           'name': release_title(plan),
                           'body': release_body(plan), 'draft': True, 'prerelease': False})
    if item.get('tag_name') != plan.tag or item.get('prerelease'):
        raise ValueError('远端Release身份不符')
    if item.get('draft'):
        if verify_only:
            raise ValueError('Release仍是草稿')
        draft_target = item.get('target_commitish', '')
        if not re.fullmatch('[0-9a-f]{40}', draft_target):
            raise ValueError('草稿未固定到已校验的提交，停止发布')
        require_empty_commit(api, {'type': 'commit', 'sha': draft_target})
    source_asset = None
    if source is None:
        assets = list_installer_assets(api, item, plan)
    else:
        assets = list_assets(api, item['id'])
        source_assets = [asset for asset in assets if asset.get('name') == source.asset_name]
        assets = [asset for asset in assets if asset.get('name') != source.asset_name]
        if len(source_assets) > 1 or any(asset.get('name') != plan.asset_name for asset in assets):
            raise ValueError('Release存在其他附件或重复源码包')
        if source_assets:
            source_asset = source_assets[0]
            if not (item.get('draft') and source_asset.get('state') == 'starter'
                    and source_asset.get('size') in (0, source.size) and source_asset.get('digest') is None):
                require_matching_asset(source_asset, source)
        if not item.get('draft'):
            metadata = f'CHUANGJIE_UPDATE_V1|{plan.version}|{plan.asset_name}|{plan.size}|{plan.sha256}'
            if len(assets) != 1 or metadata not in (item.get('body') or '').splitlines():
                raise ValueError('已发布的Release缺少匹配的安装器或校验信息')
    if len(assets) > 1:
        if (not item.get('draft') or not all(
                asset.get('state') == 'starter' and asset.get('size') == plan.size
                and asset.get('digest') is None for asset in assets)):
            raise ValueError('Release存在已完成或无法确认的附件；停止发布，不自动删除未知文件')
        for asset in assets:
            api.request('DELETE', '/releases/assets/' + str(asset['id']))
        assets = []
    if len(assets) > 1 or (assets and assets[0].get('name') != plan.asset_name):
        raise ValueError('Release存在其他附件；停止发布，不自动删除未知文件')
    if assets and assets[0].get('state') != 'uploaded':
        asset = assets[0]
        if (verify_only or not item.get('draft') or asset.get('state') != 'starter'
                or asset.get('size') != plan.size or asset.get('digest') is not None):
            raise ValueError('Release附件未完成上传；仅可在草稿中恢复匹配本地文件的 starter 占位')
        api.request('DELETE', '/releases/assets/' + str(asset['id']))
        assets = []
    if item.get('draft') and item.get('body') != release_body(plan):
        api.request('PATCH', '/releases/' + str(item['id']), {'body': release_body(plan)})
    if assets:
        require_matching_asset(assets[0], plan)
    else:
        if verify_only:
            raise ValueError('远端缺少EXE；只读验证不会上传')
        require_matching_asset(api.upload(item['id'], plan), plan)
    if source is None:
        assets = list_installer_assets(api, item, plan)
        if len(assets) != 1:
            raise ValueError('发布附件未完成或与本地校验值不匹配')
        require_matching_asset(assets[0], plan)
    else:
        if source_asset is None and verify_only:
            raise ValueError('远端缺少源码ZIP；只读验证不会上传')
        if source_asset and source_asset.get('state') == 'starter':
            api.request('DELETE', '/releases/assets/' + str(source_asset['id']))
            source_asset = None
        if source_asset is None:
            require_matching_asset(api.upload_source(item['id'], source), source)
        assets = list_assets(api, item['id'])
        expected = {plan.asset_name: plan, source.asset_name: source}
        if len(assets) != 2 or {asset.get('name') for asset in assets} != set(expected):
            raise ValueError('安装程序和源码 ZIP 须在同一 Release 校验通过')
        for asset in assets:
            require_matching_asset(asset, expected[asset['name']])
    if item.get('draft'):
        api.request('PATCH', '/releases/' + str(item['id']), {'draft': False, 'make_latest': 'true'})
    return {'Repository': REPOSITORY_URL, 'Version': plan.version,
            'Release': f'{REPOSITORY_URL}/releases/tag/{plan.tag}',
            'Assets': [{'Name': asset['name'], 'Size': asset['size'],
                        'SHA256': asset['digest'].removeprefix('sha256:')} for asset in assets],
            'SourceUploaded': source is not None}


def credentials():
    result = subprocess.run(['git', 'credential', 'fill'], input='protocol=https\nhost=github.com\n\n',
                            text=True, capture_output=True, timeout=25)
    values = dict(line.split('=', 1) for line in result.stdout.splitlines() if '=' in line)
    if result.returncode or not values.get('password'):
        raise ValueError('未找到GitHub凭据；不会打印凭据或调用浏览器')
    return values['password']


def main(argv=None):
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8')
        sys.stderr.reconfigure(encoding='utf-8')
    parser = argparse.ArgumentParser(description='向已有仓库发布已校验的最新版本成品；默认离线预览')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--publish', action='store_true', help='上传并发布经过校验的安装程序和源码 ZIP')
    mode.add_argument('--verify', action='store_true', help='只读核验当前版本远端附件与空树标签')
    args = parser.parse_args(argv)
    plan = prepare_installer()
    source = prepare_release_source(plan)
    if not (args.publish or args.verify):
        print(json.dumps({'Mode': 'preview', 'Repository': REPO, 'Version': plan.version,
                          'UploadFiles': [plan.asset_name, source.asset_name], 'LocalFile': str(plan.path),
                          'Size': plan.size, 'SHA256': plan.sha256,
                          'Source': {'Snapshot': source.snapshot, 'Files': source.files,
                                     'Size': source.size, 'SHA256': source.sha256},
                          'ReleaseTitle': release_title(plan), 'ReleaseBody': release_body(plan)}, ensure_ascii=False))
        return 0
    api = GitHubClient(credentials())
    if args.publish:
        publish(plan, api, source=source)
    summary = publish(plan, api, verify_only=True, source=source)
    summary['SourceSnapshot'] = source.snapshot
    dest = REPOSITORY_ROOT / '文档/发布记录' / plan.version
    dest.mkdir(parents=True, exist_ok=True)
    (dest / 'GitHub发布校验.json').write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding='utf-8')
    print(json.dumps(summary, ensure_ascii=False))
    return 0


if __name__ == '__main__':
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    try:
        raise SystemExit(main())
    except (ValueError, KeyError, OSError, RuntimeError, GitHubError) as error:
        print('发布已停止：' + str(error), file=sys.stderr)
        raise SystemExit(1)
