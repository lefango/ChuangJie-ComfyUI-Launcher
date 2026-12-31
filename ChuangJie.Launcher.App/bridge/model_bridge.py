"""Model manager bridge: scoped, revision-checked metadata plus registered-root moves.

The launcher reuses the installed shared LoRA service's transactional storage and
filesystem primitives, but keeps model metadata in three separate libraries so a
main model, text encoder, or VAE can never inherit another scope's categories.
"""
import base64
from contextlib import redirect_stdout
import hashlib
import json
import os
from pathlib import Path
import re
import sys

# Windows portable Python uses a ._pth file that omits the script directory.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import lora_bridge as base

READS = {'describe', 'library', 'cover'}
WRITES = {'model', 'category', 'covers', 'prepare-folder'}
CATEGORY_SCOPE = 'model'
SCOPES = {
    'model': {'folders': ('diffusion_models',), 'label': '主模型'},
    'clip': {'folders': ('text_encoders', 'clip'), 'label': 'CLIP 文本编码器'},
    'vae': {'folders': ('vae',), 'label': 'VAE'},
}
EXTENSIONS = {'.safetensors', '.ckpt', '.pt', '.pt2', '.pth', '.bin', '.pkl', '.sft', '.gguf'}
TEXT_FILES = {'备注.txt': 'notes'}

BridgeError = base.BridgeError


class Invalid(ValueError):
    pass


class Conflict(Invalid):
    pass


class Missing(Invalid):
    pass


def text(value, label, limit=8192, required=False):
    if not isinstance(value, str) or len(value) > limit:
        raise Invalid(f'{label}必须是长度不超过 {limit} 的文本')
    if required and not value.strip():
        raise Invalid(f'{label}不能为空')
    return value.strip()


def filename(value):
    value = text(value, '模型文件名', 1024, True).replace('\\', '/')
    if any(part in ('', '.', '..') for part in value.split('/')) or re.search(r'[:\x00-\x1f]', value):
        raise Invalid('模型文件名必须是注册目录内的相对路径')
    return value


def component(value):
    if (not isinstance(value, str) or not value or value in ('.', '..')
            or value != value.strip() or value.endswith('.') or len(value) > 128
            or re.search(r'[<>:"/\\|?*\x00-\x1f]', value)
            or value.split('.')[0].upper() in {
                'CON', 'PRN', 'AUX', 'NUL',
                *(f'COM{i}' for i in range(1, 10)),
                *(f'LPT{i}' for i in range(1, 10)),
            }):
        raise Invalid('名称不能用作文件夹名，请去掉路径符号、保留名称或首尾空格（最多128字符）')
    return value


def reject(code, message):
    raise BridgeError(code, message)


def scope_of(request, query):
    scope = request.get('scope', query.get('scope'))
    if not isinstance(scope, str) or scope not in SCOPES or query.get('scope', scope) != scope:
        reject('INVALID_SCOPE', '模型库类型无效')
    return scope


def registered_roots(paths, scope):
    result = []
    legacy_unet = None
    if scope == 'model' and getattr(paths, 'models_dir', None):
        legacy_unet = (Path(paths.models_dir)/'unet').absolute()
    for folder in SCOPES[scope]['folders']:
        try:
            values = paths.get_folder_paths(folder)
        except KeyError:
            values = []
        if folder == 'clip':
            registry = getattr(paths, 'folder_names_and_paths', {})
            values = [*values, *registry.get('clip', ([],))[0]]
        for value in values:
            if legacy_unet is not None and Path(value).absolute() == legacy_unet:
                continue
            path = Path(value).resolve()
            if path not in result:
                result.append(path)
    if not result:
        reject('ENVIRONMENT_MISMATCH', SCOPES[scope]['label']+' 根目录缺失')
    if any(a != b and a.is_relative_to(b) for a in result for b in result):
        reject('ENVIRONMENT_MISMATCH', SCOPES[scope]['label']+' 根目录存在嵌套')
    # Prefer the launcher's registered shared folder for new categories.
    # Keep every environment-specific root searchable.
    shared = getattr(paths, '_launcher_mods', None)
    if shared:
        preferred = shared / SCOPES[scope]['folders'][0]
        if preferred in result:
            result.remove(preferred)
            result.insert(0, preferred)
    return result


