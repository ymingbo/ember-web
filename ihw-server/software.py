"""Shared software catalog and floppy images for the web and Yuxing clients."""

import asyncio
from contextlib import closing, contextmanager
import hashlib
from pathlib import Path
import sqlite3
from urllib.parse import quote, unquote

from aiohttp import BodyPartReader, web
from aiohttp.http_exceptions import BadHttpMessage


IMAGE_SIZE = 1_474_560
CATEGORIES = ('系统', '办公', '学习', '工具', '游戏', '其他')
MACHINES = ('裕兴通用', '裕兴F型', '裕兴D型', '裕兴C型', '裕兴98型')
FIELDS = {'title', 'category', 'machine', 'description', 'published'}
COLUMNS = 'id, title, category, machine, description, filename, size, sha256, published'
NO_STORE = {'Cache-Control': 'no-store'}


def _validate(fields):
    if not fields or fields.keys() - FIELDS:
        raise web.HTTPBadRequest(text='请提供有效的软件信息字段')
    for key, value in fields.items():
        if key == 'published':
            if type(value) is not bool:
                raise web.HTTPBadRequest(text='发布状态必须为布尔值')
        elif not isinstance(value, str) or '\0' in value:
            raise web.HTTPBadRequest(text='软件信息必须为有效文本')
        else:
            try:
                value.encode('utf-8')
            except UnicodeError as error:
                raise web.HTTPBadRequest(text='文本编码无效') from error
    if 'title' in fields:
        title = fields['title'] = fields['title'].strip()
        try:
            length = len(title.encode('gb2312'))
        except UnicodeError as error:
            raise web.HTTPBadRequest(text='标题请使用 GB2312 支持的简体中文或字符') from error
        if not title.isprintable() or not 1 <= length <= 20:
            raise web.HTTPBadRequest(text='标题须为单行，长度为 1 至 20 个 GB2312 字节')
    if 'category' in fields and fields['category'] not in CATEGORIES:
        raise web.HTTPBadRequest(text='软件分类无效')
    if 'machine' in fields and fields['machine'] not in MACHINES:
        raise web.HTTPBadRequest(text='适用机型无效')


async def _upload(request):
    if request.content_type != 'multipart/form-data':
        raise web.HTTPBadRequest(text='请使用多部分表单上传镜像')
    fields = {}
    filename = None
    image = bytearray()
    remaining = 16_000
    try:
        reader = await request.multipart()
        async for part in reader:
            if not isinstance(part, BodyPartReader):
                raise web.HTTPBadRequest(text='不支持嵌套表单')
            name = part.name
            if name == 'file' and filename is None:
                filename = unquote(part.filename or '').replace('\\', '/').split('/')[-1]
                if not filename.isprintable() or Path(filename).suffix.lower() not in ('.img', '.ima'):
                    raise web.HTTPBadRequest(text='请选择 .img 或 .ima 镜像文件')
                while chunk := await part.read_chunk(65536):
                    if len(image) + len(chunk) > IMAGE_SIZE:
                        raise web.HTTPBadRequest(text='镜像必须恰好为 1474560 字节')
                    image.extend(chunk)
            elif name in FIELDS and name not in fields and part.filename is None:
                data = bytearray()
                while chunk := await part.read_chunk():
                    remaining -= len(chunk)
                    if remaining < 0:
                        raise web.HTTPBadRequest(text='软件信息过长')
                    data.extend(chunk)
                fields[name] = data.decode('utf-8')
            else:
                raise web.HTTPBadRequest(text='上传字段无效或重复')
    except (ValueError, RuntimeError, AssertionError, BadHttpMessage) as error:
        raise web.HTTPBadRequest(text='上传表单格式错误') from error
    if len(image) != IMAGE_SIZE:
        raise web.HTTPBadRequest(text='镜像必须恰好为 1474560 字节')
    if not {'title', 'category', 'machine'} <= fields.keys():
        raise web.HTTPBadRequest(text='请填写标题、分类和适用机型')
    fields.setdefault('description', '')
    if fields.get('published') not in ('true', 'false'):
        raise web.HTTPBadRequest(text='发布状态必须为 true 或 false')
    fields['published'] = fields['published'] == 'true'
    _validate(fields)
    return fields, filename, image


def _metadata(row):
    item = {key: row[key] for key in row.keys() if key != 'image'}
    item['published'] = bool(item['published'])
    return item


def _id(request):
    value = request.match_info['id']
    if not (value.isascii() and value.isdecimal() and len(value) <= 19 and 0 < int(value) < 2**63):
        raise web.HTTPNotFound(text='软件不存在')
    return int(value)


