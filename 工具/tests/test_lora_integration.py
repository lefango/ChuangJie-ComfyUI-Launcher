"""Opt-in real ComfyUI/bridge acceptance; all writes stay in a new owned run.

Run with the existing isolated host Python and --run. No mocked Service,
folder_paths, filesystem transactions, prompt queue or bridge implementation.
"""
import argparse
import base64
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import time
import traceback
import urllib.error
import urllib.parse
import urllib.request
import uuid

SOURCE = Path(__file__).resolve().parents[2]
PROJECT = SOURCE.parents[1]
CONSOLE = PROJECT / '模块节点/创界集成控制台节点开发/源码/ComfyUI-ChuangJie-Integrated-Console'
LORA = PROJECT / '模块节点/创界LoRA管理器节点开发/源码/ComfyUI-ChuangJie-LoRA-Manager'
BRIDGE = SOURCE / 'ChuangJie.Launcher.App/bridge/lora_bridge.py'
PREFIX = '/cj-unified-loader-test/v1/loras'
DEFAULT_EVIDENCE = PROJECT / '创界comfyui启动器/文档/验证/2026-12-07-LoRA联动'
HIDDEN = subprocess.CREATE_NO_WINDOW if os.name == 'nt' else 0
ENV = dict(os.environ, PYTHONDONTWRITEBYTECODE='1', PYTHONUTF8='1', PYTHONIOENCODING='utf-8')
OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def check(condition, detail):
    if not condition:
        raise AssertionError(detail)


def snapshot(root):
    return {p.relative_to(root).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in root.rglob('*') if p.is_file()}