def describe_identity(paths, scope, user='default', comfy=None, service_path=None):
    if (not isinstance(user, str) or not user or user.startswith('__')
            or any(x in user for x in ('/', '\\', ':', '..', '\0'))):
        reject('INVALID', '无效用户')
    comfy = str(Path(comfy or Path(paths.__file__).parent).resolve())
    directory = Path(paths.get_user_directory()).resolve()
    roots = [str(path) for path in registered_roots(paths, scope)]
    environment_key = hashlib.sha256(os.path.normcase(comfy).encode()).hexdigest()
    library = directory/user/'unified-model-loader-test'/'model-manager'/environment_key/scope
    return {
        'protocol': 2, 'scope': scope, 'comfyPath': comfy,
        'userDirectory': str(directory), 'userId': user,
        'libraryPath': str(library), 'roots': roots,
        'servicePath': str(Path(service_path or Path(__file__).parent).resolve()),
        'environmentLockPath': str(Path(comfy)/'.chuangjie-lora-environment.lock'),
        'capabilities': {
            'crossProcessLock': True, 'offlineProofRequired': True,
            'stableCategoryIdRequired': True, 'requestReceipts': False,
            'modelScopes': list(SCOPES),
        },
    }


def check_expected_identity(request, identity):
    expected = request.get('expectedIdentity')
    if expected is None:
        return
    if not isinstance(expected, dict) or expected.get('scope') != identity.get('scope'):
        reject('ENVIRONMENT_MISMATCH', '模型库类型或位置已变化，未写入；请重新读取')
    base.check_expected_identity(request, identity, '模型')


def load_paths(request):
    comfy, paths, args = base.load_paths(request)
    if callable(getattr(paths, 'get_output_directory', None)):
        output_option = getattr(args, 'output_directory', None) or request.get('outputDirectory')
        output = base.absolute(output_option, comfy) if output_option else Path(paths.get_output_directory())
        for folder, name in [('diffusion_models', 'diffusion_models'), ('clip', 'clip'), ('vae', 'vae')]:
            paths.add_model_folder_path(folder, str(output/name))
    return comfy, paths, args


class Catalog:
    """Scoped registered roots; never accepts a path outside those roots."""
    def __init__(self, paths, scope):
        self.paths = paths
        self._roots = registered_roots(paths, scope)

    def roots(self):
        return self._roots

    def refresh(self):
        return self.scan(True)

    def scan(self, refresh=False):
        del refresh
        names = set()
        for root in self.roots():
            if not root.is_dir():
                continue
            visited = set()
            for directory, dirs, files in os.walk(root, followlinks=True):
                actual = Path(directory).resolve()
                if actual in visited:
                    dirs[:] = []
                    continue
                visited.add(actual)
                for value in files:
                    path = Path(directory)/value
                    if path.is_file() and path.suffix.lower() in EXTENSIONS:
                        names.add(path.relative_to(root).as_posix())
        return names

    def resolve(self, name):
        name = filename(name)
        matches = self.matches(name)
        if len(matches) > 1:
            raise Conflict('多个模型根目录存在相同相对路径，请先处理重复文件：'+name)
        if not matches:
            raise Missing('找不到模型文件：'+name)
        return matches[0]

    def matches(self, name):
        return [root/name for root in self.roots()
                if (root/name).is_file() and Path(name).suffix.lower() in EXTENSIONS]