class SoftwareLibrary:
    def __init__(self, data_dir):
        self.path = Path(data_dir) / 'software' / 'software.sqlite3' if data_dir is not None else None

    @contextmanager
    def _connect(self):
        if self.path is None:
            raise web.HTTPServiceUnavailable(text='未配置软件库数据目录')
        self.path.parent.mkdir(parents=True, exist_ok=True)
        with closing(sqlite3.connect(self.path, timeout=10)) as db, db:
            # WAL：读不阻塞写。批量上传镜像时连写数分钟，无 WAL 的话期间管理台的
            # 列表读取会吃「database is locked」→ 界面显示「软件库暂时不可用」。
            db.execute('PRAGMA journal_mode=WAL')
            db.row_factory = sqlite3.Row
            db.execute('''CREATE TABLE IF NOT EXISTS software (
                id INTEGER PRIMARY KEY, title TEXT NOT NULL, category TEXT NOT NULL,
                machine TEXT NOT NULL, description TEXT NOT NULL, filename TEXT NOT NULL,
                size INTEGER NOT NULL, sha256 TEXT NOT NULL UNIQUE, published INTEGER NOT NULL,
                image BLOB NOT NULL)''')
            yield db

    def _list(self, include_hidden):
        if self.path is None:
            return []
        where = '' if include_hidden else ' WHERE published = 1'
        with self._connect() as db:
            return [_metadata(row) for row in db.execute(
                f'SELECT {COLUMNS} FROM software{where} ORDER BY id DESC')]

    def items(self):
        return self._list(False)

    def image(self, id):
        if self.path is None or type(id) is not int or not 0 < id < 2**63:
            return None
        with self._connect() as db:
            row = db.execute(f'SELECT {COLUMNS}, image FROM software WHERE id = ? AND published = 1',
                             (id,)).fetchone()
            return (_metadata(row), row['image']) if row else None

    def _save(self, fields, filename=None, image=None, *, item_id=None):
        digest = hashlib.sha256(image).hexdigest() if image is not None else None
        with self._connect() as db:
            # Serialize the capacity check and update across workers and processes.
            db.execute('BEGIN IMMEDIATE')
            if item_id is None:
                if db.execute('SELECT 1 FROM software WHERE sha256 = ?', (digest,)).fetchone():
                    raise web.HTTPConflict(text='该镜像已存在')
            else:
                row = db.execute(f'SELECT {COLUMNS} FROM software WHERE id = ?', (item_id,)).fetchone()
                if row is None:
                    raise web.HTTPNotFound(text='软件不存在')
                fields = {**_metadata(row), **fields}
            if fields['published']:
                count = db.execute('SELECT COUNT(*) FROM software WHERE published = 1 '
                                   'AND category = ? AND id != ?', (fields['category'], item_id or 0)).fetchone()[0]
                if count >= 30:
                    raise web.HTTPConflict(text='每个分类最多发布 30 款软件')
            if item_id is None:
                item_id = db.execute('''INSERT INTO software
                    (title, category, machine, description, published, filename, size, sha256, image)
                    VALUES (:title, :category, :machine, :description, :published, :filename, :size, :sha256, :image)''',
                    dict(fields, filename=filename, size=len(image), sha256=digest, image=image)).lastrowid
            else:
                db.execute('''UPDATE software SET title=:title, category=:category, machine=:machine,
                              description=:description, published=:published WHERE id=:id''', fields)
            return _metadata(db.execute(f'SELECT {COLUMNS} FROM software WHERE id = ?', (item_id,)).fetchone())

    def register(self, app, authorize):
        async def storage(function, *args, **kwargs):
            try:
                return await asyncio.to_thread(function, *args, **kwargs)
            except (OSError, sqlite3.Error) as error:
                raise web.HTTPServiceUnavailable(text='软件库暂时不可用') from error

        async def listing(request):
            return web.json_response({'items': await storage(self.items)}, headers=NO_STORE)

        async def admin_listing(request):
            authorize(request)
            return web.json_response({'items': await storage(self._list, True)}, headers=NO_STORE)

        async def download(request):
            result = await storage(self.image, _id(request))
            if result is None:
                raise web.HTTPNotFound(text='软件不存在')
            item, data = result
            disposition = "attachment; filename*=UTF-8''" + quote(item['filename'], safe='')
            return web.Response(body=data, content_type='application/octet-stream',
                                headers={**NO_STORE, 'Content-Disposition': disposition})

        async def create(request):
            authorize(request)
            item = await storage(self._save, *await _upload(request))
            return web.json_response(item, status=201)

        async def edit(request):
            authorize(request)
            item_id = _id(request)
            try:
                fields = await request.json()
            except web.HTTPRequestEntityTooLarge as error:
                raise web.HTTPRequestEntityTooLarge(max_size=request.client_max_size, text='软件信息过长') from error
            except (ValueError, LookupError, RecursionError) as error:
                raise web.HTTPBadRequest(text='无效的 JSON') from error
            if not isinstance(fields, dict):
                raise web.HTTPBadRequest(text='请提交 JSON 对象')
            _validate(fields)
            return web.json_response(await storage(self._save, fields, item_id=item_id))

        app.router.add_get('/api/software', listing)
        app.router.add_get('/api/software/{id}/image', download)
        app.router.add_get('/api/admin/software', admin_listing)
        app.router.add_post('/api/admin/software', create)
        app.router.add_patch('/api/admin/software/{id}', edit)
