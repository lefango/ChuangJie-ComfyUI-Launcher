"""Isolated subprocess tests; fixtures never touch an installed ComfyUI."""
import base64
import importlib.util
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import struct
import unittest
import asyncio
import importlib
import types
import threading
from unittest.mock import patch

BRIDGE = Path(__file__).resolve().parents[1] / 'lora_bridge.py'
PROJECT = BRIDGE.parents[4]
SOURCE = PROJECT / '模块节点/创界LoRA管理器节点开发/源码/ComfyUI-ChuangJie-LoRA-Manager/lora_service_source/lora'

PATHS = '''from pathlib import Path
from comfy.cli_args import args
base_path = args.base_directory or str(Path(__file__).parent)
user = str(Path(base_path)/'user')
roots = [str(Path(args.models_directory or str(Path(base_path)/'models'))/'loras')]
custom = [str(Path(base_path)/'custom_nodes')]
filename_list_cache = {}
def set_user_directory(p):
    global user
    user = p
def get_user_directory(): return user
def get_folder_paths(kind): return roots if kind == 'loras' else custom
def add_model_folder_path(kind,p,is_default=False):
    target = roots if kind == 'loras' else custom
    if p not in target: target.insert(0,p) if is_default else target.append(p)
def get_filename_list(kind):
    return sorted({p.relative_to(Path(r)).as_posix() for r in roots for p in Path(r).rglob('*.safetensors')})
def get_full_path(kind,name):
    return next((str(Path(r)/name) for r in roots if (Path(r)/name).is_file()),None)
'''


class BridgeTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='cj-bridge-')
        self.addCleanup(self.temp.cleanup)
        self.comfy = Path(self.temp.name)/'ComfyUI'
        self.comfy.mkdir()
        (self.comfy/'main.py').write_text('import time; time.sleep(30)', encoding='utf-8')
        (self.comfy/'folder_paths.py').write_text(PATHS, encoding='utf-8')
        (self.comfy/'comfy').mkdir()
        (self.comfy/'comfy/__init__.py').write_text("raise RuntimeError('must not import comfy')")
        (self.comfy/'comfy/cli_args.py').write_text('import argparse\nparser=argparse.ArgumentParser()\nparser.add_argument("--base-directory")\nparser.add_argument("--models-directory")\nargs=parser.parse_args([])\n')
        self.installed = self.comfy/'custom_nodes/ComfyUI-ChuangJie/modules/unified/lora'
        shutil.copytree(SOURCE, self.installed, ignore=shutil.ignore_patterns('__pycache__'))
        self.installed.parent.joinpath('__init__.py').write_text("raise RuntimeError('plugin init forbidden')")
        self.models = self.comfy/'models/loras'
        self.models.mkdir(parents=True)
        self.interpreter = sys.executable
        header = json.dumps({'fixture':{'dtype':'F32','shape':[1],'data_offsets':[0,4]}}).encode()
        header += b' ' * ((8-len(header)%8)%8)
        (self.models/'old.safetensors').write_bytes(struct.pack('<Q',len(header))+header+struct.pack('<f',1.0))
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0))
            self.port = s.getsockname()[1]

    def call(self, operation, body=None, **extra):
        request = dict(comfyPath=str(self.comfy), userId='default', host='127.0.0.1',
                       port=self.port, operation=operation, body=body or {})
        request.update(extra)
        proc = subprocess.run([self.interpreter, '-B', str(BRIDGE)], input=json.dumps(request),
                              text=True, encoding='utf-8', capture_output=True, timeout=35)
        self.assertTrue(proc.stdout.strip(), proc.stderr)
        return json.loads(proc.stdout.strip().splitlines()[-1])

    def proof(self):
        return {'parentPid': os.getpid(), 'state': 'stopped', 'launchesBlocked': True}

    def test_describe_is_readonly_and_skips_plugin_and_comfy_init(self):
        response = self.call('describe')
        self.assertTrue(response['ok'], response)
        identity = response['result']
        self.assertEqual(identity['roots'], [str(self.models.resolve())])
        self.assertEqual(identity['comfyPath'], str(self.comfy.resolve()))
        self.assertFalse((self.comfy/'user').exists())

    def test_write_without_shutdown_proof_is_rejected_without_database(self):
        response = self.call('category', {'id':'stable','scope':'lora','name':'分类','revision':0})
        self.assertFalse(response['ok'])
        self.assertEqual(response['code'], 'OFFLINE_UNPROVEN')
        self.assertFalse((self.comfy/'user').exists())

    def test_expected_identity_rejects_each_changed_field_without_writes(self):
        identity = self.call('describe')['result']
        baseline = {str(p.relative_to(self.comfy)): p.read_bytes()
                    for p in self.comfy.rglob('*') if p.is_file()}
        for field in ('comfyPath', 'userDirectory', 'userId', 'libraryPath', 'roots'):
            wrong = dict(identity)
            wrong[field] = ['other-root'] if field == 'roots' else 'other'
            for operation in ('category', 'covers', 'library'):
                result = self.call(operation, {'id':'stable','scope':'lora','name':'x','revision':0},
                                   expectedIdentity=wrong, offlineProof=self.proof())
                self.assertEqual(result['code'], 'ENVIRONMENT_MISMATCH', result)
        actual = {str(p.relative_to(self.comfy)): p.read_bytes()
                  for p in self.comfy.rglob('*') if p.is_file()}
        self.assertEqual(actual, baseline)

    def test_expected_identity_matching_write_and_legacy_omission(self):
        identity = self.call('describe')['result']
        saved = self.call('category', {'id':'bound','scope':'lora','name':'bound','revision':0},
                          expectedIdentity=identity, offlineProof=self.proof())
        self.assertTrue(saved['ok'], saved)
        self.assertTrue(self.call('library', expectedIdentity=identity)['ok'])
        # Existing direct integration callers can omit the optional binding.
        self.assertTrue(self.call('library')['ok'])

    def test_expected_identity_prevents_library_journal_recovery(self):
        identity = self.call('describe')['result']
        migration = Path(identity['libraryPath'])/'migrations/stale-identity'
        migration.mkdir(parents=True)
        directory = self.models/'must-stay'
        directory.mkdir()
        journal = migration/'journal.json'
        journal.write_text(json.dumps({'id':'stale-identity','status':'applying',
            'operations':[{'kind':'mkdir','path':str(directory),'undone':False}]}), encoding='utf-8')
        original = journal.read_bytes()
        wrong = dict(identity, roots=['different-root'])
        denied = self.call('library', expectedIdentity=wrong, offlineProof=self.proof())
        self.assertEqual(denied['code'], 'ENVIRONMENT_MISMATCH', denied)
        self.assertTrue(directory.is_dir())
        self.assertEqual(journal.read_bytes(), original)
        self.assertFalse((Path(identity['libraryPath'])/'library.sqlite3').exists())
        recovered = self.call('library', expectedIdentity=identity, offlineProof=self.proof())
        self.assertTrue(recovered['ok'], recovered)
        self.assertFalse(directory.exists())

    def test_expected_identity_is_rechecked_after_environment_lock(self):
        # Change the real path input only on the second resolution, and assert
        # that this resolution actually runs with the production OS lease held.
        code = '''import importlib.util,json,sys
from pathlib import Path
spec=importlib.util.spec_from_file_location('bridge_under_test',sys.argv[1])
bridge=importlib.util.module_from_spec(spec);spec.loader.exec_module(bridge)
request=json.loads(sys.argv[2]);request['operation']='describe'
identity=bridge.execute(request)
original=bridge.load_paths;calls=0
def changed(request):
 global calls
 calls+=1
 if calls==2:
  module=sys.modules['_cj_lora_bridge_service.process_lock']
  lock=module.FileLock(identity['environmentLockPath'])
  assert lock._depth==1,'revalidation ran outside environment lease'
  request['extraArguments']=['--models-directory',str(Path(request['comfyPath'])/'changed-models')]
 return original(request)
bridge.load_paths=changed
request.update(operation='category',body={'id':'race','scope':'lora','name':'race','revision':0},expectedIdentity=identity)
try:
 bridge.execute(request)
except bridge.BridgeError as exc:
 assert exc.code=='ENVIRONMENT_MISMATCH',exc.code
 assert calls==2,calls
 assert not Path(identity['libraryPath']).exists(),'writable Store constructed before validation'
 print('locked-identity-rejected')
else: raise AssertionError('changed identity was accepted')
'''
        request = dict(comfyPath=str(self.comfy), userId='default', host='127.0.0.1', port=self.port,
                       operation='describe', body={})
        proc = subprocess.run([self.interpreter,'-B','-c',code,str(BRIDGE),json.dumps(request)],
                              capture_output=True,text=True,encoding='utf-8',timeout=35)
        self.assertEqual(proc.returncode, 0, proc.stdout+proc.stderr)
        self.assertIn('locked-identity-rejected', proc.stdout)

    def test_real_category_move_sidecar_and_revision_conflict(self):
        (self.models/'old.json').write_text('{"fixture":true}')
        category = self.call('category', {'id':'stable','scope':'lora','name':'分类','revision':0}, offlineProof=self.proof())
        self.assertTrue(category['ok'], category)
        value = {'file':'old.safetensors','name':'名称','categories':['stable'],'trigger':'词\n行','notes':'备注','revision':0}
        saved = self.call('lora', value, offlineProof=self.proof())
        self.assertTrue(saved['ok'], saved)
        folder = self.models/'分类/名称'
        self.assertEqual((folder/'old.json').read_text(), '{"fixture":true}')
        self.assertEqual((folder/'触发词.txt').read_text(encoding='utf-8'), '词\n行')
        again = self.call('category', {'id':'stable','scope':'lora','name':'分类','revision':0}, offlineProof=self.proof())
        self.assertEqual(again['code'], 'CONFLICT', again)
        listed = self.call('library')
        self.assertEqual(listed['result']['items'][0]['file'], '分类/名称/old.safetensors')

    def test_running_main_on_another_port_blocks_writes(self):
        proc = subprocess.Popen([sys.executable, str(self.comfy/'main.py'), '--port', '65533'], cwd=self.comfy)
        try:
            result = self.call('category', {'id':'x','scope':'lora','name':'x','revision':0}, offlineProof=self.proof())
            self.assertFalse(result['ok'], result)
            self.assertEqual(result['code'], 'SERVER_RUNNING')
        finally:
            proc.terminate()
            proc.wait(timeout=5)

    def test_listening_port_blocks_write(self):
        with socket.socket() as listener:
            listener.bind(('127.0.0.1', self.port))
            listener.listen()
            result = self.call('category', {'id':'x','scope':'lora','name':'x','revision':0}, offlineProof=self.proof())
        self.assertEqual(result['code'], 'SERVER_RUNNING')

    def test_ambiguous_service_and_arbitrary_operation_rejected(self):
        other = self.comfy/'custom_nodes/ComfyUI-ChuangJie-Integrated-Console/lora'
        shutil.copytree(self.installed, other)
        self.assertEqual(self.call('describe')['code'], 'AMBIGUOUS_SERVICE')
        self.assertFalse(self.call('exec', {'command':'anything'})['ok'])

    def test_read_empty_library_creates_no_database(self):
        response = self.call('library')
        self.assertTrue(response['ok'], response)
        self.assertEqual(response['result']['total'], 1)
        self.assertFalse((self.comfy/'user').exists())

    def test_old_service_is_readonly_and_requires_upgrade_for_writes(self):
        (self.installed/'identity.py').unlink()
        response = self.call('describe')
        self.assertTrue(response['ok'], response)
        self.assertFalse(response['result']['capabilities']['crossProcessLock'])
        self.assertTrue(self.call('library')['ok'])
        response = self.call('category', {'id':'x','scope':'lora','name':'x','revision':0}, offlineProof=self.proof())
        self.assertEqual(response['code'], 'SERVICE_UPGRADE_REQUIRED')

    def test_unmanaged_target_conflict_rolls_back_database_and_weight(self):
        target = self.models/'未分类/名称'
        target.mkdir(parents=True)
        (target/'keep.txt').write_text('external')
        result = self.call('lora', {'file':'old.safetensors','name':'名称','revision':0}, offlineProof=self.proof())
        self.assertEqual(result['code'], 'CONFLICT', result)
        self.assertTrue((self.models/'old.safetensors').is_file())
        self.assertEqual((target/'keep.txt').read_text(), 'external')
        listed = self.call('library')
        self.assertEqual(listed['result']['items'][0]['revision'], 0)

    def test_parent_proof_cannot_be_claimed_by_another_pid(self):
        proof = self.proof()
        proof['parentPid'] += 100000
        response = self.call('category', {'id':'x','name':'x','scope':'lora','revision':0}, offlineProof=proof)
        self.assertEqual(response['code'], 'OFFLINE_UNPROVEN')

    def test_cover_roundtrip(self):
        import io
        from PIL import Image
        buffer = io.BytesIO()
        Image.new('RGB', (3, 4), 'red').save(buffer, 'PNG')
        saved = self.call('covers', {'data':base64.b64encode(buffer.getvalue()).decode()}, offlineProof=self.proof())
        self.assertTrue(saved['ok'], saved)
        read = self.call('cover', {'key':saved['result']['cover']})
        self.assertEqual(read['result']['mime'], 'image/png')
        self.assertTrue(base64.b64decode(read['result']['data']).startswith(b'\x89PNG'))
        self.assertFalse(self.call('cover', {'key':'../../secret'})['ok'])

    def test_environment_lock_blocks_offline_write_and_releases_after_crash(self):
        code = '''import importlib.util,sys,time
spec=importlib.util.spec_from_file_location('lock',sys.argv[1])
m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
lock=m.FileLock(sys.argv[2]);lock.acquire();print('ready',flush=True);time.sleep(30)
'''
        proc = subprocess.Popen([sys.executable, '-B', '-c', code, str(self.installed/'process_lock.py'),
                                 str(self.comfy/'.chuangjie-lora-environment.lock')], stdout=subprocess.PIPE, text=True)
        try:
            self.assertEqual(proc.stdout.readline().strip(), 'ready')
            response = self.call('category', {'id':'x','name':'x','scope':'lora','revision':0}, offlineProof=self.proof())
            self.assertEqual(response['code'], 'SERVER_RUNNING')
        finally:
            proc.terminate()
            proc.wait(timeout=5)
            proc.stdout.close()
        response = self.call('category', {'id':'x','name':'x','scope':'lora','revision':0}, offlineProof=self.proof())
        self.assertTrue(response['ok'], response)

    def test_library_lock_is_crossprocess_and_reentrant(self):
        code = '''import importlib.util,sys,time
spec=importlib.util.spec_from_file_location('lock',sys.argv[1]);m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
lock=m.FileLock(sys.argv[2])
with lock, m.FileLock(sys.argv[2]):
 print('ready',flush=True);time.sleep(30)
'''
        lock_path = Path(self.temp.name)/'shared.lock'
        proc = subprocess.Popen([sys.executable,'-B','-c',code,str(self.installed/'process_lock.py'),str(lock_path)], stdout=subprocess.PIPE,text=True)
        try:
            self.assertEqual(proc.stdout.readline().strip(), 'ready')
            spec = importlib.util.spec_from_file_location('_bridge_lock_test', self.installed/'process_lock.py')
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            with self.assertRaises(TimeoutError):
                module.FileLock(lock_path).acquire(timeout=.1)
        finally:
            proc.terminate()
            proc.wait(timeout=5)
            proc.stdout.close()
        with module.FileLock(lock_path), module.FileLock(lock_path):
            self.assertTrue(lock_path.exists())

    def test_actual_comfy_paths_default_yaml_explicit_yaml_output_and_user(self):
        source = Path(os.environ.get('COMFY_SOURCE_ROOT', 'E:/aigongju/aihuihua/ComfyUI-aki-v3/ComfyUI'))
        if not (source/'folder_paths.py').is_file():
            self.skipTest('Set COMFY_SOURCE_ROOT to test the actual selected ComfyUI path implementation')
        for relative in ('folder_paths.py','comfy/cli_args.py','comfy/options.py','utils/extra_config.py'):
            destination = self.comfy/relative
            destination.parent.mkdir(exist_ok=True)
            shutil.copyfile(source/relative, destination)
        (self.comfy/'extra_model_paths.yaml').write_text('default:\n  loras: shared/loras\n', encoding='utf-8')
        explicit = self.comfy/'other.yaml'
        explicit.write_text('explicit:\n  is_default: true\n  loras: priority/loras\n', encoding='utf-8')
        user = self.comfy/'private-user'
        user.mkdir()  # Actual ComfyUI CLI requires an existing --user-directory.
        output = self.comfy/'custom-output'
        response = self.call('describe', extraModelPaths=str(explicit), userDirectory=str(user),
                             extraArguments=['--output-directory',str(output),'--cpu'])
        self.assertTrue(response['ok'], response)
        self.assertEqual(response['result']['roots'], [str(self.comfy/'priority/loras'),
            str(self.models),str(self.comfy/'shared/loras'),str(output/'loras')])
        self.assertEqual(response['result']['userDirectory'], str(user))
        self.assertEqual(list(user.iterdir()), [])

    def test_main_package_service_layout(self):
        target = self.comfy/'custom_nodes/ComfyUI-ChuangJie/modules/unified/lora'
        response = self.call('describe')
        self.assertTrue(response['ok'], response)
        self.assertEqual(response['result']['servicePath'], str(target.resolve()))

    def test_http_instance_mismatch_rejects_category_lora_covers_without_write(self):
        async def check():
            from aiohttp import web
            from aiohttp.test_utils import TestClient, TestServer
            name = '_bridge_http_'+self.comfy.parent.name.replace('-', '_')
            shell = types.ModuleType(name)
            shell.__path__ = [str(self.installed)]
            sys.modules[name] = shell
            api = importlib.import_module(name+'.api')
            identity = dict(comfyPath=str(self.comfy),userDirectory=str(self.comfy/'user'),
                userId='default',libraryPath=str(self.comfy/'user/default/unified-model-loader-test/loras'),
                roots=[str(self.models)])
            calls = []
            def get_service(request):
                calls.append(True)
                raise AssertionError('mismatch must be rejected before opening the writable store')
            routes = web.RouteTableDef()
            api.register_routes(routes, get_service, lambda request: identity)
            app = web.Application()
            app.add_routes(routes)
            async with TestClient(TestServer(app)) as client:
                response = await client.get(api.PREFIX+'/identity')
                current = await response.json()
                self.assertEqual(response.status, 200)
                self.assertIsInstance(current.get('instanceId'), str)
                self.assertTrue(current['instanceId'])
                for field in ('instanceId','userId','roots'):
                    stale = dict(current)
                    stale[field] = ['wrong'] if field == 'roots' else 'another-instance-or-user'
                    header = base64.b64encode(json.dumps(stale).encode()).decode()
                    for operation in ('category','lora','covers'):
                        response = await client.post(api.PREFIX+'/'+operation,json={},headers={'X-CJ-LoRA-Identity':header})
                        self.assertEqual(response.status, 409, await response.text())
                response = await client.post(api.PREFIX+'/category',json={},headers={'X-CJ-LoRA-Identity':'!'*30})
                self.assertEqual(response.status, 409)
                denied = await client.get(api.PREFIX+'/identity',headers={'Origin':'https://other.invalid'})
                self.assertEqual(denied.status,403)
            self.assertEqual(calls, [])
            self.assertFalse((self.comfy/'user').exists())
            for remote, local, expected in [('192.0.2.1','192.0.2.1',True),
                    ('192.0.2.2','192.0.2.1',False),('0.0.0.0','0.0.0.0',False)]:
                request = types.SimpleNamespace(remote=remote,
                    transport=types.SimpleNamespace(get_extra_info=lambda key, address=local:(address,8188)))
                self.assertEqual(api.local_client(request), expected)
        asyncio.run(check())

    def test_venv_redirector_proof_accepts_only_verified_bridge_parent_chain(self):
        interpreter = PROJECT/'创界comfyui启动器/源码/.runtime/host/.venv/Scripts/python.exe'
        if os.name != 'nt' or not interpreter.is_file():
            self.skipTest('Windows isolated venv is unavailable')
        self.interpreter = str(interpreter)
        response = self.call('category', {'id':'redirector','name':'venv','scope':'lora','revision':0}, offlineProof=self.proof())
        self.assertTrue(response['ok'], response)

    def test_pending_journal_library_requires_proof_and_recovers_with_same_service(self):
        response = self.call('category', {'id':'existing','name':'existing','scope':'lora','revision':0}, offlineProof=self.proof())
        self.assertTrue(response['ok'], response)
        identity = self.call('describe')['result']
        migration = Path(identity['libraryPath'])/'migrations/crashed'
        migration.mkdir(parents=True)
        directory = self.models/'crashed-empty-folder'
        directory.mkdir()
        journal = migration/'journal.json'
        journal.write_text(json.dumps({'id':'crashed','status':'applying',
            'operations':[{'kind':'mkdir','path':str(directory),'undone':False}]}),encoding='utf-8')
        denied = self.call('library')
        self.assertEqual(denied['code'], 'RECOVERY_REQUIRED', denied)
        self.assertTrue(directory.is_dir())
        recovered = self.call('library', offlineProof=self.proof())
        self.assertTrue(recovered['ok'], recovered)
        self.assertFalse(directory.exists())
        self.assertEqual(json.loads(journal.read_text())['status'],'rolled-back')
        self.assertTrue((self.models/'old.safetensors').is_file())

    def test_plugin_registration_waits_for_offline_transaction_then_holds_lifetime_lock(self):
        spec = importlib.util.spec_from_file_location('_startup_lock_test', self.installed/'process_lock.py')
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        code = '''import importlib,sys,types,time
pkg=types.ModuleType('_startup');pkg.__path__=[sys.argv[1]];sys.modules['_startup']=pkg
paths=types.ModuleType('folder_paths');paths.__file__=sys.argv[2];sys.modules['folder_paths']=paths
class Routes:
 def get(self,*a,**k):return lambda f:f
 def post(self,*a,**k):return lambda f:f
server=types.ModuleType('server');server.PromptServer=types.SimpleNamespace(instance=types.SimpleNamespace(routes=Routes()));sys.modules['server']=server
api=importlib.import_module('_startup.api');print('before-register',flush=True);api.register();print('ready',flush=True);time.sleep(30)
'''
        lock = module.FileLock(self.comfy/'.chuangjie-lora-environment.lock')
        lock.acquire()
        proc = subprocess.Popen([sys.executable,'-B','-c',code,str(self.installed),str(self.comfy/'folder_paths.py')], stdout=subprocess.PIPE,text=True)
        try:
            self.assertEqual(proc.stdout.readline().strip(), 'before-register')
            with self.assertRaises(subprocess.TimeoutExpired):
                proc.wait(timeout=.2)
            lock.release()
            self.assertEqual(proc.stdout.readline().strip(), 'ready')
            result = self.call('category', {'id':'x','name':'x','scope':'lora','revision':0}, offlineProof=self.proof())
            self.assertEqual(result['code'],'SERVER_RUNNING')
        finally:
            if lock._depth:
                lock.release()
            proc.terminate()
            proc.wait(timeout=5)
            proc.stdout.close()

    def test_user_isolation(self):
        category = self.call('category', {'id':'x','name':'private','scope':'lora','revision':0}, offlineProof=self.proof(), userId='second')
        self.assertTrue(category['ok'], category)
        first = self.call('library')
        second = self.call('library', userId='second')
        self.assertEqual(first['result']['categories'], [])
        self.assertEqual(second['result']['categories'][0]['name'], 'private')

    def test_store_lock_covers_recovery_against_a_live_journal_in_another_process(self):
        response = self.call('category', {'id':'seed','name':'seed','scope':'lora','revision':0}, offlineProof=self.proof())
        self.assertTrue(response['ok'], response)
        identity = self.call('describe')['result']
        code = '''import importlib,sys,types,time,json
from pathlib import Path
pkg=types.ModuleType('_writer');pkg.__path__=[sys.argv[1]];sys.modules['_writer']=pkg
store=importlib.import_module('_writer.storage').Store(sys.argv[2])
with store.lock:
 folder=Path(sys.argv[3]);folder.mkdir()
 journal=store.root/'migrations/live/journal.json';journal.parent.mkdir(parents=True)
 journal.write_text(json.dumps({'id':'live','status':'applying','operations':[{'kind':'mkdir','path':str(folder),'undone':False}]}))
 print('ready',flush=True);time.sleep(30)
'''
        directory = self.models/'live-transaction'
        proc = subprocess.Popen([sys.executable,'-B','-c',code,str(self.installed),identity['libraryPath'],str(directory)], stdout=subprocess.PIPE,text=True)
        try:
            self.assertEqual(proc.stdout.readline().strip(),'ready')
            denied = self.call('library')
            self.assertEqual(denied['code'],'RECOVERY_REQUIRED')
            self.assertTrue(directory.exists())
            blocked = self.call('library', offlineProof=self.proof())
            self.assertEqual(blocked['code'], 'BUSY', blocked)
            self.assertTrue(directory.exists(), 'recovery must never roll back another live process')
        finally:
            proc.terminate()
            proc.wait(timeout=5)
            proc.stdout.close()
        recovered = self.call('library', offlineProof=self.proof())
        self.assertTrue(recovered['ok'],recovered)
        self.assertFalse(directory.exists())

    def test_http_native_and_matching_identity_write_and_cache_tracks_library_path(self):
        async def check():
            from aiohttp import web
            from aiohttp.test_utils import TestClient, TestServer
            name = '_bridge_live_http_'+self.comfy.parent.name.replace('-', '_')
            shell = types.ModuleType(name)
            shell.__path__ = [str(self.installed)]
            sys.modules[name] = shell
            api = importlib.import_module(name+'.api')
            directory = [self.comfy/'user']
            paths = types.ModuleType('folder_paths')
            paths.__file__ = str(self.comfy/'folder_paths.py')
            paths.get_user_directory = lambda: str(directory[0])
            paths.get_folder_paths = lambda kind: [str(self.models)]
            paths.get_filename_list = lambda kind: [p.relative_to(self.models).as_posix() for p in self.models.rglob('*.safetensors')]
            paths.get_full_path = lambda kind, file: str(self.models/file) if (self.models/file).exists() else None
            routes = web.RouteTableDef()
            server = types.ModuleType('server')
            server.PromptServer = types.SimpleNamespace(instance=types.SimpleNamespace(routes=routes,
                user_manager=types.SimpleNamespace(get_request_user_id=lambda request:'default'),
                prompt_queue=types.SimpleNamespace(mutex=threading.RLock(), get_current_queue=lambda:([],[]))))
            with patch.dict(sys.modules, {'folder_paths':paths, 'server':server}):
                try:
                    api.register()
                    app = web.Application()
                    app.add_routes(routes)
                    async with TestClient(TestServer(app)) as client:
                        identity = await (await client.get(api.PREFIX+'/identity')).json()
                        self.assertFalse(directory[0].exists())
                        header = base64.b64encode(json.dumps(identity).encode()).decode()
                        response = await client.post(api.PREFIX+'/category',json={'name':'native','scope':'lora','revision':0})
                        self.assertEqual(response.status,200,await response.text())
                        response = await client.post(api.PREFIX+'/category',json={'id':'stable','name':'matched','scope':'lora','revision':0},headers={'X-CJ-LoRA-Identity':header})
                        self.assertEqual(response.status,200,await response.text())
                        directory[0] = self.comfy/'other-user-directory'
                        response = await client.get(api.PREFIX+'/library')
                        self.assertEqual((await response.json())['categories'], [])
                finally:
                    for lease in api._environment_leases.values():
                        lease.release()
                    api._environment_leases.clear()
        asyncio.run(check())


if __name__ == '__main__':
    unittest.main()