class StoreMixin:
    def save_model(self, value, root):
        name = filename(value.get('file'))
        with self.connect() as db:
            existing = next((row for row in self._list(db, 'model') if row['file'] == name), None)
            if existing and existing.get('root') != root:
                raise Conflict('原文件所在的模型根目录已变化，请刷新核对。')
            body = {
                'file': name,
                'root': root,
                'modelId': existing['modelId'] if existing else hashlib.sha256(
                    (root+'\0'+name).encode()).hexdigest(),
                'name': text(value.get('name', name), '名称', 256, True),
                'notes': text(value.get('notes', ''), '备注', 32000),
                'categories': self._categories(db, value.get('categories', []), CATEGORY_SCOPE),
                'cover': self._cover(value.get('cover')),
            }
            return self._put(db, 'model', name, body, value.get('revision'))

    def save_category(self, value):
        key = text(value.get('id', ''), '分类 ID', 128, True)
        if value.get('scope') not in (None, CATEGORY_SCOPE):
            raise Invalid('分类所属库无效')
        parent = value.get('parent')
        if parent is not None:
            parent = text(parent, '父分类 ID', 128, True)
        with self.connect() as db:
            cats = {c['id']: c for c in self._list(db, 'category')}
            if key in cats and cats[key]['scope'] != CATEGORY_SCOPE:
                raise Invalid('不能把分类移动到另一个库')
            cursor, visited = parent, {key}
            while cursor:
                if cursor in visited:
                    raise Invalid('不能将分类移入自身或子分类')
                visited.add(cursor)
                item = cats.get(cursor)
                if not item or item['scope'] != CATEGORY_SCOPE:
                    raise Invalid('父分类不存在或属于另一个库')
                cursor = item['parent']
            body = {'name': text(value.get('name'), '分类名称', 128, True),
                    'scope': CATEGORY_SCOPE, 'parent': parent}
            body['cover'] = self._cover(value['cover']) if 'cover' in value else cats.get(key, {}).get('cover')
            if any(c['id'] != key and c['parent'] == parent and c['scope'] == CATEGORY_SCOPE
                   and c['name'] == body['name'] for c in cats.values()):
                raise Invalid('同一目录已有同名分类')
            return self._put(db, 'category', key, body, value.get('revision'))