class Host:
    def __init__(self, suite, name):
        self.suite = suite
        self.root = suite.runtime / name / 'ComfyUI'
        self.root.parent.mkdir(parents=True)
        def ignore(directory, names):
            skipped = set(shutil.ignore_patterns('.git', '__pycache__', '*.pyc', '.venv')(directory, names))
            if Path(directory) == suite.comfy:
                skipped.update(set(names) & {'models', 'user', 'input', 'output', 'temp', 'custom_nodes', 'extra_model_paths.yaml'})
            return skipped
        shutil.copytree(suite.comfy, self.root, ignore=ignore)
        for folder in ('models/loras', 'user', 'output', 'input', 'temp', 'custom_nodes'):
            (self.root / folder).mkdir(parents=True, exist_ok=True)
        if suite.official_plugin_driver:
            (self.root / '.cj-official-plugin-acceptance').write_text('isolated acceptance only', encoding='utf-8')
            result = subprocess.run(['dotnet', str(suite.official_plugin_driver), str(self.root), suite.official_commit],
                                    capture_output=True, encoding='utf-8', errors='replace', timeout=180, creationflags=HIDDEN)
            (self.root.parent / 'official-plugin-driver.log').write_text(result.stdout + result.stderr, encoding='utf-8')
            check(result.returncode == 0, result.stdout + result.stderr)
            suite.events.append({'officialPluginUpdate': json.loads((self.root / 'official-plugin-update.json').read_text())})
        else:
            for source in (CONSOLE, LORA):
                shutil.copytree(source, self.root / 'custom_nodes' / source.name,
                                ignore=shutil.ignore_patterns('.git', '__pycache__', '*.pyc', 'tests', 'scripts'))
        fixtures = self.root / 'custom_nodes/CJLauncherIntegrationFixture'
        fixtures.mkdir()
        text = (LORA / 'tests/real_fixture_nodes.py').read_text(encoding='utf-8')
        # The reusable fixture forcibly replaces LoRA roots; remove that fixture
        # override so production folder_paths/main define the identity unchanged.
        text = '\n'.join(line for line in text.splitlines()
                         if not line.startswith("folder_paths.folder_names_and_paths['loras']="))
        text += '''
import time
class CJAcceptanceWait:
    @classmethod
    def INPUT_TYPES(cls): return {'required': {'seconds': ('INT', {'default': 8})}}
    RETURN_TYPES = ()
    OUTPUT_NODE = True
    FUNCTION = 'run'
    CATEGORY = 'acceptance'
    def run(self, seconds):
        time.sleep(seconds)
        return {'ui': {'text': ['finished']}}
NODE_CLASS_MAPPINGS['CJAcceptanceWait'] = CJAcceptanceWait
'''
        (fixtures / '__init__.py').write_text(text, encoding='utf-8')
        (self.root / 'user/users.json').write_text(json.dumps({'default': 'default', 'second': 'second'}), encoding='utf-8')
        import torch
        from safetensors.torch import save_file
        weights = {}
        for prefix in ('diffusion_model.test', 'text_encoders.test'):
            weights[prefix + '.lora_up.weight'] = torch.ones((2, 1))
            weights[prefix + '.lora_down.weight'] = torch.ones((1, 2))
        save_file(weights, str(self.root / 'models/loras/original.safetensors'))
        (self.root / 'models/loras/original.json').write_text('{"acceptance":true}', encoding='utf-8')
        (self.root / 'models/loras/original.txt').write_text('original sidecar', encoding='utf-8')
        self.original_hash = hashlib.sha256((self.root / 'models/loras/original.safetensors').read_bytes()).hexdigest()
        with socket.socket() as sock:
            sock.bind(('127.0.0.1', 0))
            self.port = sock.getsockname()[1]
        self.process = None
        self.generation = 0
        self.arguments = ['--base-directory', str(self.root), '--user-directory', str(self.root / 'user'),
                          '--output-directory', str(self.root / 'output'), '--input-directory', str(self.root / 'input'),
                          '--temp-directory', str(self.root / 'temp'), '--multi-user']

    def bridge(self, operation, body=None, user='default', success=True, **extra):
        request = dict(comfyPath=str(self.root), userId=user, port=self.port, host='127.0.0.1',
                       extraModelPaths='', extraArguments=list(self.arguments),
                       operation=operation, body=body or {}, query={'limit': 200, 'refresh': '1'},
                       offlineProof={'parentPid': os.getpid(), 'state': 'stopped', 'launchesBlocked': True})
        request.update(extra)
        result = subprocess.run([sys.executable, '-B', str(BRIDGE)], input=json.dumps(request, ensure_ascii=False),
                                encoding='utf-8', capture_output=True, timeout=60, env=ENV,
                                cwd=self.root, creationflags=HIDDEN)
        check(bool(result.stdout.strip()), {'stderr': result.stderr, 'exit': result.returncode})
        response = json.loads(result.stdout.strip().splitlines()[-1])
        self.suite.events.append({'transport': 'bridge', 'host': str(self.root), 'user': user,
                                  'operation': operation, 'response': response, 'exit': result.returncode,
                                  'bridgeSha256': hashlib.sha256(BRIDGE.read_bytes()).hexdigest()})
        if success:
            check(response.get('ok') is True, response)
            check(result.returncode == 0, result.stderr)
            return response['result']
        return response

    def http(self, path, body=None, user='default', status=200, raw=False, extra_headers=None):
        data = None if body is None else (body if isinstance(body, bytes) else json.dumps(body).encode('utf-8'))
        headers = {'Content-Type': 'application/octet-stream' if isinstance(body, bytes) else 'application/json',
                   'comfy-user': user}
        headers.update(extra_headers or {})
        request = urllib.request.Request(f'http://127.0.0.1:{self.port}' + path, data=data, headers=headers)
        try:
            with OPENER.open(request, timeout=40) as response:
                code, payload = response.status, response.read()
        except urllib.error.HTTPError as error:
            code, payload = error.code, error.read()
        value = payload if raw else json.loads(payload)
        self.suite.events.append({'transport': 'http', 'host': str(self.root), 'user': user, 'path': path,
                                  'status': code, 'response': {'sha256': hashlib.sha256(value).hexdigest()} if raw else value})
        check(code == status, {'path': path, 'expected': status, 'status': code, 'response': str(value)[:1500]})
        return value

    def library(self, user='default', online=False):
        if online:
            return self.http(PREFIX + '/library?limit=200&refresh=1', user=user)
        return self.bridge('library', user=user)

    def start(self):
        check(self.process is None, 'host already owned')
        self.generation += 1
        log = self.root.parent / f'server-{self.generation}.log'
        args = [sys.executable, '-B', '-u', str(self.root / 'main.py'), *self.arguments,
                '--listen', '127.0.0.1', '--port', str(self.port), '--cpu', '--disable-auto-launch',
                '--disable-assets', '--disable-partner-nodes', '--disable-all-custom-nodes',
                '--whitelist-custom-nodes', *(['ComfyUI-ChuangJie'] if self.suite.official_plugin_driver else [CONSOLE.name, LORA.name]), 'CJLauncherIntegrationFixture']
        with log.open('wb') as output:
            self.process = subprocess.Popen(args, cwd=self.root, env=ENV, stdout=output,
                                            stderr=subprocess.STDOUT, creationflags=HIDDEN)
        self.suite.events.append({'startedPid': self.process.pid, 'args': args, 'log': str(log)})
        deadline = time.monotonic() + 120
        while time.monotonic() < deadline:
            check(self.process.poll() is None, f'ComfyUI exited; inspect {log}')
            try:
                self.http('/system_stats')
                self.http('/object_info/ChuangJieLoRAManager')
                self.http(PREFIX + '/status')
                return
            except (OSError, AssertionError, ValueError):
                time.sleep(1)
        raise TimeoutError(str(log))

    def stop(self):
        if self.process is not None:
            pid = self.process.pid
            if self.process.poll() is None:
                self.process.terminate()
                try:
                    self.process.wait(timeout=15)
                except subprocess.TimeoutExpired:
                    self.process.kill()
                    self.process.wait(timeout=10)
            self.suite.events.append({'stoppedOwnedPid': pid, 'exit': self.process.returncode})
            self.process = None

    def item(self, online=False):
        items = self.library(online=online)['items']
        present = [item for item in items if not item.get('missing')]
        check(len(present) == 1, items)
        return present[0]

    def model_files(self):
        return snapshot(self.root / 'models/loras')


