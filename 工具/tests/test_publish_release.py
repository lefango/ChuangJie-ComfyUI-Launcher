import hashlib
import contextlib
import io
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

SCRIPT = Path(__file__).resolve().parents[1] / 'publish_release.py'
sys.path.insert(0, str(SCRIPT.parent))
import publish_source_release as source_release

spec = importlib.util.spec_from_file_location('launcher_release', SCRIPT)
release = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = release
spec.loader.exec_module(release)


class ProductFixture(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.product = self.root / '成品'
        self.product.mkdir()
        app = self.root / '源码/ChuangJie.Launcher.App'
        app.mkdir(parents=True)
        (app / 'ChuangJie.Launcher.App.csproj').write_text('<Project><PropertyGroup><Version>0.1.3</Version></PropertyGroup></Project>')
        self.exe = self.product / '创界ComfyUI启动器-0.1.3-win-x64-安装程序.exe'
        payload = bytearray(512)
        payload[:2] = b'MZ'
        payload[60:64] = (128).to_bytes(4, 'little')
        payload[128:132] = b'PE\x00\x00'
        self.exe.write_bytes(payload)
        self.manifest = {'Version': '0.1.3', 'Installer': {'Path': self.exe.name, 'Size': len(payload), 'SHA256': hashlib.sha256(payload).hexdigest()}}
        self.write_manifest()
        self.notes = self.root / '文档/发布记录/0.1.3/发布说明.md'
        self.notes.parent.mkdir(parents=True)
        self.notes.write_text('# 创界 ComfyUI 启动器 0.1.3\n\n## 软件用途\n管理独立 ComfyUI 环境。\n\n## 本次更新\n加入安全的自动更新检查。\n', encoding='utf-8')

    def write_manifest(self):
        (self.product / '文件清单.json').write_text(json.dumps(self.manifest), encoding='utf-8')


class ProductTests(ProductFixture):
    def test_current_repository_layout_uses_sibling_product(self):
        checkout = self.root / 'ComfyUI-Launcher'
        (checkout / 'Directory.Build.props').parent.mkdir(parents=True)
        (checkout / 'Directory.Build.props').write_text('<Project><PropertyGroup><Version>0.1.3</Version></PropertyGroup></Project>')
        notes = checkout / '文档/发布记录/0.1.3/发布说明.md'
        notes.parent.mkdir(parents=True)
        notes.write_text('# 创界 ComfyUI 启动器 0.1.3\n\n## 软件用途\n管理独立 ComfyUI 环境。\n\n## 本次更新\n加入安全的自动更新检查。\n', encoding='utf-8')
        product = self.root / '成品/0.1.3'
        product.mkdir(parents=True)
        exe = product / 'ChuangJie-ComfyUI-Launcher-0.1.3-win-x64-Setup.exe'
        exe.write_bytes(self.exe.read_bytes())
        manifest = {'Version': '0.1.3', 'Installer': {'Path': exe.name, 'Size': exe.stat().st_size,
                                                       'SHA256': hashlib.sha256(exe.read_bytes()).hexdigest()}}
        (product / '文件清单.json').write_text(json.dumps(manifest), encoding='utf-8')
        with (mock.patch.object(release, 'ROOT', self.root),
              mock.patch.object(release, 'REPOSITORY_ROOT', checkout)):
            plan = release.prepare_installer(self.root)
        self.assertEqual(plan.path, exe.resolve())
        self.assertIn('加入安全的自动更新检查。', plan.notes)

    def test_selects_only_current_installer_ignoring_local_docs(self):
        for name in ['README.md', '使用说明.md', 'SHA256.txt', 'source.zip']:
            (self.product / name).write_text('local only')
        plan = release.prepare_installer(self.root)
        self.assertEqual(plan.version, '0.1.3')
        self.assertEqual(plan.path, self.exe.resolve())
        self.assertEqual(plan.asset_name, 'ChuangJie-ComfyUI-Launcher-0.1.3-win-x64-Setup.exe')

    def test_manifest_cannot_select_docs_source_or_outside_path(self):
        for path in ['README.md', '../源码/project.exe', str(self.exe.resolve()), 'source.zip', 'other.exe']:
            with self.subTest(path=path):
                self.manifest['Installer']['Path'] = path
                self.write_manifest()
                with self.assertRaises(ValueError):
                    release.prepare_installer(self.root)

    def test_rejects_stale_version(self):
        self.manifest['Version'] = '0.1.2'
        self.write_manifest()
        with self.assertRaises(ValueError):
            release.prepare_installer(self.root)

    def test_release_notes_are_required_and_versioned(self):
        self.notes.unlink()
        with self.assertRaises(ValueError):
            release.prepare_installer(self.root)
        self.notes.write_text('## 软件用途\n用途。\n## 本次更新\n更新。', encoding='utf-8')
        with self.assertRaises(ValueError):
            release.prepare_installer(self.root)

    def test_release_body_includes_local_notes_and_keeps_machine_metadata(self):
        plan = release.prepare_installer(self.root)
        body = release.release_body(plan)
        self.assertIn('管理独立 ComfyUI 环境。', body)
        self.assertIn('加入安全的自动更新检查。', body)
        self.assertIn(f'CHUANGJIE_UPDATE_V1|{plan.version}|{plan.asset_name}|{plan.size}|{plan.sha256}', body)
        self.assertTrue(release.valid_release_body(body))

    def test_rejects_ambiguous_multiple_installers(self):
        (self.product / 'old.exe').write_bytes(b'MZ')
        with self.assertRaises(ValueError):
            release.prepare_installer(self.root)

    def test_rejects_tampered_size_hash_or_non_pe_file(self):
        for field, value in [('Size', 1), ('SHA256', '0' * 64)]:
            original = self.manifest['Installer'][field]
            self.manifest['Installer'][field] = value
            self.write_manifest()
            with self.assertRaises(ValueError):
                release.prepare_installer(self.root)
            self.manifest['Installer'][field] = original
        self.exe.write_bytes(b'not an EXE')
        self.manifest['Installer'].update(Size=self.exe.stat().st_size, SHA256=hashlib.sha256(self.exe.read_bytes()).hexdigest())
        self.write_manifest()
        with self.assertRaises(ValueError):
            release.prepare_installer(self.root)


class FakeGitHub:
    def __init__(self, plan, existing=True):
        self.plan = plan
        self.calls = []
        self.release_exists = existing
        self.assets = [self.asset()] if existing else []
        self.main_tree = release.EMPTY_TREE
        self.tag_tree = release.EMPTY_TREE
        self.release_tag_exists = True
        self.newer = False
        self.wrong_repo = False
        self.upload_bad_digest = False
        self.draft = False
        self.body = release.release_body(plan)
        self.bad_untagged_release = None

    def asset(self):
        return {'id': 11, 'name': self.plan.asset_name, 'state': 'uploaded', 'size': self.plan.size, 'digest': 'sha256:' + self.plan.sha256}

    def request(self, method, path, payload=None):
        self.calls.append((method, path, payload))
        if method == 'GET':
            if path == '':
                return {'full_name': 'other/repo' if self.wrong_repo else release.REPO, 'private': False, 'default_branch': 'main'}
            if path == '/git/ref/heads/main': return {'object': {'type': 'commit', 'sha': 'a' * 40}}
            if path == '/git/ref/tags/' + self.plan.tag:
                if not self.release_tag_exists: raise release.GitHubError(404)
                return {'object': {'type': 'commit', 'sha': 'b' * 40}}
            if path.startswith('/git/ref/tags/'): return {'object': {'type': 'commit', 'sha': 'b' * 40}}
            if path == '/git/commits/' + 'a' * 40: return {'tree': {'sha': self.main_tree}}
            if path == '/git/commits/' + 'b' * 40: return {'tree': {'sha': self.tag_tree}}
            if path == '/releases/latest':
                if self.bad_untagged_release:
                    return self.bad_untagged_release
                if self.newer: return {'tag_name': 'v0.2.0'}
                return {'tag_name': 'v0.1.2'}
            if path.startswith('/releases/tags/'):
                if not self.release_exists or self.draft: raise release.GitHubError(404)
                return {'id': 22, 'tag_name': self.plan.tag, 'draft': self.draft, 'prerelease': False, 'html_url': 'release', 'target_commitish': 'a' * 40, 'body': self.body}
            if path.startswith('/releases?'):
                return [{'id': 22, 'tag_name': self.plan.tag, 'draft': self.draft, 'prerelease': False, 'html_url': 'release', 'target_commitish': 'a' * 40, 'body': self.body}] if self.release_exists else []
            if path.startswith('/releases/22/assets?'): return list(self.assets)
            if path.startswith('/releases/23/assets?'): return [self.bad_untagged_release['asset']]
        if method == 'POST' and path == '/releases':
            self.release_exists = True
            self.draft = True
            self.body = payload['body']
            return {'id': 22, 'tag_name': self.plan.tag, 'draft': True, 'prerelease': False, 'html_url': 'release', 'target_commitish': payload['target_commitish'], 'body': self.body}
        if method == 'PATCH' and path == '/releases/22':
            if 'body' in payload:
                self.body = payload['body']
            else:
                self.draft = False
            return {'id': 22, 'tag_name': self.plan.tag, 'draft': self.draft, 'prerelease': False, 'html_url': 'release', 'body': self.body}
        if method == 'DELETE' and path.startswith('/releases/assets/'):
            self.assets = [asset for asset in self.assets if str(asset['id']) != path.rsplit('/', 1)[-1]]
            return {}
        if method == 'DELETE' and path == '/releases/23':
            self.bad_untagged_release = None
            return {}
        raise AssertionError((method, path))

    def upload(self, release_id, plan):
        self.calls.append(('UPLOAD', release_id, plan.path))
        a = self.asset()
        if self.upload_bad_digest: a['digest'] = 'sha256:' + '0' * 64
        self.assets.append(a)
        return a

    def upload_source(self, release_id, source):
        self.calls.append(('UPLOAD_SOURCE', release_id, source.asset_name))
        asset = {'id': 12, 'name': source.asset_name, 'state': 'uploaded', 'size': source.size,
                 'digest': 'sha256:' + source.sha256}
        self.assets.append(asset)
        return asset


class PublishTests(ProductFixture):
    def test_release_publishes_both_verified_assets_before_leaving_draft(self):
        plan = release.prepare_installer(self.root)
        source = release.SourceArchive(plan.version, b'archive fixture', 'fixture snapshot', 3)
        api = FakeGitHub(plan, existing=False)
        result = release.publish(plan, api, source=source)
        writes = [call for call in api.calls if call[0] != 'GET']
        self.assertEqual([call[0] for call in writes], ['POST', 'UPLOAD', 'UPLOAD_SOURCE', 'PATCH'])
        self.assertEqual(writes[1][1], writes[2][1])
        self.assertEqual({asset['Name'] for asset in result['Assets']}, {plan.asset_name, source.asset_name})
        self.assertFalse(api.draft)

    def test_resume_draft_after_source_upload_failure(self):
        plan = release.prepare_installer(self.root)
        source = release.SourceArchive(plan.version, b'archive fixture', 'fixture snapshot', 3)
        api = FakeGitHub(plan, existing=False)
        with mock.patch.object(api, 'upload_source', side_effect=release.GitHubError(502)):
            with self.assertRaises(release.GitHubError):
                release.publish(plan, api, source=source)
        self.assertTrue(api.draft)
        self.assertEqual([asset['name'] for asset in api.assets], [plan.asset_name])
        api.assets.append({'id': 13, 'name': source.asset_name, 'state': 'starter', 'size': 0, 'digest': None})
        api.calls.clear()
        release.publish(plan, api, source=source)
        self.assertEqual([call[0] for call in api.calls if call[0] != 'GET'],
                         ['DELETE', 'UPLOAD_SOURCE', 'PATCH'])

    def test_source_verification_rejects_missing_or_mismatched_zip_without_writing(self):
        plan = release.prepare_installer(self.root)
        source = release.SourceArchive(plan.version, b'archive fixture', 'fixture snapshot', 3)
        for extra in ([], [{'id': 12, 'name': source.asset_name, 'state': 'uploaded',
                            'size': source.size, 'digest': 'sha256:' + 'f' * 64}]):
            api = FakeGitHub(plan)
            api.assets.extend(extra)
            with self.assertRaises(ValueError):
                release.publish(plan, api, verify_only=True, source=source)
            self.assertTrue(all(call[0] == 'GET' for call in api.calls))

    def test_source_preparation_selects_matching_snapshot_and_excludes_personal_files(self):
        plan = release.prepare_installer(self.root)
        backups = self.root / '全部备份/创界启动器备份'
        snapshot = backups / '2026-12-12_00-00-00_北京时间'
        bundle_node = b'class ChuangJieMaterialImage: pass\n'
        files = {
            f'成品/{plan.path.name}': plan.path.read_bytes(),
            '成品/文件清单.json': json.dumps(self.manifest).encode(),
            '成品/使用说明.md': b'Public usage guide.',
            '源码/ChuangJie.Launcher.App/ChuangJie.Launcher.App.csproj':
                (self.root / '源码/ChuangJie.Launcher.App/ChuangJie.Launcher.App.csproj').read_bytes(),
            '源码/frontend/package.json': json.dumps({'version': plan.version}).encode(),
            '源码/frontend/package-lock.json': json.dumps(
                {'version': plan.version, 'packages': {'': {'version': plan.version}}}).encode(),
            '源码/frontend/settings.local.json': b'private local settings',
            '源码/frontend/.env': b'private environment values',
            '源码/frontend/dev.key': b'private key fixture',
            '源码/frontend/dist/index.html': b'generated page fixture',
            '源码/bundles/ComfyUI-ChuangJie-Material-Image/__init__.py': b'from .nodes import ChuangJieMaterialImage\n',
            '源码/bundles/ComfyUI-ChuangJie-Material-Image/nodes.py': bundle_node,
            '源码/bundles/ComfyUI-ChuangJie-Material-Image/locales/zh/nodeDefs.json':
                b'{"ChuangJieMaterialImage": {"inputs": {}, "outputs": {}}}\n',
            '源码/bundles/ComfyUI-ChuangJie-Material-Image/README.md': b'# Bundled node\n',
        }
        records = []
        for relative, content in files.items():
            path = snapshot / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
            records.append({'Path': relative, 'Size': len(content), 'SHA256': hashlib.sha256(content).hexdigest()})
        (snapshot / '备份校验.json').write_text(json.dumps(records), encoding='utf-8')
        newer = backups / '2026-12-12_01-00-00_北京时间/成品'
        newer.mkdir(parents=True)
        other_installer = {**self.manifest, 'Installer': {**self.manifest['Installer'], 'SHA256': 'f' * 64}}
        (newer / '文件清单.json').write_text(json.dumps(other_installer), encoding='utf-8')
        installer, payload, count = source_release.prepare_source(snapshot, plan.version, project_root=self.root)
        self.assertEqual(installer.sha256, plan.sha256)
        self.assertEqual(count, 8)
        stem = release.source_asset_name(plan.version).removesuffix('.zip')
        with zipfile.ZipFile(io.BytesIO(payload)) as archive:
            names = {name.removeprefix(stem + '/') for name in archive.namelist()}
            self.assertEqual(names, {
                '文档/使用说明.md',
                '源码/ChuangJie.Launcher.App/ChuangJie.Launcher.App.csproj',
                '源码/frontend/package.json',
                '源码/frontend/package-lock.json',
                '源码/bundles/ComfyUI-ChuangJie-Material-Image/__init__.py',
                '源码/bundles/ComfyUI-ChuangJie-Material-Image/nodes.py',
                '源码/bundles/ComfyUI-ChuangJie-Material-Image/locales/zh/nodeDefs.json',
                '源码/bundles/ComfyUI-ChuangJie-Material-Image/README.md',
            })

    def test_source_preparation_reports_missing_material_node_files(self):
        snapshot = self.root / 'snapshot'
        snapshot.mkdir()
        (snapshot / '备份校验.json').write_text('[]', encoding='utf-8')
        with self.assertRaisesRegex(ValueError, '缺少启动器内置节点源码：.*nodes.py'):
            source_release.prepare_source(snapshot, '0.1.3', project_root=self.root)

    def test_source_preparation_rejects_stale_material_node_distribution(self):
        plan = release.prepare_installer(self.root)
        snapshot = self.root / 'snapshot'
        files = {
            f'成品/{plan.path.name}': plan.path.read_bytes(),
            '成品/文件清单.json': json.dumps(self.manifest).encode(),
            '成品/使用说明.md': b'Public usage guide.',
            '源码/ChuangJie.Launcher.App/ChuangJie.Launcher.App.csproj':
                (self.root / '源码/ChuangJie.Launcher.App/ChuangJie.Launcher.App.csproj').read_bytes(),
            '源码/frontend/package.json': json.dumps({'version': plan.version}).encode(),
            '源码/frontend/package-lock.json': json.dumps(
                {'version': plan.version, 'packages': {'': {'version': plan.version}}}).encode(),
            '源码/bundles/ComfyUI-ChuangJie-Material-Image/__init__.py': b'from .nodes import ChuangJieMaterialImage\n',
            '源码/bundles/ComfyUI-ChuangJie-Material-Image/nodes.py': b'class ChuangJieMaterialImage: pass\n',
            '源码/bundles/ComfyUI-ChuangJie-Material-Image/locales/zh/nodeDefs.json':
                b'{"ChuangJieMaterialImage": {"inputs": {}, "outputs": {}}}\n',
            '源码/bundles/ComfyUI-ChuangJie-Material-Image/README.md': b'# Bundled node\n',
        }
        records = []
        for relative, content in files.items():
            path = snapshot / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
            records.append({'Path': relative, 'Size': len(content), 'SHA256': hashlib.sha256(content).hexdigest()})
        (snapshot / '备份校验.json').write_text(json.dumps(records), encoding='utf-8')
        canonical = self.root / '模块节点/创界素材图像节点开发/源码/ComfyUI-ChuangJie-Material-Image/nodes.py'
        canonical.parent.mkdir(parents=True)
        canonical.write_bytes(b'new authoritative source\n')

        with self.assertRaisesRegex(ValueError, 'SHA-256 不一致'):
            source_release.prepare_source(snapshot, plan.version, project_root=self.root)

    def test_source_archive_accepts_verified_webp_theme_art(self):
        source_release.audit_content('frontend/public/scenery/gold.webp', b'RIFF' + (12).to_bytes(4, 'little') + b'WEBPVP8 ' + b'gold')
        self.assertFalse(source_release.public_source(Path('frontend/public/scenery/light.webp')))
        with self.assertRaisesRegex(ValueError, 'WebP'):
            source_release.audit_content('frontend/public/scenery/aurora.webp', b'RIFF' + (12).to_bytes(4, 'little') + b'WEBPX')

    def test_source_audit_rejects_credential_in_otherwise_allowed_code(self):
        fixture = b'const apiKey = ' + b'"synthetic-value";'
        with self.assertRaisesRegex(ValueError, '凭据'):
            source_release.audit_content('frontend/src/main.ts', fixture)

    def test_release_tools_can_be_included_in_next_source_archive(self):
        for path in (SCRIPT, SCRIPT.with_name('publish_source_release.py'), Path(__file__).resolve()):
            relative = path.relative_to(SCRIPT.parents[1]).as_posix()
            source_release.audit_content(relative, path.read_bytes())

    def test_removes_exact_malformed_untagged_release_then_publishes_verified_draft(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan)
        api.draft = True
        api.assets = [{'id': 12, 'name': plan.asset_name, 'state': 'starter', 'size': plan.size, 'digest': None}]
        api.bad_untagged_release = {
            'id': 23, 'tag_name': 'untagged-' + 'c' * 20, 'name': release.release_title(plan),
            'draft': False, 'prerelease': False,
            'body': release.release_body(release.Installer(plan.version, plan.path, plan.size, '0' * 64, plan.notes)),
            'asset': {'id': 13, 'name': f'ComfyUI.-{plan.version}-win-x64-.exe', 'state': 'uploaded',
                      'size': plan.size, 'digest': 'sha256:' + plan.sha256},
        }

        result = release.publish(plan, api)

        writes = [(call[0], call[1]) for call in api.calls if call[0] in ('DELETE', 'UPLOAD', 'PATCH')]
        self.assertEqual(writes[0], ('DELETE', '/releases/23'))
        self.assertLess(writes.index(('DELETE', '/releases/23')), writes.index(('UPLOAD', 22)))
        self.assertIsNone(api.bad_untagged_release)
        self.assertEqual(result['Assets'][0]['SHA256'], plan.sha256)

    def test_preserves_unrelated_untagged_release(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan)
        api.bad_untagged_release = {
            'id': 23, 'tag_name': 'untagged-' + 'c' * 20, 'name': 'Other release',
            'draft': False, 'prerelease': False, 'body': '',
            'asset': {'id': 13, 'name': 'other.exe', 'state': 'uploaded',
                      'size': 10, 'digest': 'sha256:' + '0' * 64},
        }

        with self.assertRaises(ValueError):
            release.publish(plan, api)

        self.assertFalse(any(call[0] == 'DELETE' for call in api.calls))

    def test_existing_identical_asset_is_noop(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan)
        release.publish(plan, api)
        self.assertTrue(all(c[0] == 'GET' for c in api.calls))

    def test_installer_verification_accepts_separately_published_source(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan)
        api.assets.append({'id': 12, 'name': f'ChuangJie-ComfyUI-Launcher-{plan.version}-Source.zip',
                           'state': 'uploaded', 'size': 1024, 'digest': 'sha256:' + 'a' * 64})
        result = release.publish(plan, api, verify_only=True)
        self.assertEqual([asset['Name'] for asset in result['Assets']], [plan.asset_name])
        self.assertTrue(all(call[0] == 'GET' for call in api.calls))

    def test_new_release_uploads_only_one_full_exe(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan, existing=False)
        result = release.publish(plan, api)
        writes = [c for c in api.calls if c[0] != 'GET']
        self.assertEqual([c[0] for c in writes], ['POST', 'UPLOAD', 'PATCH'])
        self.assertEqual(writes[0][1], '/releases')
        self.assertEqual(writes[0][2]['target_commitish'], 'b' * 40)
        self.assertEqual(writes[1][2], self.exe.resolve())
        self.assertTrue(writes[0][2]['draft'])
        metadata = f'CHUANGJIE_UPDATE_V1|{plan.version}|{plan.asset_name}|{plan.size}|{plan.sha256}'
        self.assertIn(metadata, writes[0][2]['body'])
        self.assertEqual(writes[0][2]['body'], release.release_body(plan))
        self.assertEqual(writes[-1][2], {'draft': False, 'make_latest': 'true'})
        self.assertEqual(len(result['Assets']), 1)
        self.assertEqual(result['Release'], f'{release.REPOSITORY_URL}/releases/tag/{plan.tag}')

    def test_resume_draft_repairs_release_metadata_before_publish(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan)
        api.draft = True
        api.body = 'legacy release notes'
        release.publish(plan, api)
        patches = [call[2] for call in api.calls if call[0] == 'PATCH']
        self.assertEqual(patches[0], {'body': release.release_body(plan)})
        self.assertEqual(patches[1], {'draft': False, 'make_latest': 'true'})

    def test_stops_before_write_for_wrong_repo_newer_release_or_nonempty_tree(self):
        plan = release.prepare_installer(self.root)
        cases = [
            ('wrong_repo', True, True),
            ('newer', True, True),
            ('main_tree', 'c' * 40, False),
            ('tag_tree', 'c' * 40, True),
        ]
        for field, value, release_tag_exists in cases:
            with self.subTest(field=field):
                api = FakeGitHub(plan)
                setattr(api, field, value)
                api.release_tag_exists = release_tag_exists
                with self.assertRaises(ValueError): release.publish(plan, api)
                self.assertTrue(all(c[0] == 'GET' for c in api.calls))

    def test_empty_release_tag_allows_nonempty_default_branch(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan, existing=False)
        api.main_tree = 'c' * 40
        result = release.publish(plan, api)
        create = next(call for call in api.calls if call[0] == 'POST')
        self.assertEqual(create[2]['target_commitish'], 'b' * 40)
        self.assertEqual(result['Version'], plan.version)

    def test_extra_remote_attachment_or_wrong_exe_never_overwritten(self):
        plan = release.prepare_installer(self.root)
        for extra in [{'name': 'SHA256.txt'}, {'name': 'README.md'}, {'name': 'source.zip'}, {'name': 'cjl.part0000'}]:
            api = FakeGitHub(plan)
            api.assets.append(extra)
            with self.assertRaises(ValueError): release.publish(plan, api)
            self.assertTrue(all(c[0] == 'GET' for c in api.calls))
        api = FakeGitHub(plan)
        api.assets[0]['digest'] = 'sha256:' + '0' * 64
        with self.assertRaises(ValueError): release.publish(plan, api)
        self.assertTrue(all(c[0] == 'GET' for c in api.calls))

    def test_missing_tag_on_new_release_uses_verified_empty_main(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan, existing=False)
        original = api.request
        def request(method, path, payload=None):
            if path.startswith('/git/ref/tags/'): raise release.GitHubError(404)
            return original(method, path, payload)
        api.request = request
        release.publish(plan, api)
        self.assertEqual(len([c for c in api.calls if c[0] == 'UPLOAD']), 1)

    def test_verify_never_creates_or_uploads_missing_asset(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan, existing=False)
        with self.assertRaises(ValueError): release.publish(plan, api, verify_only=True)
        self.assertTrue(all(c[0] == 'GET' for c in api.calls))

    def test_detects_upload_hash_mismatch(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan, existing=False)
        api.upload_bad_digest = True
        with self.assertRaises(ValueError): release.publish(plan, api)
        self.assertTrue(api.draft)
        self.assertFalse(any(c[0] == 'PATCH' for c in api.calls))

    def test_resume_verified_draft_without_reupload(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan)
        api.draft = True
        release.publish(plan, api)
        self.assertFalse(any(c[0] == 'UPLOAD' for c in api.calls))
        self.assertFalse(any(c[0] == 'POST' for c in api.calls))
        self.assertFalse(api.draft)

    def test_interrupted_upload_reuses_draft_instead_of_creating_another(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan, existing=False)
        upload = api.upload
        def interrupted(*args):
            raise ConnectionError('interrupted before asset received')
        api.upload = interrupted
        with self.assertRaises(ConnectionError):
            release.publish(plan, api)
        self.assertTrue(api.draft)
        api.upload = upload
        release.publish(plan, api)
        self.assertEqual(len([c for c in api.calls if c[:2] == ('POST', '/releases')]), 1)
        self.assertEqual(len([c for c in api.calls if c[0] == 'UPLOAD']), 1)

    def test_replaces_only_matching_incomplete_starter_asset_in_draft(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan)
        api.draft = True
        api.assets = [{'id': 33, 'name': plan.asset_name, 'state': 'starter', 'size': plan.size, 'digest': None}]
        release.publish(plan, api)
        writes = [c[0] for c in api.calls if c[0] in ('DELETE', 'UPLOAD')]
        self.assertEqual(writes, ['DELETE', 'UPLOAD'])
        self.assertEqual(len(api.assets), 1)
        self.assertEqual(api.assets[0]['state'], 'uploaded')

    def test_replaces_all_matching_incomplete_starter_assets_in_draft(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan)
        api.draft = True
        api.assets = [
            {'id': 33, 'name': plan.asset_name, 'state': 'starter', 'size': plan.size, 'digest': None},
            {'id': 34, 'name': 'ComfyUI.-0.2.0-win-x64-.exe', 'state': 'starter', 'size': plan.size, 'digest': None},
        ]
        release.publish(plan, api)
        self.assertEqual([c[1] for c in api.calls if c[0] == 'DELETE'],
                         ['/releases/assets/33', '/releases/assets/34'])
        self.assertEqual(len(api.assets), 1)
        self.assertEqual(api.assets[0]['name'], plan.asset_name)
        self.assertEqual(api.assets[0]['state'], 'uploaded')

    def test_multiple_draft_assets_with_any_completed_asset_are_preserved(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan)
        api.draft = True
        api.assets = [
            {'id': 33, 'name': plan.asset_name, 'state': 'starter', 'size': plan.size, 'digest': None},
            api.asset(),
        ]
        with self.assertRaises(ValueError):
            release.publish(plan, api)
        self.assertFalse(any(c[0] == 'DELETE' for c in api.calls))

    def test_incomplete_asset_delete_requires_exact_draft_match(self):
        plan = release.prepare_installer(self.root)
        for field, value in [('draft', False)]:
            api = FakeGitHub(plan)
            setattr(api, field, value)
            api.assets = [{'id': 33, 'name': plan.asset_name, 'state': 'starter', 'size': plan.size, 'digest': None}]
            with self.assertRaises(ValueError):
                release.publish(plan, api)
            self.assertFalse(any(c[0] == 'DELETE' for c in api.calls))
        api = FakeGitHub(plan)
        api.draft = True
        api.assets = [{'id': 33, 'name': plan.asset_name, 'state': 'starter', 'size': plan.size + 1, 'digest': None}]
        with self.assertRaises(ValueError):
            release.publish(plan, api)
        self.assertFalse(any(c[0] == 'DELETE' for c in api.calls))

    def test_transport_rejects_forged_non_installer_plan_before_upload(self):
        plan = release.prepare_installer(self.root)
        forged = release.Installer(plan.version, self.notes, plan.size, plan.sha256, plan.notes)
        client = release.GitHubClient('test-token')
        with mock.patch.object(release, 'ROOT', self.root), mock.patch.object(release, 'prepare_installer', return_value=plan):
            with self.assertRaisesRegex(ValueError, '拒绝上传'):
                client.upload(22, forged)

    def test_upload_streams_only_verified_installer_to_fixed_asset_url(self):
        plan = release.prepare_installer(self.root)
        client = release.GitHubClient('test-token')
        payload = {'id': 31, 'name': plan.asset_name, 'state': 'uploaded', 'size': plan.size,
                   'digest': 'sha256:' + plan.sha256}
        result = (json.dumps(payload).encode() + b'\n201')
        with mock.patch.object(release, 'prepare_installer', return_value=plan):
            with mock.patch.object(release.subprocess, 'run', return_value=mock.Mock(returncode=0, stdout=result, stderr=b'')) as run:
                self.assertEqual(payload, client.upload(22, plan))
        args, kwargs = run.call_args
        command = args[0]
        self.assertEqual(command[0], 'curl.exe')
        self.assertIn('https://uploads.github.com/repos/' + release.REPO + '/releases/22/assets?name=' + plan.asset_name, command)
        self.assertEqual(kwargs['env']['CJ_GITHUB_UPLOAD_TOKEN'], 'test-token')
        if release.urllib.request.getproxies().get('https'):
            self.assertEqual(kwargs['env']['HTTPS_PROXY'], release.urllib.request.getproxies()['https'])
        self.assertTrue(any(x == '--data-binary' for x in command))

    def test_upload_retries_with_streaming_dotnet_after_curl_disconnect(self):
        plan = release.prepare_installer(self.root)
        client = release.GitHubClient('test-token')
        payload = {'id': 31, 'name': plan.asset_name, 'state': 'uploaded', 'size': plan.size,
                   'digest': 'sha256:' + plan.sha256}
        starter = {'id': 32, 'name': plan.asset_name, 'state': 'starter', 'size': plan.size, 'digest': None}
        with mock.patch.object(release, 'prepare_installer', return_value=plan):
            with mock.patch.object(release, 'list_assets', return_value=[starter]):
                with mock.patch.object(client, 'request', return_value={}) as delete:
                    with mock.patch.object(release.subprocess, 'run', side_effect=[
                            mock.Mock(returncode=56, stdout=b'', stderr=b'connection reset'),
                            mock.Mock(returncode=0, stdout=json.dumps(payload).encode() + b'\n201', stderr=b'')]) as run:
                        self.assertEqual(payload, client.upload(22, plan))
        delete.assert_called_once_with('DELETE', '/releases/assets/32')
        self.assertEqual(run.call_count, 2)
        command = run.call_args.args[0]
        kwargs = run.call_args.kwargs
        self.assertEqual(command[0], 'powershell.exe')
        self.assertIn('HttpClient', command[-1])
        self.assertIn('Add-Type -AssemblyName System.Net.Http', command[-1])
        self.assertEqual(kwargs['env']['CJ_GITHUB_UPLOAD_TOKEN'], 'test-token')
        self.assertEqual(kwargs['env']['CJ_GITHUB_UPLOAD_FILE'], str(plan.path))

    def test_upload_incomplete_curl_response_uses_dotnet_after_removing_starter(self):
        plan = release.prepare_installer(self.root)
        client = release.GitHubClient('test-token')
        starter = {'id': 32, 'name': plan.asset_name, 'state': 'starter', 'size': plan.size, 'digest': None}
        payload = {'id': 33, 'name': plan.asset_name, 'state': 'uploaded', 'size': plan.size,
                   'digest': 'sha256:' + plan.sha256}
        with mock.patch.object(release, 'prepare_installer', return_value=plan):
            with mock.patch.object(client, 'request', return_value={}) as delete:
                with mock.patch.object(release.subprocess, 'run', side_effect=[
                        mock.Mock(returncode=0, stdout=json.dumps(starter).encode() + b'\n201', stderr=b''),
                        mock.Mock(returncode=0, stdout=json.dumps(payload).encode() + b'\n201', stderr=b'')]) as run:
                    self.assertEqual(payload, client.upload(22, plan))
        self.assertEqual(run.call_count, 2)
        self.assertEqual(run.call_args.args[0][0], 'powershell.exe')
        delete.assert_called_once_with('DELETE', '/releases/assets/32')

    def test_upload_timeout_checks_draft_then_uses_dotnet_when_no_payload_was_sent(self):
        plan = release.prepare_installer(self.root)
        client = release.GitHubClient('test-token')
        payload = {'id': 31, 'name': plan.asset_name, 'state': 'uploaded', 'size': plan.size,
                   'digest': 'sha256:' + plan.sha256}
        timeout = release.subprocess.TimeoutExpired(
            ['curl.exe'], 60, output=b'', stderr=b'curl: timed out (bytes sent: 0)')
        with mock.patch.object(release, 'prepare_installer', return_value=plan):
            with mock.patch.object(release, 'list_assets', return_value=[]):
                with mock.patch.object(release.subprocess, 'run', side_effect=[
                        timeout, mock.Mock(returncode=0, stdout=json.dumps(payload).encode() + b'\n201', stderr=b'')]) as run:
                    self.assertEqual(payload, client.upload(22, plan))
        self.assertEqual(run.call_count, 2)
        self.assertEqual(run.call_args.args[0][0], 'powershell.exe')

    def test_upload_timeout_reuses_an_already_verified_draft_asset(self):
        plan = release.prepare_installer(self.root)
        client = release.GitHubClient('test-token')
        payload = {'id': 31, 'name': plan.asset_name, 'state': 'uploaded', 'size': plan.size,
                   'digest': 'sha256:' + plan.sha256}
        timeout = release.subprocess.TimeoutExpired(
            ['curl.exe'], 60, output=b'', stderr=b'curl: timed out (bytes sent: 0)')
        with mock.patch.object(release, 'prepare_installer', return_value=plan):
            with mock.patch.object(release, 'list_assets', return_value=[payload]):
                with mock.patch.object(release.subprocess, 'run', side_effect=timeout) as run:
                    self.assertEqual(payload, client.upload(22, plan))
        run.assert_called_once()

    def test_upload_timeout_with_partial_payload_stops_when_remote_state_is_unknown(self):
        plan = release.prepare_installer(self.root)
        client = release.GitHubClient('test-token')
        timeout = release.subprocess.TimeoutExpired(
            ['curl.exe'], 60, output=b'', stderr=b'curl: timed out (bytes sent: 128)')
        with mock.patch.object(release, 'prepare_installer', return_value=plan):
            with mock.patch.object(release, 'list_assets', return_value=[]):
                with mock.patch.object(release.subprocess, 'run', side_effect=timeout) as run:
                    with self.assertRaises(RuntimeError) as caught:
                        client.upload(22, plan)
        self.assertIn('状态不明确', str(caught.exception))
        run.assert_called_once()

    def test_upload_failure_reports_http_and_inner_transport_errors(self):
        plan = release.prepare_installer(self.root)
        client = release.GitHubClient('test-token')
        with mock.patch.object(release, 'prepare_installer', return_value=plan):
            with mock.patch.object(release, 'list_assets', return_value=[]):
                with mock.patch.object(release.subprocess, 'run', side_effect=[
                        mock.Mock(returncode=56, stdout=b'{"message":"upstream failed"}\n502',
                                  stderr=b'connection reset'),
                        mock.Mock(returncode=1, stdout=b'', stderr=b'System.Net.Http.HttpRequestException: refused')]):
                    with self.assertRaises(RuntimeError) as caught:
                        client.upload(22, plan)
        self.assertIn('502', str(caught.exception))
        self.assertIn('connection reset', str(caught.exception))
        self.assertIn('refused', str(caught.exception))

    def test_duplicate_drafts_stop_before_writes(self):
        plan = release.prepare_installer(self.root)
        api = FakeGitHub(plan)
        api.draft = True
        original = api.request
        def duplicate(method, path, payload=None):
            result = original(method, path, payload)
            return result * 2 if path.startswith('/releases?') else result
        api.request = duplicate
        with self.assertRaises(ValueError):
            release.publish(plan, api)
        self.assertTrue(all(c[0] == 'GET' for c in api.calls))

    def test_upload_transport_blocks_non_asset_endpoints_before_network(self):
        client = release.GitHubClient('test-token')
        for method, path, payload in [('POST', '/user/repos', {}), ('PUT', '/contents/README.md', {}), ('POST', '/git/trees', {}),
                                      ('PATCH', '/git/refs/tags/v0.1.3', {}), ('PATCH', '/releases/22', {'body': 'arbitrary'})]:
            with self.subTest(path=path), self.assertRaises(ValueError):
                client.request(method, path, payload)

    def test_transport_allows_only_targeted_release_asset_delete(self):
        client = release.GitHubClient('test-token')
        class Response:
            ok = True
            status_code = 204
            content = b''
            def json(self): return {}
        with mock.patch.object(client.session, 'request', return_value=Response()) as request:
            client.request('DELETE', '/releases/assets/33')
        self.assertIn('/releases/assets/33', request.call_args.args[1])


class EntryPointTests(unittest.TestCase):
    def test_preview_never_requests_credentials_or_network(self):
        plan = release.Installer('0.1.3', Path('fixture.exe'), 512, '0' * 64,
                                 '## 软件用途\n用途。\n\n## 本次更新\n更新。')
        with mock.patch.object(release, 'credentials', side_effect=AssertionError('credentials called')):
            with mock.patch.object(release, 'GitHubClient', side_effect=AssertionError('network called')):
                source = release.SourceArchive(plan.version, b'archive fixture', 'fixture snapshot', 3)
                with (mock.patch.object(release, 'prepare_installer', return_value=plan),
                      mock.patch.object(release, 'prepare_release_source', return_value=source)):
                    with contextlib.redirect_stdout(io.StringIO()) as output:
                        self.assertEqual(release.main([]), 0)
        self.assertEqual(json.loads(output.getvalue())['Mode'], 'preview')
        self.assertEqual(json.loads(output.getvalue())['UploadFiles'], [plan.asset_name, source.asset_name])
        self.assertIn('用途。', json.loads(output.getvalue())['ReleaseBody'])
        self.assertEqual('创界 ComfyUI 启动器 0.1.3', json.loads(output.getvalue())['ReleaseTitle'])

    def test_default_preview_offline_and_legacy_entrypoints_share_policy(self):
        source = SCRIPT.parents[1]
        for script in [SCRIPT, source / '.runtime/tools/publish_launcher_release.py', source / '.runtime/tools/upload_exe_direct.py']:
            if script != SCRIPT and not script.exists():
                continue
            result = subprocess.run([sys.executable, '-B', str(script)], text=True, capture_output=True, timeout=15, encoding='utf-8')
            if result.returncode != 0:
                self.assertRegex(result.stderr, '版本与当前源码版本不符|当前版本缺少有效的成品清单|成品提交与当前源码提交不符')
                continue
            self.assertEqual(result.returncode, 0, result.stderr)
            data = json.loads(result.stdout)
            self.assertEqual(data['Repository'], 'lefango/ChuangJie-ComfyUI-Launcher')
            self.assertEqual(len(data['UploadFiles']), 2)
            self.assertTrue(data['UploadFiles'][0].endswith('-Setup.exe'))
            self.assertTrue(data['UploadFiles'][1].endswith('-Source.zip'))
            self.assertEqual(data['Mode'], 'preview')

    def test_retired_upload_and_cleanup_tools_fail_closed(self):
        for name in ['upload_release_parts.py', 'finish_exe_only.py']:
            script = SCRIPT.parents[1] / '.runtime/tools' / name
            if not script.exists():
                self.assertFalse((SCRIPT.parent / name).exists())
                continue
            result = subprocess.run([sys.executable, '-B', str(script)], text=True, capture_output=True, timeout=15, encoding='utf-8')
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('已停用', result.stderr)


if __name__ == '__main__':
    unittest.main()