class FilesystemMixin:
    def roots(self):
        return self.catalog.roots()

    def physical(self, name):
        return self.catalog.matches(name)

    def companions(self, source):
        weights = [p for p in source.parent.iterdir()
                   if p.suffix.lower() in EXTENSIONS and p.is_file()]
        selected, ambiguous = [], []
        for path in source.parent.iterdir():
            if not path.is_file() or path.suffix.lower() not in {
                    '.png', '.jpg', '.jpeg', '.webp', '.json', '.txt', '.yaml', '.yml'}:
                continue
            owners = [p for p in weights
                      if path.name.startswith(p.stem+'.') or path.name.startswith(p.name+'.')]
            if source in owners:
                (selected if len(owners) == 1 else ambiguous).append(path)
            elif not owners and path.name in TEXT_FILES:
                ambiguous.append(path)
        return sorted(selected), sorted(ambiguous)

    def category_parts(self, ident, categories):
        lookup = {c['id']: c for c in categories if c['scope'] == CATEGORY_SCOPE}
        parts, seen = [], set()
        while ident:
            if ident in seen or ident not in lookup:
                raise Invalid('分类层级不存在或形成循环，请刷新资料')
            seen.add(ident)
            item = lookup[ident]
            parts.insert(0, component(item['name']))
            ident = item['parent']
        return parts

    def ensure_categories(self, tx, root, categories, ident=None):
        path = root
        lookup = {c['id']: c for c in categories if c['scope'] == CATEGORY_SCOPE}
        chain = []
        while ident:
            c = lookup[ident]
            chain.insert(0, c)
            ident = c['parent']
        if not chain:
            chain = [{'name': '未分类', 'id': '__uncategorized', 'cover': None}]
        for cat in chain:
            path /= component(cat['name'])
            if cat['id'] != '__uncategorized' and path.is_dir() and not self.marker(path) and any(path.iterdir()):
                raise Conflict('已有未托管的分类目录，未合并：'+str(path))
            tx.mkdir(path)
            self.mark(tx, path, 'category', cat['id'], cat.get('cover'))

    def text_plan(self, directory, record, marker, companions=None):
        owned = (marker or {}).get('texts', {})
        if not isinstance(owned, dict):
            raise Conflict('文档同步标记损坏，未改动：'+str(directory))
        result = []
        for name, field in TEXT_FILES.items():
            path = directory/name
            self.safe(path)
            existing = (companions or {}).get(name, path)
            self.safe(existing)
            if existing.exists() and not existing.is_file():
                raise Conflict('文档位置被其他项目占用：'+str(existing))
            data = record.get(field, '').encode('utf-8')
            wanted = hashlib.sha256(data).hexdigest()
            current = digest(existing) if existing.exists() else None
            if current is not None and current != wanted and current != owned.get(name):
                raise Conflict('已有独立或外部修改的文档，未覆盖：'+str(existing))
            result.append((path, data, current, wanted))
        return result

    def rekey(self, db, old, new):
        if old == new:
            return
        if db.execute("SELECT 1 FROM records WHERE kind='model' AND id=?", (new,)).fetchone():
            raise Conflict('新路径已有独立资料，未合并：'+new)
        row = db.execute("SELECT body FROM records WHERE kind='model' AND id=?", (old,)).fetchone()
        if row:
            body = json.loads(row[0])
            body['file'] = new
            db.execute("UPDATE records SET id=?,body=? WHERE kind='model' AND id=?",
                       (new, json.dumps(body, ensure_ascii=False), old))

    def move_model(self, tx, db, record, categories):
        source, target, root = self.target(record, categories)
        new = target.relative_to(root).as_posix()
        if new != record['file'] and self.catalog.matches(new):
            raise Conflict('其他模型根已存在相同相对路径，未移动：'+new)
        ids = record.get('categories', [])
        self.ensure_categories(tx, root, categories, ids[0] if ids else None)
        owned = self.marker(source.parent)
        dedicated = owned and owned.get('kind') == 'model' and owned.get('id') == source.name
        if source.parent != target.parent:
            if target.parent.exists():
                raise Conflict('模型文件夹已存在，未覆盖：'+str(target.parent))
            if dedicated:
                if any(p != source and p.is_file() and p.suffix.lower() in EXTENSIONS for p in source.parent.rglob('*')):
                    raise Conflict('模型独立文件夹中存在其他权重，请先分开整理')
                for path in source.parent.rglob('*'):
                    self.safe(path)
                tx.move(source.parent, target.parent)
            else:
                tx.mkdir(target.parent)
                for sidecar in self.companions(source)[0]:
                    tx.move(sidecar, target.parent/sidecar.name)
                tx.move(source, target)
        elif not dedicated:
            if owned or any(p != source and p.suffix.lower() in EXTENSIONS for p in source.parent.iterdir()):
                raise Conflict('目标目录不是独立模型目录，请调整显示名称')
        self.mark(tx, target.parent, 'model', source.name, record.get('cover'))
        self.sync_texts(tx, target.parent, record)
        self.rekey(db, record['file'], new)
        return {'old_file': record['file'], 'file': new}

    def save_model(self, body):
        with self.transaction() as (tx, db):
            source = self.catalog.resolve(body.get('file'))
            root = str(self.safe(source))
            saved = self.store.save_model(body, root)
            move = self.move_model(tx, db, saved, self.store.list('category'))
            result = self.store.get('model', move['file'])
        return dict(result, id=result['modelId'], old_file=move['old_file'],
                    moves=[move] if move['old_file'] != move['file'] else [])

    def save_category(self, body):
        with self.transaction() as (tx, db):
            before = self.store.list('category')
            old = next((c for c in before if c['id'] == body.get('id')), None)
            saved = self.store.save_category(body)
            after = self.store.list('category')
            if any(c['id'] != saved['id'] and c['scope'] == CATEGORY_SCOPE
                   and c['parent'] == saved['parent']
                   and c['name'].casefold() == saved['name'].casefold() for c in after):
                raise Conflict('同一目录已存在同名分类（不区分大小写）')
            new_parts = self.category_parts(saved['id'], after)
            moves = []
            names = self.catalog.scan(True)
            roots = self.roots()
            for root in roots:
                target = root.joinpath(*new_parts)
                source = root.joinpath(*self.category_parts(old['id'], before)) if old else None
                if source and source != target and source.is_dir():
                    if old['name'] == '未分类' and old['parent'] is None:
                        raise Conflict('该目录与系统未分类共用，请先把模型分到其他分类后再重命名')
                    marker = self.marker(source)
                    if (not marker or marker.get('kind') != 'category'
                            or marker.get('id') != saved['id']):
                        raise Conflict('原分类目录尚未托管，请先整理本地文件：'+str(source))
                    if target.exists():
                        raise Conflict('目标分类目录已存在，未合并：'+str(target))
                    old_prefix = source.relative_to(root).as_posix()+'/'
                    new_prefix = target.relative_to(root).as_posix()+'/'
                    for path in source.rglob('*'):
                        self.safe(path)
                    for name in names:
                        if name.startswith(old_prefix):
                            self.physical(name)
                            resolved = self.catalog.resolve(name).absolute()
                            if self.safe(resolved) == root:
                                new = new_prefix+name[len(old_prefix):]
                                if self.catalog.matches(new):
                                    raise Conflict('其他模型根已存在相同相对路径：'+new)
                                self.rekey(db, name, new)
                                moves.append({'old_file': name, 'file': new})
                    tx.move(source, target)
                if root == roots[0] or target.exists():
                    self.ensure_categories(tx, root, after, saved['id'])
        return dict(saved, moves=moves)