class Acceptance:
    def __init__(self, args):
        self.comfy = args.comfy.resolve()
        token = datetime.now().strftime('%Y%m%d-%H%M%S') + '-' + uuid.uuid4().hex[:6]
        self.runtime = SOURCE / '.runtime/lora-launcher-20261207' / token
        self.runtime.mkdir(parents=True, exist_ok=False)
        self.evidence = args.evidence.resolve()
        self.evidence.mkdir(parents=True, exist_ok=True)
        self.events, self.cases, self.hosts = [], [], []
        self.official_plugin_driver = args.official_plugin_driver.resolve() if args.official_plugin_driver else None
        self.official_commit = args.official_commit
        check(not self.official_plugin_driver or self.official_commit, 'exact reviewed published commit is required')

    def case(self, name, fn):
        print('RUN', name, flush=True)
        start = time.monotonic()
        try:
            detail = fn()
            result = {'name': name, 'status': 'PASS', 'detail': detail}
        except Exception as exc:
            result = {'name': name, 'status': 'FAIL', 'detail': str(exc), 'traceback': traceback.format_exc()}
        result['seconds'] = round(time.monotonic() - start, 3)
        self.cases.append(result)
        print(result['status'], name, str(result['detail'])[:500], flush=True)
        self.write()
        return result['status'] == 'PASS'

    def write(self):
        result = {'runtime': str(self.runtime), 'python': sys.executable, 'sourceComfy': str(self.comfy),
                  'bridge': str(BRIDGE), 'command': subprocess.list2cmdline([sys.executable, *sys.argv]),
                  'cases': self.cases, 'events': self.events,
                  'limitations': ['No screen/browser interaction; launcher UI and Classic/Nodes2.0 not inspected.',
                                  'CPU tiny genuine LoRA fixtures; no GPU/image-generation acceptance.',
                                  'Only bridge subprocess and shared HTTP API tested; C# transport not invoked.']}
        report_name = getattr(self, 'report_name', 'results-' + self.runtime.name + '.json')
        (self.evidence / report_name).write_text(
            json.dumps(result, ensure_ascii=False, indent=2), encoding='utf-8')

    @classmethod
    def resume(cls, args):
        """Continue our stopped fixture after an external fail-closed process guard.

        Never retries a mutation: reads the committed winner first and begins a
        new explicit case. Original failed report and source snapshots survive.
        """
        previous = json.loads(args.resume.read_text(encoding='utf-8-sig'))
        runtime = Path(previous['runtime']).resolve()
        allowed = (SOURCE / '.runtime/lora-launcher-20261207').resolve()
        check(runtime.parent == allowed and runtime.name.startswith('20261207-'), 'not an owned acceptance run')
        prepared = previous['cases'][0]
        check(prepared['name'] == 'prepare_real_isolated_comfy' and prepared['status'] == 'PASS', 'missing prepared fixture')
        check(any(c['name'] == 'offline_metadata_cover_persistence' and c['status'] == 'PASS'
                  for c in previous['cases']), 'offline fixture not verified')
        obj = cls.__new__(cls)
        obj.runtime, obj.comfy, obj.evidence = runtime, Path(previous['sourceComfy']), args.evidence.resolve()
        obj.evidence.mkdir(parents=True, exist_ok=True)
        obj.events, obj.cases, obj.hosts = [], [], []
        obj.official_plugin_driver = args.official_plugin_driver.resolve() if args.official_plugin_driver else None
        obj.official_commit = args.official_commit
        check(bool(obj.official_plugin_driver) == bool(prepared['detail'].get('officialPlugin')), 'resume plugin mode mismatch')
        obj.resumed = True
        obj.report_name = 'results-' + runtime.name + '-resumed-' + datetime.now().strftime('%H%M%S') + '.json'
        for index, name in enumerate(('env-a', 'env-b')):
            host = Host.__new__(Host)
            host.suite, host.root = obj, runtime / name / 'ComfyUI'
            check(host.root.resolve() == host.root and str(host.root) == prepared['detail']['roots'][index], 'fixture root mismatch')
            host.port, host.process = prepared['detail']['ports'][index], None
            host.generation = max([int(p.stem.split('-')[1]) for p in host.root.parent.glob('server-*.log')] or [0])
            with socket.socket() as sock:
                check(sock.connect_ex(('127.0.0.1', host.port)) != 0, 'fixture still listening; refusing resume')
            import psutil
            for proc in psutil.process_iter(['cmdline']):
                try:
                    command = proc.info['cmdline'] or []
                    check(str(host.root / 'main.py') not in command, 'fixture main process still running')
                except (psutil.NoSuchProcess, psutil.AccessDenied):
                    continue
            host.arguments = ['--base-directory', str(host.root), '--user-directory', str(host.root / 'user'),
                              '--output-directory', str(host.root / 'output'), '--input-directory', str(host.root / 'input'),
                              '--temp-directory', str(host.root / 'temp'), '--multi-user']
            installed = host.root / 'custom_nodes' / ('ComfyUI-ChuangJie/modules/unified/lora' if obj.official_plugin_driver else CONSOLE.name + '/lora')
            for path in (CONSOLE / 'lora').glob('*.py'):
                check((installed / path.name).read_bytes().replace(b'\r\n', b'\n') == path.read_bytes().replace(b'\r\n', b'\n'), 'production changed: ' + path.name)
            weights = list((host.root / 'models/loras').rglob('*.safetensors'))
            check(len(weights) == 1, 'unexpected acceptance weights')
            host.original_hash = hashlib.sha256(weights[0].read_bytes()).hexdigest()
            obj.hosts.append(host)
        obj.a, obj.b = obj.hosts
        obj.identity = obj.a.bridge('describe')
        check(all(Path(root).is_relative_to(runtime) for root in obj.identity['roots']), 'external roots forbidden')
        library = obj.a.library()
        obj.category = next(c for c in library['categories'] if c['id'] == 'integration-category')
        obj.child = next(c for c in library['categories'] if c['id'] == 'integration-child')
        obj.saved = obj.a.item()
        check(obj.saved['notes'] == '离线备注', 'resume requires untouched offline fixture')
        obj.cover = obj.saved['cover']
        obj.cover_bytes = base64.b64decode(obj.a.bridge('cover', {'key': obj.cover})['data'])
        obj.events.append({'resumedFrom': str(args.resume.resolve()), 'readsCommittedWinnerBeforeNewCase': True,
                           'installedServiceSha256': snapshot(obj.a.root / 'custom_nodes' / ('ComfyUI-ChuangJie/modules/unified/lora' if obj.official_plugin_driver else CONSOLE.name + '/lora'))})
        return obj

    def prepare(self):
        check(BRIDGE.is_file(), 'bridge implementation not yet present')
        for name in ('env-a', 'env-b'):
            host = Host(self, name)
            self.hosts.append(host)
        self.a, self.b = self.hosts
        return {'roots': [str(h.root) for h in self.hosts], 'ports': [h.port for h in self.hosts],
                'officialPlugin': bool(self.official_plugin_driver),
                'installedSharedServiceSha256': [snapshot(h.root / 'custom_nodes' / ('ComfyUI-ChuangJie/modules/unified/lora' if self.official_plugin_driver else CONSOLE.name + '/lora')) for h in self.hosts]}

    def offline(self):
        a = self.a
        self.identity = a.bridge('describe')
        from PIL import Image
        image = io.BytesIO()
        Image.new('RGB', (12, 9), (47, 113, 177)).save(image, format='PNG')
        self.cover = a.bridge('covers', {'data': base64.b64encode(image.getvalue()).decode()})['cover']
        self.category = a.bridge('category', dict(id='integration-category', name='验收分类', scope='lora', revision=0, cover=self.cover))
        self.child = a.bridge('category', dict(id='integration-child', name='验收子分类', parent=self.category['id'], scope='lora', revision=0, cover=self.cover))
        self.saved = a.bridge('lora', dict(file='original.safetensors', name='验收模型', categories=[self.child['id']],
                                          trigger='触发词\n第二行', notes='离线备注', cover=self.cover, revision=0))
        folder = (a.root / 'models/loras' / self.saved['file']).parent
        check((folder / 'original.json').read_text() == '{"acceptance":true}', 'JSON sidecar')
        check((folder / 'original.txt').read_text() == 'original sidecar', 'TXT sidecar')
        check((folder / '触发词.txt').read_text(encoding='utf-8') == '触发词\n第二行', 'trigger TXT')
        check((folder / '备注.txt').read_text(encoding='utf-8') == '离线备注', 'notes TXT')
        check((folder / 'cover.png').is_file(), 'model cover')
        check((a.root / 'models/loras/验收分类/cover.png').is_file(), 'category cover')
        check((a.root / 'models/loras/验收分类/验收子分类/cover.png').is_file(), 'child cover')
        check(a.item()['file'] == self.saved['file'], 'fresh bridge process persistence')
        self.cover_bytes = base64.b64decode(a.bridge('cover', {'key': self.cover})['data'])
        check((folder / 'cover.png').read_bytes() == self.cover_bytes, 'cover bytes')
        return {'identity': self.identity, 'file': self.saved['file'], 'freshProcessesPersisted': True}

    def offline_concurrency(self):
        a = self.a
        body = dict(self.category)
        # Stable category ID with same revision: exactly one process may commit.
        def write(note):
            return a.bridge('category', dict(body, name=note), success=False)
        with ThreadPoolExecutor(max_workers=2) as pool:
            responses = list(pool.map(write, ['并发分类甲', '并发分类乙']))
        check(sum(r.get('ok') is True for r in responses) == 1, responses)
        failures = [r for r in responses if not r.get('ok')]
        check(failures[0].get('code') in ('CONFLICT', 'SERVER_RUNNING'), responses)
        winner = next(r['result'] for r in responses if r.get('ok'))
        stale = a.bridge('category', dict(body, name='不应覆盖并发获胜者'), success=False)
        check(stale.get('code') == 'CONFLICT', stale)
        actual = next(c for c in a.library()['categories'] if c['id'] == body['id'])
        check(actual['name'] == winner['name'] and actual['revision'] == winner['revision'], actual)
        self.category = winner
        self.saved = a.item()
        self.assert_model(a, self.saved)
        return {'concurrent': responses, 'staleRevisionRejected': stale, 'winnerPreserved': actual}

    def assert_model(self, host, item):
        file = host.root / 'models/loras' / item['file']
        check(file.is_file(), f'missing {file}')
        check(hashlib.sha256(file.read_bytes()).hexdigest() == host.original_hash, 'weight changed')
        folder = file.parent
        check((folder / 'original.json').is_file() and (folder / 'original.txt').is_file(), 'sidecars missing')
        check((folder / '触发词.txt').read_text(encoding='utf-8') == item['trigger'], 'trigger differs')
        check((folder / '备注.txt').read_text(encoding='utf-8') == item['notes'], 'notes differs')
        check((folder / 'cover.png').read_bytes() == self.cover_bytes, 'cover differs')

    def online(self):
        a = self.a
        a.start()
        online_id = a.http(PREFIX + '/identity')
        for key in ('comfyPath', 'userDirectory', 'userId', 'libraryPath', 'roots'):
            check(online_id[key] == self.identity[key], {'key': key, 'online': online_id[key], 'offline': self.identity[key]})
        check(a.item(online=True)['notes'] == '离线备注', 'HTTP did not read offline DB')
        check(a.http(PREFIX + '/covers/' + self.cover, raw=True) == self.cover_bytes, 'HTTP cover differs')
        old = a.item(online=True)
        updated = a.http(PREFIX + '/lora', dict(old, notes='在线返回桥接', name='在线改名'))
        self.assert_model(a, updated)
        conflict = a.http(PREFIX + '/lora', dict(old, notes='不应覆盖'), status=409)
        check(a.item(online=True)['notes'] == '在线返回桥接', 'stale write clobbered winner')
        a.stop()
        check(a.item()['notes'] == '在线返回桥接', 'offline cannot see online commit')
        self.saved = a.item()
        a.start()
        self.online_identity = a.http(PREFIX + '/identity')
        check(a.item(online=True)['notes'] == '在线返回桥接', 'host restart did not persist')
        return {'identity': online_id, 'conflict': conflict, 'restarted': True}

    def isolation(self):
        a, b = self.a, self.b
        second = a.library(user='second', online=True)
        check(not second['categories'], 'category leaked across user')
        check(all(i.get('notes', '') == '' for i in second['items']), 'metadata leaked across user')
        # User libraries isolate metadata; physical LoRA roots are shared by ComfyUI design.
        second_id = a.http(PREFIX + '/identity', user='second')
        check(second_id['libraryPath'] != self.identity['libraryPath'], 'same user library')
        a.http(PREFIX + '/category', dict(id='second-user-category', name='第二用户分类', scope='lora', revision=0), user='second')
        check(all(c['id'] != 'second-user-category' for c in a.library(online=True)['categories']), 'second user write leaked')
        a.stop()
        check(any(c['id'] == 'second-user-category' for c in a.library(user='second')['categories']), 'second user HTTP write invisible offline')
        check(all(c['id'] != 'second-user-category' for c in a.library()['categories']), 'offline second user metadata leaked')
        a.start()
        other = b.library()
        check(not other['categories'] and other['items'][0]['notes'] == '', 'environment data leaked')
        b.start()
        check(not b.library(online=True)['categories'], 'online environment data leaked')
        check(b.http(PREFIX + '/identity')['libraryPath'] != self.identity['libraryPath'], 'same environment DB')
        b.stop()
        return {'secondUser': second_id, 'physicalRootsSharedBetweenUsers': True, 'environmentIndependent': True}

    def identity_guard(self):
        a, b = self.a, self.b
        identity = a.http(PREFIX + '/identity')
        check(bool(identity.get('instanceId')), 'HTTP identity lacks process instanceId')
        headers = {'X-CJ-LoRA-Identity': base64.b64encode(json.dumps(identity).encode('utf-8')).decode('ascii')}
        b.start()
        before = snapshot(b.root / 'user')
        try:
            response = b.http(PREFIX + '/category', dict(id='wrong-port-category', name='不得写到环境B', scope='lora', revision=0),
                              status=409, extra_headers=headers)
            check(snapshot(b.root / 'user') == before, 'wrong-port request changed B user data')
        finally:
            b.stop()
        a.stop()
        a.start()
        check(a.http(PREFIX + '/identity')['instanceId'] != identity['instanceId'], 'instanceId unchanged after restart')
        before = a.model_files()
        stale = a.http(PREFIX + '/category', dict(id='stale-instance-category', name='过期实例禁止写入', scope='lora', revision=0),
                       status=409, extra_headers=headers)
        check(a.model_files() == before, 'stale instance changed model files')
        check(all(c['id'] != 'stale-instance-category' for c in a.library(online=True)['categories']), 'stale instance committed')
        fresh = a.http(PREFIX + '/identity')
        fresh_headers = {'X-CJ-LoRA-Identity': base64.b64encode(json.dumps(fresh).encode('utf-8')).decode('ascii')}
        item = a.item(online=True)
        saved = a.http(PREFIX + '/lora', dict(item, notes='身份匹配后保存'), extra_headers=fresh_headers)
        self.assert_model(a, saved)
        return {'wrongEnvironmentRejected': response, 'staleInstanceRejected': stale, 'freshIdentityCommitted': True}

    def rejected_moves(self):
        a = self.a
        before = a.item(online=True)
        hashes = a.model_files()
        a.http(PREFIX + '/lora', dict(before, name='非法:名称'), status=400)
        check(a.model_files() == hashes, 'illegal name changed files')
        check(a.item(online=True) == before, 'illegal name changed metadata')
        if os.name == 'nt':
            import ctypes
            from ctypes import wintypes
            kernel = ctypes.WinDLL('kernel32', use_last_error=True)
            kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID,
                                          wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
            kernel.CreateFileW.restype = wintypes.HANDLE
            kernel.CloseHandle.argtypes = [wintypes.HANDLE]
            weight = a.root / 'models/loras' / before['file']
            handle = kernel.CreateFileW(str(weight), 0x80000000, 1, None, 3, 0x80, None)
            check(handle != wintypes.HANDLE(-1).value, f'CreateFileW failed: {ctypes.get_last_error()}')
            try:
                locked = a.http(PREFIX + '/lora', dict(before, name='文件占用必须回滚'), status=409)
            finally:
                kernel.CloseHandle(handle)
            check(a.model_files() == hashes, 'OS sharing violation failed to restore files')
            check(a.item(online=True) == before, 'OS sharing violation changed database')
            self.suite_locked_failure = locked
        target = (a.root / 'models/loras' / before['file']).parent.parent / '冲突目标'
        target.mkdir()
        (target / 'preserve.txt').write_text('unique conflict fixture', encoding='utf-8')
        hashes = a.model_files()
        a.http(PREFIX + '/lora', dict(before, name='冲突目标'), status=409)
        check(a.model_files() == hashes, 'target conflict changed files')
        check(a.item(online=True) == before, 'target conflict changed metadata')
        child = a.http(PREFIX + '/category', dict(self.child, name='在线子分类'))
        current = a.item(online=True)
        check('在线子分类' in current['file'], current)
        self.assert_model(a, current)
        self.child, self.saved = child, current
        return {'illegalAndExistingTargetPreserved': True, 'categoryRenameMovedAttachments': current['file'],
                'actualWindowsSharingViolation': getattr(self, 'suite_locked_failure', None)}

    def busy(self):
        a = self.a
        prompt = {'1': {'class_type': 'CJAcceptanceWait', 'inputs': {'seconds': 8}}}
        ident = a.http('/prompt', {'prompt': prompt})['prompt_id']
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            queue = a.http('/queue')
            if queue.get('queue_running') or queue.get('queue_pending'):
                break
            time.sleep(.1)
        check(queue.get('queue_running') or queue.get('queue_pending'), 'could not observe busy queue')
        item = a.item(online=True)
        hashes = a.model_files()
        response = a.http(PREFIX + '/lora', dict(item, name='队列忙不应改名'), status=409)
        check(a.model_files() == hashes, 'busy move changed files')
        check(a.item(online=True) == item, 'busy write changed metadata')
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            history = a.http('/history/' + ident)
            if ident in history:
                check(history[ident]['status']['status_str'] == 'success', history)
                return {'observedQueue': queue, 'rejection': response, 'actualPromptId': ident}
            time.sleep(.25)
        raise TimeoutError('busy fixture did not complete')

    def old_workflow(self):
        a = self.a
        def prompt(file):
            state = json.dumps({'version': 2, 'assets': [], 'entries': [dict(id=file, on=True, model=1, clip=1)]})
            return {'prompt': {'1': {'class_type': 'LoRARealFixture', 'inputs': {}},
                               '2': {'class_type': 'ChuangJieLoRAManager', 'inputs': {'model': ['1', 0], 'clip': ['1', 1], 'state': state}},
                               '3': {'class_type': 'LoRARealSink', 'inputs': {'model': ['2', 0], 'clip': ['2', 1]}}}}
        rejected = a.http('/prompt', prompt('original.safetensors'), status=400)
        check('original.safetensors' in json.dumps(rejected), rejected)
        current = a.item(online=True)
        ident = a.http('/prompt', prompt(current['file']))['prompt_id']
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            history = a.http('/history/' + ident)
            if ident in history:
                row = history[ident]
                check(row['status']['status_str'] == 'success', row)
                value = row['outputs']['3']['real_lora_result'][0]
                check(value['model']['matrix'][0][0] == 1 and value['clip']['matrix'][0][0] == 1, value)
                return {'compatibility': 'KNOWN_INCOMPATIBLE', 'oldPathRejected': rejected,
                        'newPathActuallyExecuted': current['file'], 'tinyWeightsResult': value}
            time.sleep(.25)
        raise TimeoutError('native LoRA prompt')

    def run(self):
        try:
            resumed = getattr(self, 'resumed', False)
            if not resumed and not self.case('prepare_real_isolated_comfy', self.prepare):
                return 1
            steps = [] if resumed else [('offline_metadata_cover_persistence', self.offline)]
            steps += [('offline_cross_process_revision_conflict', self.offline_concurrency),
                             ('online_offline_identity_bidirectional_restart', self.online),
                             ('two_environments_and_users', self.isolation),
                             ('identity_wrong_port_and_stale_instance', self.identity_guard),
                             ('real_moves_conflicts_and_attachments', self.rejected_moves),
                             ('real_queue_busy_rejection', self.busy),
                             ('old_workflow_actual_validation_and_new_path_execution', self.old_workflow)]
            for name, fn in steps:
                if not self.case(name, fn):
                    # Later independent checks may still provide useful evidence;
                    # start the host if the failing check stopped it.
                    if name.startswith('offline_'):
                        break
            return int(any(case['status'] == 'FAIL' for case in self.cases))
        finally:
            for host in self.hosts:
                host.stop()
            self.write()


def main():
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--run', action='store_true', help='Explicit opt-in: creates new isolated hosts and runs real tests')
    parser.add_argument('--comfy', type=Path, default=SOURCE / '.runtime/host/ComfyUI')
    parser.add_argument('--evidence', type=Path, default=DEFAULT_EVIDENCE)
    parser.add_argument('--resume', type=Path, help='Read an owned failed report and continue its stopped offline fixture; never overwrite it')
    parser.add_argument('--official-plugin-driver', type=Path, help='Opt-in production PluginService install/update probe DLL')
    parser.add_argument('--official-commit', help='Exact reviewed official plugin default branch commit')
    args = parser.parse_args()
    if not args.run:
        parser.print_help()
        return 0
    return (Acceptance.resume(args) if args.resume else Acceptance(args)).run()


if __name__ == '__main__':
    raise SystemExit(main())
