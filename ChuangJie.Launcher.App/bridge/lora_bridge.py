"""One UTF-8 JSON request per process. Only the selected installed LoRA service is used."""
import base64
from contextlib import redirect_stdout
import importlib
import importlib.util
import ipaddress
import json
import os
from pathlib import Path
import re
import socket
import sqlite3
import subprocess
import sys
import types
import threading
from contextlib import contextmanager

sys.dont_write_bytecode = True
MAX_REQUEST = 12 * 1024 * 1024
READS = {'describe', 'library', 'previews', 'cover', 'preset-read', 'apply', 'sync'}
WRITES = {'prepare-folder', 'lora', 'category', 'covers', 'preset', 'delete', 'delete-empty-category',
          'delete-lora-file', 'relink', 'organize', 'organize-preview'}


class BridgeError(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


def reject(code, message):
    raise BridgeError(code, message)


def absolute(value, base=None):
    if not isinstance(value, str) or not value or '\0' in value:
        reject('INVALID', '路径必须是非空字符串')
    path = Path(value)
    if not path.is_absolute():
        if base is None:
            reject('INVALID', 'comfyPath 必须是绝对路径')
        path = base/path
    return path.resolve()


def load_file(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def package(name, path):
    module = types.ModuleType(name)
    module.__path__ = [str(path)]
    sys.modules[name] = module
    return module


def load_paths(request):
    comfy = absolute(request.get('comfyPath'))
    if not all((comfy/name).is_file() for name in ('main.py', 'folder_paths.py', 'comfy/cli_args.py')):
        reject('ENVIRONMENT_MISMATCH', '所选路径不是可识别的 ComfyUI 环境')
    os.chdir(comfy)
    sys.path.insert(0, str(comfy))
    # A namespace shell skips comfy/__init__.py; only its lightweight CLI parser runs.
    # Rechecking paths under the environment lock reparses the CLI in this same
    # process. Preserve the namespace's cached lightweight child modules (notably
    # comfy.options); replacing only the parent breaks Python's import cache.
    shell = sys.modules.get('comfy')
    if shell is None or getattr(shell, '__path__', None) != [str(comfy/'comfy')]:
        shell = package('comfy', comfy/'comfy')
    cli = load_file('comfy.cli_args', comfy/'comfy/cli_args.py')
    shell.cli_args = cli
    extra = request.get('extraArguments', [])
    if not isinstance(extra, list) or any(not isinstance(x, str) or '\0' in x for x in extra):
        reject('INVALID', 'extraArguments 必须是启动参数字符串数组')
    arguments = list(extra)
    for field, flag in [('userDirectory', '--user-directory'), ('extraModelPaths', '--extra-model-paths-config')]:
        value = request.get(field)
        if value:
            values = value if isinstance(value, list) and field == 'extraModelPaths' else [value]
            arguments.extend([flag, *(str(absolute(x, comfy)) for x in values)])
    # Reject conflicting representations rather than silently pick one user/library.
    for flag in ('--base-directory', '--models-directory', '--user-directory', '--output-directory'):
        if sum(x == flag or x.startswith(flag+'=') for x in arguments) > 1:
            reject('ENVIRONMENT_MISMATCH', '重复路径启动参数：'+flag)
    try:
        args = cli.parser.parse_args(arguments)
    except SystemExit as exc:
        reject('INVALID_ARGUMENTS', '启动参数与所选 ComfyUI 版本不匹配：'+str(exc))
    cli.args = args
    paths = load_file('folder_paths', comfy/'folder_paths.py')
    default_config = comfy/'extra_model_paths.yaml'
    configs = ([str(default_config)] if default_config.is_file() else [])
    for group in getattr(args, 'extra_model_paths_config', None) or []:
        configs.extend(group if isinstance(group, list) else [group])
    if configs:
        config_module = load_file('_cj_extra_config', comfy/'utils/extra_config.py')
        for config in configs:
            path = absolute(config, comfy)
            config_module.load_extra_path_config(str(path))
            if path.name == 'chuangjie_extra_model_paths.yaml' and path.parent.name == 'mods':
                paths._launcher_mods = path.parent.resolve()
    output = getattr(args, 'output_directory', None)
    # Mirror main.apply_custom_paths: output/loras is also a real registered root.
    if callable(getattr(paths, 'get_output_directory', None)):
        output = absolute(output, comfy) if output else Path(paths.get_output_directory())
        paths.add_model_folder_path('loras', str(output/'loras'))
    if getattr(args, 'user_directory', None):
        paths.set_user_directory(str(absolute(args.user_directory, comfy)))
    return comfy, paths, args


def load_service(paths, args):
    found = []
    for root in paths.get_folder_paths('custom_nodes'):
        for relative in ('ComfyUI-ChuangJie-Integrated-Console/lora',
                         'ComfyUI-ChuangJie/modules/unified/lora'):
            candidate = Path(root)/relative
            provider = relative.split('/')[0]
            if getattr(args, 'disable_all_custom_nodes', False) and provider not in (getattr(args, 'whitelist_custom_nodes', []) or []):
                continue
            if all((candidate/(name+'.py')).is_file() for name in ('service', 'storage', 'catalog', 'filesystem', 'core')):
                if candidate.resolve() not in found:
                    found.append(candidate.resolve())
    if len(found) != 1:
        reject('AMBIGUOUS_SERVICE' if found else 'SERVICE_MISSING', '必须且只能安装一个启用的创界共享 LoRA 服务')
    path = found[0]
    package('_cj_lora_bridge_service', path)
    return path, lambda name: importlib.import_module('_cj_lora_bridge_service.'+name)


def legacy_identity(paths, user, comfy, service_path):
    if not isinstance(user, str) or not user or user.startswith('__') or any(x in user for x in ('/', '\\', ':', '..')):
        reject('INVALID', '无效用户')
    directory = Path(paths.get_user_directory()).resolve()
    roots = list(dict.fromkeys(str(Path(p).resolve()) for p in paths.get_folder_paths('loras')))
    if not roots or any(a != b and Path(a).is_relative_to(Path(b)) for a in roots for b in roots):
        reject('ENVIRONMENT_MISMATCH', 'LoRA 根目录缺失或嵌套')
    return {'protocol':1, 'comfyPath':str(comfy), 'userDirectory':str(directory), 'userId':user,
        'libraryPath':str(directory/user/'unified-model-loader-test/loras'), 'roots':roots,
        'servicePath':str(service_path), 'environmentLockPath':str(comfy/'.chuangjie-lora-environment.lock'),
        'capabilities':{'crossProcessLock':False, 'offlineProofRequired':True,
                        'stableCategoryIdRequired':True, 'requestReceipts':False}}


def readonly_store(store_type, root):
    """Use old installed Store operations without calling its writable constructor."""
    class ReadOnlyStore(store_type):
        def __init__(self):
            self.root = Path(root)
            self.path = self.root/'library.sqlite3'
            self.lock = threading.RLock()
            self._local = threading.local()
            self.readonly = True

        @contextmanager
        def connect(self):
            with self.lock:
                if self.path.exists():
                    db = sqlite3.connect(self.path.resolve().as_uri()+'?mode=ro', uri=True, timeout=15)
                else:
                    db = sqlite3.connect(':memory:')
                    db.execute('CREATE TABLE records (kind TEXT, id TEXT, revision INTEGER NOT NULL, body TEXT NOT NULL, PRIMARY KEY(kind,id))')
                try:
                    version = db.execute('PRAGMA user_version').fetchone()[0]
                    if version not in (0, 1):
                        reject('SERVICE_UPGRADE_REQUIRED', '资料库版本高于当前服务，请升级')
                    db.execute('PRAGMA query_only=ON')
                    db.execute('BEGIN')
                    yield db
                finally:
                    db.close()
    return ReadOnlyStore()


def windows_python_processes():
    script = "$ErrorActionPreference='Stop'; [Console]::OutputEncoding=[Text.UTF8Encoding]::new(); @(Get-CimInstance Win32_Process -Filter \"Name LIKE 'python%'\" | Select-Object ProcessId,ParentProcessId,Name,CommandLine,ExecutablePath) | ConvertTo-Json -Compress"
    try:
        proc = subprocess.run(['powershell.exe', '-NoProfile', '-NonInteractive', '-Command', script],
            capture_output=True, timeout=15, creationflags=subprocess.CREATE_NO_WINDOW)
        if proc.returncode:
            reject('OFFLINE_UNPROVEN', '无法读取系统进程，离线写入已拒绝')
        rows = json.loads(proc.stdout.decode('utf-8-sig') or '[]')
        return [rows] if isinstance(rows, dict) else rows or []
    except (OSError, ValueError, subprocess.TimeoutExpired) as exc:
        reject('OFFLINE_UNPROVEN', '系统进程核对失败：'+str(exc))


def verified_parent(parent, bridge_file=__file__):
    if parent == os.getppid():
        return True
    if os.name != 'nt':
        return False
    rows = {row['ProcessId']:row for row in windows_python_processes()}
    cursor = os.getppid()
    script = str(Path(bridge_file).resolve()).replace('\\', '/').casefold()
    for _ in range(4):
        row = rows.get(cursor)
        if not row or not row.get('ExecutablePath'):
            return False
        command = (row.get('CommandLine') or '').replace('\\', '/').casefold()
        if not re.fullmatch(r'python(?:w|[0-9.]*)?\.exe', Path(row['ExecutablePath']).name, re.IGNORECASE) or script not in command:
            return False
        cursor = row.get('ParentProcessId')
        if cursor == parent:
            return True
    return False


def check_processes(comfy):
    """Fail closed when Python main.py cannot be attributed, including before listen."""
    if os.name == 'nt':
        try:
            rows = windows_python_processes()
            for row in rows or []:
                if row['ProcessId'] == os.getpid():
                    continue
                command = row.get('CommandLine')
                if not command:
                    reject('OFFLINE_UNPROVEN', '有无法核对启动参数的 Python 进程，请保留草稿')
                normalized = command.replace('\\', '/').casefold()
                if re.search(r'(?:^|\s)-m\s+["\']?main(?:[\s"\']|$)', normalized):
                    reject('OFFLINE_UNPROVEN', '存在 python -m main 进程但无法核对工作目录，拒绝离线写入')
                if re.search(r'(?:^|[\s"/])main\.py(?:[\s"]|$)', normalized):
                    if str(comfy).replace('\\', '/').casefold() in normalized:
                        reject('SERVER_RUNNING', '同一 ComfyUI 环境存在主进程（可能正在启动或使用其他端口）')
                    # Absolute other environments are attributable. Bare main.py is not.
                    if re.search(r'(?:^|\s)["\']?main\.py(?:[\s"\']|$)', normalized):
                        reject('OFFLINE_UNPROVEN', '存在 main.py 进程但无法确认工作目录，拒绝离线写入')
        except (OSError, ValueError, subprocess.TimeoutExpired) as exc:
            reject('OFFLINE_UNPROVEN', '系统进程核对失败：'+str(exc))
    elif Path('/proc').is_dir():
        for entry in Path('/proc').iterdir():
            if not entry.name.isdigit() or int(entry.name) == os.getpid():
                continue
            try:
                command = (entry/'cmdline').read_bytes().decode().split('\0')
                if not command or not re.search(r'python', Path(command[0]).name):
                    continue
                if '-m' in command and command[command.index('-m')+1:][:1] == ['main']:
                    if ((entry/'cwd').resolve()/'main.py').resolve() == comfy/'main.py':
                        reject('SERVER_RUNNING', '同一 ComfyUI 环境存在模块主进程')
                for arg in command[1:]:
                    if Path(arg).name != 'main.py':
                        continue
                    main = Path(arg) if Path(arg).is_absolute() else (entry/'cwd').resolve()/arg
                    if main.resolve() == comfy/'main.py':
                        reject('SERVER_RUNNING', '同一 ComfyUI 环境存在主进程')
            except FileNotFoundError:
                continue
            except (OSError, UnicodeError):
                reject('OFFLINE_UNPROVEN', '无法完整核对系统进程，拒绝离线写入')
    else:
        reject('OFFLINE_UNPROVEN', '此系统暂不支持可靠的离线进程核对')


def check_stopped(request, comfy, bridge_file=None):
    proof = request.get('offlineProof')
    if not isinstance(proof, dict) or type(proof.get('parentPid')) is not int or proof.get('state') != 'stopped' or proof.get('launchesBlocked') is not True or not verified_parent(proof['parentPid'], bridge_file or __file__):
        reject('OFFLINE_UNPROVEN', '父进程须证明环境已停止并在本次调用期间阻止启动；草稿仍保留')
    check_processes(comfy)
    host, port = request.get('host', '127.0.0.1'), request.get('port', 8188)
    if type(port) is not int or not 1 <= port <= 65535:
        reject('INVALID', 'port 必须是 1 至 65535 的整数')
    try:
        address = ipaddress.ip_address(host)
    except ValueError:
        reject('INVALID', 'host 必须是本机 IP 地址')
    if not (address.is_loopback or address.is_unspecified):
        try:
            with socket.socket(socket.AF_INET6 if address.version == 6 else socket.AF_INET) as local_probe:
                local_probe.bind((host, 0))
        except OSError:
            reject('OFFLINE_UNPROVEN', 'host 不是可核对的本机接口，拒绝离线写入')
    # Binding detects listeners even if HTTP is broken; test both address families.
    for family, local in [(socket.AF_INET, '0.0.0.0'), (socket.AF_INET6, '::')]:
        try:
            with socket.socket(family) as probe:
                if family == socket.AF_INET6:
                    probe.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 1)
                if os.name == 'nt':
                    probe.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
                probe.bind((local, port))
        except OSError as exc:
            import errno
            if exc.errno in (errno.EAFNOSUPPORT, errno.EADDRNOTAVAIL):
                continue
            reject('SERVER_RUNNING', '目标端口被监听或无法证明空闲，离线写入已拒绝')


def check_expected_identity(request, identity, label='LoRA'):
    # Optional for legacy direct callers; the launcher binds every non-describe
    # call, including library reads that can turn into journal recovery writes.
    expected = request.get('expectedIdentity')
    if expected is None:
        return
    if not isinstance(expected, dict):
        reject('ENVIRONMENT_MISMATCH', '预期资料库身份格式无效，未写入')
    for field in ('comfyPath', 'userDirectory', 'userId', 'libraryPath'):
        a, b = expected.get(field), identity.get(field)
        if not isinstance(a, str) or not a or not isinstance(b, str) or not b:
            reject('ENVIRONMENT_MISMATCH', '资料库身份字段缺失，未写入')
        if (a if field == 'userId' else os.path.normcase(a)) != (b if field == 'userId' else os.path.normcase(b)):
            reject('ENVIRONMENT_MISMATCH', '资料库位置已变化，未写入；请重新读取并核对草稿')
    roots, actual = expected.get('roots'), identity.get('roots')
    if (not isinstance(roots, list) or not roots or any(not isinstance(x, str) or not x for x in roots)
            or [os.path.normcase(x) for x in roots] != [os.path.normcase(x) for x in actual]):
        reject('ENVIRONMENT_MISMATCH', label+' 根目录已变化，未写入；请重新读取并核对草稿')


def execute(request):
    if not isinstance(request, dict):
        reject('INVALID', '请求必须是 JSON 对象')
    operation = request.get('operation')
    if not isinstance(operation, str) or operation not in READS | WRITES:
        reject('INVALID_OPERATION', '不支持的操作（不允许执行命令或打开任意路径）')
    body = request.get('body') or {}
    if not isinstance(body, dict):
        reject('INVALID', 'body 必须是 JSON 对象')
    comfy, paths, args = load_paths(request)
    service_path, module = load_service(paths, args)
    upgraded = all((service_path/(name+'.py')).is_file() for name in ('identity', 'process_lock'))
    identity = (module('identity').describe(paths, request.get('userId', 'default'), comfy, service_path)
                if upgraded else legacy_identity(paths, request.get('userId', 'default'), comfy, service_path))
    if operation == 'describe':
        return identity
    check_expected_identity(request, identity)
    pending = operation == 'library' and any(json.loads(p.read_text(encoding='utf-8')).get('status') == 'applying'
        for p in (Path(identity['libraryPath'])/'migrations').glob('*/journal.json'))
    writable = operation in WRITES or pending
    if pending and (not upgraded or not request.get('offlineProof')):
        reject('RECOVERY_REQUIRED', '资料库有未完成事务；请在停止环境并提供停机证明后刷新，或等待 ComfyUI 队列空闲通过在线刷新恢复。')
    if writable and not upgraded:
        reject('SERVICE_UPGRADE_REQUIRED', '请升级所选环境的创界共享 LoRA 服务后再编辑；当前服务仅允许只读访问')
    if operation in ('category', 'preset') and not body.get('id'):
        reject('INVALID', '创建分类/预设必须提供稳定的客户端 id，响应不明时不得自动重试')
    if writable:
        lock = module('process_lock').FileLock(identity['environmentLockPath'])
        try:
            lock.acquire(timeout=0)
        except TimeoutError:
            reject('SERVER_RUNNING', '环境正在启动、运行或提交资料，请保留草稿')
        try:
            # Loading configuration and waiting for a competing launcher can take
            # time. Resolve it again while holding the environment lease, before
            # constructing a writable Store or allowing recovery to touch files.
            locked_comfy, paths, args = load_paths(request)
            service_path, module = load_service(paths, args)
            identity = module('identity').describe(paths, request.get('userId', 'default'), locked_comfy, service_path)
            if os.path.normcase(str(locked_comfy)) != os.path.normcase(str(comfy)):
                reject('ENVIRONMENT_MISMATCH', '环境目录已变化，未写入')
            check_expected_identity(request, identity)
            try:
                check_stopped(request, comfy)
            except BridgeError as exc:
                if pending:
                    reject('RECOVERY_REQUIRED', '未完成事务不能在停机证明不足时恢复；请等待 ComfyUI 队列空闲后在线刷新。'+str(exc))
                raise
            return dispatch(module, paths, identity, operation, body, request, True)
        finally:
            lock.release()
    return dispatch(module, paths, identity, operation, body, request, False)


def dispatch(module, paths, identity, operation, body, request, writable):
    store_type = module('storage').Store
    if writable:
        store = store_type(identity['libraryPath'])
    elif identity['capabilities']['crossProcessLock']:
        store = store_type(identity['libraryPath'], readonly=True)
    else:
        store = readonly_store(store_type, identity['libraryPath'])
    service = module('service').Service(store, module('catalog').Catalog(paths), lambda: writable)
    shared = getattr(paths, '_launcher_mods', None)
    if shared and operation in ('category', 'prepare-folder'):
        root = shared/'loras'
        fs = service.filesystem
        roots = fs.roots()
        if root not in roots:
            reject('ENVIRONMENT_MISMATCH', '共享 LoRA 目录未注册')
        fs.roots = lambda: [root, *(p for p in roots if p != root)]
        if operation == 'prepare-folder':
            ident = body.get('category')
            with fs.transaction() as (tx, db):
                categories = store.list('category')
                parts = fs.category_parts(ident, categories) if ident else []
                if parts and not root.joinpath(*parts).exists():
                    fs.ensure_categories(tx, root, categories, ident)
            return {'parts': parts}
    if operation == 'library':
        query = request.get('query') or {}
        if not isinstance(query, dict):
            reject('INVALID', 'query 必须是 JSON 对象')
        if shared and query.get('scope', 'lora') == 'lora' and service.filesystem:
            categories = store.list('category')
            folders = {'/'.join(service.filesystem.category_parts(c['id'], categories)).casefold(): c['id']
                       for c in categories if c['scope'] == 'lora'}
            if folders:
                # Enrich the read-only result before the plugin filters and paginates.
                original = store.list
                def with_manual_files(kind):
                    rows = original(kind)
                    if kind != 'lora':
                        return rows
                    saved = {item['file'] for item in rows}
                    for name in service.catalog.scan(True):
                        if name not in saved:
                            for parent in Path(name).parents:
                                ident = folders.get(parent.as_posix().casefold())
                                if ident:
                                    rows.append(dict(file=name, id=name, name=Path(name).stem,
                                        categories=[ident], notes='', trigger='', strength_model=1.0,
                                        strength_clip=1.0, revision=0, cover=None))
                                    break
                    return rows
                store.list = with_manual_files
        return service.library(query.get('scope', 'lora'), query.get('category', ''),
            query.get('q', ''), int(query.get('offset', 0)), int(query.get('limit', 48)),
            query.get('refresh') in (True, 1, '1'))
    if operation == 'covers':
        data = body.get('data')
        if not isinstance(data, str) or len(data) > 11200000:
            reject('INVALID', '封面 data 必须是最多 8 MB 图片的 base64')
        with store.lock:
            return service.upload(base64.b64decode(data, validate=True))
    if operation == 'cover':
        key = store._cover(body.get('key'))
        if not key:
            reject('INVALID', '缺少封面 key')
        data = (store.root/'covers'/key).read_bytes()
        return {'data': base64.b64encode(data).decode('ascii'), 'mime': 'image/png'}
    return service.dispatch(operation, body)


def main():
    for stream in (sys.stdin, sys.stdout, sys.stderr):
        if hasattr(stream, 'reconfigure'):
            stream.reconfigure(encoding='utf-8')
    try:
        data = sys.stdin.buffer.read(MAX_REQUEST+1)
        if len(data) > MAX_REQUEST:
            reject('INVALID', '请求过大')
        request = json.loads(data.decode('utf-8-sig'))
        with redirect_stdout(sys.stderr):
            result = execute(request)
        response = {'ok': True, 'result': result}
    except Exception as exc:
        code = getattr(exc, 'code', None) or {'Conflict':'CONFLICT', 'Missing':'NOT_FOUND',
            'Invalid':'INVALID', 'TimeoutError':'BUSY', 'OperationalError':'STORAGE_ERROR'}.get(type(exc).__name__, 'BRIDGE_ERROR')
        response = {'ok': False, 'error': str(exc), 'code': code}
    except SystemExit:
        response = {'ok': False, 'error': '所选环境启动配置无法解析', 'code':'INVALID_ARGUMENTS'}
    print(json.dumps(response, ensure_ascii=False, allow_nan=False), flush=True)


if __name__ == '__main__':
    main()