class Library:
    def __init__(self, store, catalog, filesystem, writable):
        self.store, self.catalog, self.filesystem = store, catalog, filesystem
        self.writable = writable

    def query(self, query):
        if not isinstance(query, dict):
            raise Invalid('query 必须是 JSON 对象')
        category = query.get('category', '')
        text_query = query.get('q', '')
        offset, limit = int(query.get('offset', 0)), int(query.get('limit', 48))
        if (not isinstance(category, str) or not isinstance(text_query, str)
                or len(text_query) > 200 or type(offset) is not int or offset < 0
                or type(limit) is not int or not 1 <= limit <= 200):
            raise Invalid('分页或筛选参数无效')
        if self.writable:
            self.filesystem.recover_pending()
        names = self.catalog.scan(True)
        records = {r['file']: r for r in self.store.list('model')}
        categories = self.store.list('category')
        folders = {'/'.join(self.filesystem.category_parts(c['id'], categories)).casefold(): c['id']
                   for c in categories if c['scope'] == CATEGORY_SCOPE}
        items = []
        for name in sorted(set(names) | set(records), key=str.casefold):
            matches = self.catalog.matches(name)
            root = str(next((root for root in self.catalog.roots()
                             if matches and matches[0].is_relative_to(root)), ''))
            record = records.get(name, {
                'file': name, 'modelId': hashlib.sha256((root+'\0'+name).encode()).hexdigest(),
                'name': Path(name).stem, 'notes': '',
                'categories': [], 'cover': None, 'revision': 0,
            })
            if matches and not record['categories']:
                # Manual imports have no database record. Match the deepest ancestor.
                for parent in Path(name).parents:
                    ident = folders.get(parent.as_posix().casefold())
                    if ident:
                        record = dict(record, categories=[ident])
                        break
            missing = not matches or ('root' in record and record['root'] != root)
            items.append(dict(record, id=record['modelId'], missing=missing, ambiguous=len(matches)>1))
        if category == 'uncategorized':
            items = [i for i in items if not i['categories']]
        elif category:
            valid = {c['id'] for c in categories if c['scope'] == CATEGORY_SCOPE}
            if category not in valid:
                raise Invalid('分类不存在，请刷新')
            items = [i for i in items if category in i['categories']]
        if text_query:
            words = text_query.casefold().split()
            items = [i for i in items if all(w in ' '.join(
                str(i.get(k, '')) for k in ('name', 'file', 'notes')).casefold()
                for w in words)]
        root = self.catalog.roots()[0]
        missing_dirs = root.parent.name == 'mods' and any(
            not root.joinpath(*self.filesystem.category_parts(ident, categories)).exists()
            for ident in folders.values())
        return {
            'missingFolders': missing_dirs,
            'items': items[offset:offset+limit], 'total': len(items),
            'categories': categories, 'offset': offset, 'limit': limit,
        }


