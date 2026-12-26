"""Isolated model-manager bridge tests; never uses an installed ComfyUI."""
import base64
import io
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import unittest

BRIDGE = Path(__file__).resolve().parents[1]/'model_bridge.py'
PROJECT = BRIDGE.parents[4]
SOURCE = PROJECT/'模块节点/创界LoRA管理器节点开发/源码/ComfyUI-ChuangJie-LoRA-Manager/lora_service_source/lora'

PATHS = '''from pathlib import Path
from comfy.cli_args import args
base_path = args.base_directory or str(Path(__file__).parent)
user = str(Path(base_path)/'user')
models = Path(args.models_directory or str(Path(base_path)/'models'))
folders = {
    'diffusion_models': [str(models/'unet'), str(models/'diffusion_models')],
    'text_encoders': [str(models/'text_encoders')],
    'clip': [str(models/'clip')],
    'vae': [str(models/'vae')],
    'loras': [str(models/'loras')],
    'custom_nodes': [str(Path(base_path)/'custom_nodes')],
}
models_dir = str(models)
filename_list_cache = {}
def set_user_directory(p):
    global user
    user = p
def get_user_directory(): return user
def get_folder_paths(kind): return folders.get(kind, [])
def add_model_folder_path(kind,p,is_default=False):
    target = folders.setdefault(kind, [])
    if p not in target: target.insert(0,p) if is_default else target.append(p)
def get_filename_list(kind): return []
def get_full_path(kind,name): return None
'''


class ModelBridgeTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='cj-model-bridge-')
        self.addCleanup(self.temp.cleanup)
        self.comfy = Path(self.temp.name)/'ComfyUI'
        self.comfy.mkdir()
        (self.comfy/'main.py').write_text('import time; time.sleep(30)', encoding='utf-8')
        (self.comfy/'folder_paths.py').write_text(PATHS, encoding='utf-8')
        (self.comfy/'comfy').mkdir()
        (self.comfy/'comfy/__init__.py').write_text("raise RuntimeError('must not import comfy')", encoding='utf-8')
        (self.comfy/'comfy/cli_args.py').write_text(
            'import argparse\nparser=argparse.ArgumentParser()\n'
            'parser.add_argument("--base-directory")\n'
            'parser.add_argument("--models-directory")\n'
            'args=parser.parse_args([])\n', encoding='utf-8')
        self.installed = self.comfy/'custom_nodes/ComfyUI-ChuangJie/modules/unified/lora'
        shutil.copytree(SOURCE, self.installed, ignore=shutil.ignore_patterns('__pycache__'))
        self.installed.parent.joinpath('__init__.py').write_text(
            "raise RuntimeError('plugin init forbidden')", encoding='utf-8')
        self.roots = {
            'model': self.comfy/'models/diffusion_models',
            'clip': self.comfy/'models/text_encoders',
            'clipAlias': self.comfy/'models/clip',
            'vae': self.comfy/'models/vae',
        }
        for root in self.roots.values():
            root.mkdir(parents=True)
        (self.comfy/'models/unet').mkdir()
        (self.comfy/'models/unet/legacy_only.safetensors').write_bytes(b'legacy')
        (self.roots['model']/'old.safetensors').write_bytes(
            self.safetensors('flux'))
        with socket.socket() as listener:
            listener.bind(('127.0.0.1', 0))
            self.port = listener.getsockname()[1]

    @staticmethod
    def safetensors(architecture):
        header = json.dumps({'__metadata__': {'modelspec.architecture': architecture},
                             'fixture': {'dtype': 'F32', 'shape': [1], 'data_offsets': [0, 4]}}).encode()
        header += b' '*((8-len(header) % 8) % 8)
        return struct.pack('<Q', len(header))+header+struct.pack('<f', 1.0)

    def call(self, scope, operation, body=None, query=None, **extra):
        request = dict(comfyPath=str(self.comfy), userId='default', host='127.0.0.1',
                       port=self.port, operation=operation,
                       body=body or {}, query=dict(query or {}, scope=scope))
        if operation in ('model', 'category', 'covers') and 'expectedIdentity' not in extra:
            request['expectedIdentity'] = self.call(scope, 'describe')['result']
        request.update(extra)
        env = dict(os.environ, PYTHONIOENCODING='utf-8')
        proc = subprocess.run([sys.executable, '-B', str(BRIDGE)], input=json.dumps(request).encode(),
                              capture_output=True, timeout=40, env=env)
        stdout = proc.stdout.decode('utf-8', errors='replace')
        stderr = proc.stderr.decode('utf-8', errors='replace')
        self.assertTrue(stdout.strip(), stderr)
        return json.loads(stdout.strip().splitlines()[-1])

    def proof(self):
        return {'parentPid': os.getpid(), 'state': 'stopped', 'launchesBlocked': True}

    def test_shared_folder_and_manual_import(self):
        mods = self.comfy.parent/'mods'
        folder = mods/'diffusion_models'
        folder.mkdir(parents=True)
        config = mods/'chuangjie_extra_model_paths.yaml'
        config.touch()
        (self.comfy/'utils').mkdir()
        (self.comfy/'utils/extra_config.py').write_text(
            'import folder_paths\nfrom pathlib import Path\n'
            'def load_extra_path_config(p): folder_paths.add_model_folder_path("diffusion_models",str(Path(p).parent/"diffusion_models"))\n')
        with (self.comfy/'comfy/cli_args.py').open('a') as out:
            out.write('parser.add_argument("--extra-model-paths-config", action="append", nargs="+")\n')
        opts = dict(extraModelPaths=str(config), offlineProof=self.proof())
        desc = self.call('model', 'describe', **opts)['result']
        self.assertEqual(desc['roots'][0], str(folder))
        saved = self.call('model', 'category', dict(id='cat', name='krea2', scope='model', revision=0),
                          expectedIdentity=desc, **opts)
        self.assertTrue(saved['ok'], saved)
        self.assertTrue((folder/'krea2').is_dir())
        self.assertFalse((self.roots['model']/'krea2').exists())
        shutil.rmtree(folder/'krea2')
        self.assertTrue(self.call('model','library',**opts)['result']['missingFolders'])
        prepared = self.call('model', 'prepare-folder', {'category':'cat'}, expectedIdentity=desc, **opts)
        self.assertTrue(prepared['ok'], prepared)
        self.assertEqual(prepared['result']['parts'], ['krea2'])
        (folder/'krea2/test.safetensors').write_bytes(self.safetensors('flux'))
        (folder/'root.safetensors').write_bytes(self.safetensors('flux'))
        items = self.call('model', 'library', query={'category':'cat'}, **opts)['result']['items']
        self.assertEqual([x['file'] for x in items], ['krea2/test.safetensors'])
        items = self.call('model', 'library', query={'category':'uncategorized'}, **opts)['result']['items']
        self.assertEqual({x['file'] for x in items}, {'root.safetensors','old.safetensors'})

    def test_describe_uses_strict_scoped_roots_without_creating_data(self):
        model = self.call('model', 'describe')
        clip = self.call('clip', 'describe')
        vae = self.call('vae', 'describe')
        for response, scope, roots in [
            (model, 'model', [self.roots['model']]),
            (clip, 'clip', [self.roots['clip'], self.roots['clipAlias']]),
            (vae, 'vae', [self.roots['vae']]),
        ]:
            self.assertTrue(response['ok'], response)
            identity = response['result']
            self.assertEqual(identity['scope'], scope)
            self.assertEqual(identity['roots'], [str(path.resolve()) for path in roots])
            self.assertEqual(Path(identity['libraryPath']).parts[-3], 'model-manager')
            self.assertEqual(Path(identity['libraryPath']).name, scope)
        self.assertNotIn(str(self.comfy/'models/unet'), model['result']['roots'])
        self.assertFalse((self.comfy/'user').exists())

    def test_category_lists_only_direct_models_before_pagination(self):
        for category in (
            {'id': 'parent', 'name': 'krea2'},
            {'id': 'child', 'name': '子分类', 'parent': 'parent'},
        ):
            saved = self.call('model', 'category', dict(category, scope='model', revision=0),
                              offlineProof=self.proof())
            self.assertTrue(saved['ok'], saved)
        root = self.roots['model']
        (root/'krea2/direct.safetensors').write_bytes(self.safetensors('flux'))
        (root/'krea2/子分类/nested.safetensors').write_bytes(self.safetensors('flux'))

        parent = self.call('model', 'library', query={'category': 'parent', 'limit': 1})['result']
        self.assertEqual(parent['total'], 1)
        self.assertEqual([item['file'] for item in parent['items']], ['krea2/direct.safetensors'])
        self.assertEqual({category['id'] for category in parent['categories']}, {'parent', 'child'})

        child = self.call('model', 'library', query={'category': 'child'})['result']
        self.assertEqual([item['file'] for item in child['items']], ['krea2/子分类/nested.safetensors'])
        search = self.call('model', 'library', query={'category': 'parent', 'q': 'nested'})['result']
        self.assertEqual(search['total'], 0)

    def test_scopes_keep_categories_and_libraries_isolated(self):
        model = self.call('model', 'category', {'id': 'model-cat', 'scope': 'model',
                          'name': '主模型分类', 'revision': 0}, offlineProof=self.proof())
        clip = self.call('clip', 'category', {'id': 'clip-cat', 'scope': 'model',
                         'name': 'CLIP 分类', 'revision': 0}, offlineProof=self.proof())
        self.assertTrue(model['ok'], model)
        self.assertTrue(clip['ok'], clip)
        model_library = self.call('model', 'library')
        clip_library = self.call('clip', 'library')
        self.assertEqual([c['id'] for c in model_library['result']['categories']], ['model-cat'])
        self.assertEqual([c['id'] for c in clip_library['result']['categories']], ['clip-cat'])
        self.assertEqual(model_library['result']['total'], 1)
        self.assertEqual(clip_library['result']['total'], 0)
        self.assertFalse(any('legacy_only' in item['file']
                             for item in model_library['result']['items']))

    def test_model_edit_moves_weight_companions_notes_cover_and_record(self):
        category = self.call('model', 'category', {'id': 'style', 'scope': 'model',
                             'name': '风格', 'revision': 0}, offlineProof=self.proof())
        self.assertTrue(category['ok'], category)
        source = self.roots['model']/'old.safetensors'
        original_id = self.call('model', 'library')['result']['items'][0]['id']
        (self.roots['model']/'old.json').write_text('{"fixture":true}', encoding='utf-8')
        (self.roots['model']/'old.yaml').write_text('fixture: true', encoding='utf-8')
        (self.roots['model']/'other.json').write_text('external', encoding='utf-8')
        from PIL import Image
        buffer = io.BytesIO()
        Image.new('RGB', (6, 4), 'blue').save(buffer, 'PNG')
        cover = self.call('model', 'covers', {'data': base64.b64encode(buffer.getvalue()).decode()},
                          offlineProof=self.proof())
        self.assertTrue(cover['ok'], cover)
        saved = self.call('model', 'model', {
            'file': 'old.safetensors', 'name': '新显示名', 'notes': '模型备注',
            'categories': ['style'], 'cover': cover['result']['cover'], 'revision': 0,
        }, offlineProof=self.proof())
        self.assertTrue(saved['ok'], saved)
        target = self.roots['model']/'风格'/'新显示名'
        self.assertEqual(saved['result']['file'], '风格/新显示名/old.safetensors')
        self.assertEqual(saved['result']['id'], original_id)
        self.assertTrue((target/'old.safetensors').is_file())
        self.assertTrue((target/'old.json').is_file())
        self.assertTrue((target/'old.yaml').is_file())
        self.assertTrue((target/'备注.txt').is_file())
        self.assertEqual((target/'备注.txt').read_text(encoding='utf-8'), '模型备注')
        self.assertTrue((target/'cover.png').is_file())
        self.assertFalse(source.exists())
        self.assertEqual((self.roots['model']/'other.json').read_text(encoding='utf-8'), 'external')
        library = self.call('model', 'library', query={'category': 'style', 'q': '模型备注'})
        self.assertEqual(library['result']['total'], 1)
        self.assertEqual(library['result']['items'][0]['file'], '风格/新显示名/old.safetensors')
        self.assertEqual(library['result']['items'][0]['notes'], '模型备注')
        read_cover = self.call('model', 'cover', {'key': cover['result']['cover']})
        self.assertTrue(base64.b64decode(read_cover['result']['data']).startswith(b'\x89PNG'))

    def test_category_rename_moves_managed_tree_and_rekeys_record(self):
        created = self.call('model', 'category', {'id': 'cat', 'scope': 'model',
                            'name': '旧分类', 'revision': 0}, offlineProof=self.proof())
        self.assertTrue(created['ok'], created)
        saved = self.call('model', 'model', {'file': 'old.safetensors', 'name': '模型',
                          'categories': ['cat'], 'revision': 0}, offlineProof=self.proof())
        self.assertTrue(saved['ok'], saved)
        renamed = self.call('model', 'category', {'id': 'cat', 'scope': 'model',
                            'name': '新分类', 'revision': 1}, offlineProof=self.proof())
        self.assertTrue(renamed['ok'], renamed)
        self.assertTrue((self.roots['model']/'新分类'/'模型'/'old.safetensors').is_file())
        self.assertFalse((self.roots['model']/'旧分类').exists())
        listed = self.call('model', 'library')
        self.assertEqual(listed['result']['items'][0]['file'], '新分类/模型/old.safetensors')

    def test_running_server_allows_read_but_blocks_writes(self):
        with socket.socket() as listener:
            listener.bind(('127.0.0.1', self.port))
            listener.listen()
            read = self.call('model', 'library')
            write = self.call('model', 'category', {'id': 'blocked', 'scope': 'model',
                              'name': '运行中', 'revision': 0}, offlineProof=self.proof())
        self.assertTrue(read['ok'], read)
        self.assertEqual(write['code'], 'SERVER_RUNNING', write)

    def test_changed_scope_or_roots_never_writes(self):
        identity = self.call('model', 'describe')['result']
        missing = self.call('model', 'category', {'id': 'missing', 'name': '缺少身份', 'revision': 0},
                            expectedIdentity=None, offlineProof=self.proof())
        self.assertEqual(missing['code'], 'ENVIRONMENT_MISMATCH', missing)
        for field, value in [('scope', 'clip'), ('roots', ['other-root'])]:
            changed = dict(identity)
            changed[field] = value
            denied = self.call('model', 'category', {'id': 'stale', 'scope': 'model',
                               'name': '不应创建', 'revision': 0},
                               expectedIdentity=changed, offlineProof=self.proof())
            self.assertEqual(denied['code'], 'ENVIRONMENT_MISMATCH', denied)
        self.assertFalse((self.comfy/'user').exists())

    def test_clip_alias_and_vae_keep_original_roots_on_move(self):
        for scope, source_root in [('clip', self.roots['clipAlias']), ('vae', self.roots['vae'])]:
            source = source_root/'same.gguf'
            source.write_bytes(b'weight')
            saved = self.call(scope, 'model', {'file': source.name, 'name': '显示名称', 'revision': 0},
                              offlineProof=self.proof())
            self.assertTrue(saved['ok'], saved)
            self.assertEqual((source_root/'未分类/显示名称/same.gguf').read_bytes(), b'weight')
            self.assertFalse(source.exists())
        self.assertFalse((self.roots['clip']/'未分类/显示名称/same.gguf').exists())

    def test_conflicting_destination_rolls_back_model_metadata(self):
        target = self.roots['model']/'未分类'/'占用'
        target.mkdir(parents=True)
        (target/'keep.txt').write_text('external', encoding='utf-8')
        response = self.call('model', 'model', {'file': 'old.safetensors', 'name': '占用', 'revision': 0},
                             offlineProof=self.proof())
        self.assertEqual(response['code'], 'CONFLICT', response)
        self.assertTrue((self.roots['model']/'old.safetensors').is_file())
        self.assertEqual((target/'keep.txt').read_text(encoding='utf-8'), 'external')
        self.assertEqual(self.call('model', 'library')['result']['items'][0]['revision'], 0)

    def test_lora_library_path_and_roots_are_not_touched(self):
        self.call('model', 'library')
        self.call('clip', 'library')
        self.call('vae', 'library')
        self.assertFalse((self.comfy/'user/default/unified-model-loader-test/loras').exists())
        self.assertFalse((self.roots['model']/'.chuangjie-folder.json').exists())


if __name__ == '__main__':
    unittest.main()