def execute(request):
    if not isinstance(request, dict):
        reject('INVALID', '请求必须是 JSON 对象')
    operation = request.get('operation')
    if not isinstance(operation, str) or operation not in READS | WRITES:
        reject('INVALID_OPERATION', '不支持的模型操作')
    body = request.get('body') or {}
    query = request.get('query') or {}
    if not isinstance(body, dict) or not isinstance(query, dict):
        reject('INVALID', 'body 和 query 必须是 JSON 对象')
    scope = scope_of(request, query)
    comfy, paths, args = load_paths(request)
    service_path, module = base.load_service(paths, args)
    upgraded = all((service_path/(name+'.py')).is_file()
                   for name in ('identity', 'process_lock', 'filesystem', 'storage'))
    identity = describe_identity(paths, scope, request.get('userId', 'default'),
                                 comfy, service_path)
    if operation == 'describe':
        return identity
    if not upgraded:
        reject('SERVICE_UPGRADE_REQUIRED', '请升级所选环境的创界共享服务后再管理模型')
    check_expected_identity(request, identity)
    pending = operation == 'library' and any(
        json.loads(path.read_text(encoding='utf-8')).get('status') == 'applying'
        for path in (Path(identity['libraryPath'])/'migrations').glob('*/journal.json'))
    writable = operation in WRITES or pending
    if writable and request.get('expectedIdentity') is None:
        reject('ENVIRONMENT_MISMATCH', '写入模型资料前必须核对当前模型库身份')
    if pending and not request.get('offlineProof'):
        reject('RECOVERY_REQUIRED', '模型资料库有未完成事务；请停止环境并提供停机证明后刷新')
    if writable:
        previous_identity = request['expectedIdentity']
        lock = module('process_lock').FileLock(identity['environmentLockPath'])
        try:
            lock.acquire(timeout=0)
        except TimeoutError:
            reject('SERVER_RUNNING', '环境正在启动、运行或提交资料，请保留草稿')
        try:
            locked_comfy, paths, args = load_paths(request)
            service_path, module = base.load_service(paths, args)
            identity = describe_identity(paths, scope, request.get('userId', 'default'),
                                         locked_comfy, service_path)
            if os.path.normcase(str(locked_comfy)) != os.path.normcase(str(comfy)):
                reject('ENVIRONMENT_MISMATCH', '环境目录已变化，未写入')
            check_expected_identity(dict(request, expectedIdentity=previous_identity), identity)
            ensure_disjoint_roots(paths, identity)
            try:
                base.check_stopped(request, comfy, __file__)
            except BridgeError as exc:
                if pending:
                    reject('RECOVERY_REQUIRED',
                           '未完成事务不能在停机证明不足时恢复：'+str(exc))
                raise
            return dispatch(module, paths, identity, operation, body, query, True)
        finally:
            lock.release()
    return dispatch(module, paths, identity, operation, body, query, False)


def ensure_disjoint_roots(paths, identity):
    roots = [Path(root) for root in identity['roots']]
    other_folders = {'loras', 'checkpoints'}
    if isinstance(getattr(paths, 'folder_names_and_paths', None), dict):
        other_folders.update(paths.folder_names_and_paths)
    other_folders.difference_update(SCOPES[identity['scope']]['folders'])
    if identity['scope'] == 'model':
        other_folders.discard('unet')
    for folder in other_folders:
        if folder in {'custom_nodes', 'configs'}:
            continue
        try:
            others = paths.get_folder_paths(folder)
        except KeyError:
            continue
        for value in others:
            other = Path(value).resolve()
            if any(other.is_relative_to(root) or root.is_relative_to(other) for root in roots):
                reject('CONFLICT', '模型注册根与其他类型的目录重叠，请先调整模型路径配置：'+str(other))


def build_types(module):
    Storage = module('storage').Store
    Filesystem = module('filesystem').Filesystem

    class ModelStore(StoreMixin, Storage):
        pass

    class ModelFilesystem(FilesystemMixin, Filesystem):
        def __init__(self, store, catalog, idle_check, scope):
            Filesystem.__init__(self, store, catalog, idle_check)
            self.scope = scope

    return ModelStore, ModelFilesystem


def dispatch(module, paths, identity, operation, body, query, writable):
    ModelStore, ModelFilesystem = build_types(module)
    store = ModelStore(identity['libraryPath'], readonly=not writable)
    catalog = Catalog(paths, identity['scope'])
    filesystem = ModelFilesystem(store, catalog, lambda: writable, identity['scope'])
    if operation == 'prepare-folder':
        # Only the host can invoke this operation. Resolve the category ID from
        # current metadata under the environment lock, never from a supplied path.
        root = catalog.roots()[0]
        if root.parent.name != 'mods' or root.name != SCOPES[identity['scope']]['folders'][0]:
            raise Invalid('共享模型目录尚未注册，请刷新环境')
        ident = body.get('category')
        with filesystem.transaction() as (tx, db):
            categories = store.list('category')
            for item in categories:
                if item['scope'] != CATEGORY_SCOPE or (ident is not None and item['id'] != ident):
                    continue
                target = root.joinpath(*filesystem.category_parts(item['id'], categories))
                filesystem.safe(target)
                if not target.exists():
                    filesystem.ensure_categories(tx, root, categories, item['id'])
            parts = filesystem.category_parts(ident, categories) if ident else []
        return {'parts': parts}
    if operation == 'library':
        return Library(store, catalog, filesystem, writable).query(query)
    if operation == 'covers':
        data = body.get('data')
        if not isinstance(data, str) or len(data) > 11200000:
            reject('INVALID', '封面 data 必须是最多 8 MB 图片的 base64')
        with store.lock:
            return {'cover': module_cover(store, base64.b64decode(data, validate=True))}
    if operation == 'cover':
        key = store._cover(body.get('key'))
        if not key:
            reject('INVALID', '缺少封面 key')
        data = (store.root/'covers'/key).read_bytes()
        return {'data': base64.b64encode(data).decode('ascii'), 'mime': 'image/png'}
    if operation == 'model':
        return filesystem.save_model(body)
    if operation == 'category':
        if not body.get('id'):
            reject('INVALID', '创建分类必须提供稳定的客户端 id')
        return filesystem.save_category(body)
    reject('INVALID_OPERATION', '不支持的模型操作')


def module_cover(store, data):
    # The installed service's cover helper is loaded with the same Store root.
    from _cj_lora_bridge_service.covers import save_cover
    return save_cover(store.root, data)


def digest(path):
    value = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(1024*1024), b''):
            value.update(block)
    return value.hexdigest()


def main():
    for stream in (sys.stdin, sys.stdout, sys.stderr):
        if hasattr(stream, 'reconfigure'):
            stream.reconfigure(encoding='utf-8')
    try:
        data = sys.stdin.buffer.read(base.MAX_REQUEST+1)
        if len(data) > base.MAX_REQUEST:
            reject('INVALID', '请求过大')
        request = json.loads(data.decode('utf-8-sig'))
        with redirect_stdout(sys.stderr):
            result = execute(request)
        response = {'ok': True, 'result': result}
    except Exception as exc:
        code = getattr(exc, 'code', None) or {
            'Conflict': 'CONFLICT', 'Missing': 'NOT_FOUND',
            'Invalid': 'INVALID', 'TimeoutError': 'BUSY',
            'OperationalError': 'STORAGE_ERROR',
        }.get(type(exc).__name__, 'BRIDGE_ERROR')
        response = {'ok': False, 'error': str(exc).replace('LoRA 根目录', '模型根目录')
                    .replace('LoRA 目录', '模型目录'), 'code': code}
    except SystemExit:
        response = {'ok': False, 'error': '所选环境启动配置无法解析',
                    'code': 'INVALID_ARGUMENTS'}
    print(json.dumps(response, ensure_ascii=False, allow_nan=False), flush=True)


if __name__ == '__main__':
    main()
