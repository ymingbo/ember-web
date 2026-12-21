"""Serve the iHW reconstruction dashboard and binary WebSocket endpoint."""

import argparse
from base64 import b64decode, b64encode
from binascii import Error as Base64Error
from collections import deque
from dataclasses import dataclass, field
from hashlib import sha256
from secrets import token_urlsafe
from time import monotonic
import asyncio
import hmac
import os
import sqlite3
from pathlib import Path
from urllib.parse import urlsplit

from aiohttp import ClientError, WSMsgType, web

from server import DOCUMENTS, END, STOCK_FILENAME, IDLE_TIMEOUT_SECONDS, MAX_COMPOSE_BYTES, MAX_LINE_BYTES, STOCK_DOCUMENT, Phase, Session, library_prompt, local_browser_page
from node_state import MAX_MESSAGE_BYTES, NAME, NodeState, OnlineUser, guest_text
from accounts import Accounts
from external_web import fetch_page
from forum import Forum
from station_mail import MAX_ATTACHMENT_BYTES, Mailbox, guest_message
from zmodem import Download, Upload, disk_parts
from software import SoftwareLibrary, IMAGE_SIZE, CATEGORIES

# The original 「文件库管理」 window lists every entry as
#   <file name><size><description>
# with the name padded to 16 bytes and the size to 11.  The guest re-lays the
# columns out itself, so the server only has to hand over the three fields.
LIBRARY_NAME_WIDTH = 16
LIBRARY_SIZE_WIDTH = 11
LIBRARY_ROW_WIDTH = 30


def library_row(name: bytes, size: bytes, description: bytes) -> bytes:
    """Build one row of the original file-library listing."""
    return (name.ljust(LIBRARY_NAME_WIDTH) + size.ljust(LIBRARY_SIZE_WIDTH)
            + description).ljust(LIBRARY_ROW_WIDTH)


def library_listing(items, category=None) -> bytes:
    """Render the file-library listing the guest expects, plus its catalogue."""
    rows = []
    for item in items:
        if category and item["category"] != category:
            continue
        token = f"I{item['id']:07X}.IMG".encode("ascii")
        title = item["title"].replace("~", "-").encode("gb2312")[:11]
        rows.append((token, library_row(token, b"1.44M", title)))
        if len(rows) == 50:
            break
    return rows


MAX_SESSIONS = 16
CHAT_PROTOCOL = "ihw-chat-v1"
COMPOSE_PROTOCOL = "ihw-compose-v1"
MANAGEMENT_PROTOCOL = "ihw-management-v1"
TRANSFER_PROTOCOL = "ihw-transfer-v1"
NATIVE = "ihw-native-v3"
DISK_PROTOCOL = "ihw-disk-v1"
DISK_LOCAL_PROTOCOL = "ihw-disk-v2"
SITE_COOKIE = "ihw_site_session"
SITE_SESSION_SECONDS = 7 * 24 * 60 * 60
MAX_SITE_SESSIONS = 2048
LOOPBACK_HOSTS = {"localhost", "127.0.0.1", "::1"}
DASHBOARD = Path(__file__).with_name("index.html")


def is_web_origin(origin: str) -> bool:
    try:
        url = urlsplit(origin)
        return bool(url.scheme in ("http", "https") and url.hostname
                    and url.username is None and url.password is None
                    and origin == f"{url.scheme}://{url.netloc}" and url.port != 0)
    except ValueError:
        return False


@dataclass
class SiteSession:
    name: str
    expires_at: float
    sockets: set[web.WebSocketResponse] = field(default_factory=set)


def same_site_origin(request):
    origin = request.headers.get("Origin", "")
    if (origin not in (f"http://{request.host}", f"https://{request.host}")
            or not is_web_origin(origin)
            or request.headers.get("Sec-Fetch-Site", "same-origin") != "same-origin"
            or (request.secure and not origin.startswith("https://"))):
        raise web.HTTPForbidden(text="请从复活站首页操作")
    return urlsplit(origin)


def create_app(origins: frozenset[str], username: bytes, password: bytes, *, data_dir: Path | None = None, admin_token: str = "") -> web.Application:
    app = web.Application(client_max_size=16000)
    active = set()
    node = NodeState(data_dir)
    accounts = Accounts(data_dir, username, password)
    forum = Forum(data_dir)
    board = Forum(data_dir, board=True)
    discussions = {"forum": forum, "board": board}
    mail = Mailbox(accounts)
    software = SoftwareLibrary(data_dir)
    web_fetch_slots = asyncio.Semaphore(3)
    registration_times = deque()
    account_lock = asyncio.Lock()
    web_users = {}
    site_sessions: dict[bytes, SiteSession] = {}
    login_times = deque()
    password_times = deque()
    guest_receivers = {}

    receive_preferences: dict[str, str] = {}
    reply_routes: dict[tuple[OnlineUser, str], tuple[OnlineUser, float]] = {}

    def leave(user):
        node.leave(user)
        for key, (target, _) in list(reply_routes.items()):
            if key[0] is user or target is user:
                del reply_routes[key]
        if not any(peer.name == user.name for peer in node.online.values()):
            receive_preferences.pop(user.name, None)

    async def deliver_message(source, name, text):
        if name == source.name:
            return False
        body = guest_text(text, MAX_MESSAGE_BYTES)
        preferred = receive_preferences.get(name, "网页")
        key = source, name
        route, expires = reply_routes.get(key, (None, 0))
        now = monotonic()
        candidates = [peer for peer in node.online.values() if peer.name == name]
        candidates.sort(key=lambda peer: (not (peer is route and expires > now), peer.kind != preferred))
        for target in candidates:
            if target.kind == "网页":
                # Send to one tab only. The other tabs share the same online identity.
                for socket, user in reversed(tuple(web_users.items())):
                    if user is target and not socket.closed:
                        try:
                            await socket.send_json({"messages": [{"name": source.name, "text": text}]})
                            break
                        except OSError:
                            continue
                else:
                    continue
            else:
                socket = guest_receivers.get(target.channel)
                if socket is None or socket.closed:
                    continue
                notice = b"\x60\x08"
                try:
                    await socket.send_bytes(notice + source.name.encode("ascii") + b" " + notice + body + b"\r\n\r\n" + END)
                except OSError:
                    continue
            if node.online.get(target.channel) is target and node.online.get(source.channel) is source:
                reply_routes.pop(key, None)
                reply_routes[target, source.name] = source, now + 300
            return True
        return False

    def authorize(request):
        value = request.headers.get("Authorization", "")
        if not admin_token or not hmac.compare_digest(value.encode(), ("Bearer " + admin_token).encode()):
            raise web.HTTPUnauthorized(text="需要管理员密钥")

    async def json_body(request):
        try:
            body = await request.json()
        except ValueError as error:
            raise web.HTTPBadRequest(text="无效的 JSON") from error
        if not isinstance(body, dict):
            raise web.HTTPBadRequest(text="无效的 JSON")
        return body

    def document_key(request):
        key = request.match_info.get("key", "bulletin")
        if key not in DOCUMENTS:
            raise web.HTTPNotFound(text="栏目不存在")
        return key

    async def bulletin(request):
        return web.json_response({"text": node.documents[document_key(request)].decode("gb2312"),
                                  "editable": bool(admin_token)},
                                 headers={"Cache-Control": "no-store"})

    async def save_bulletin(request):
        authorize(request)
        body = await json_body(request)
        if not isinstance(body.get("text"), str):
            raise web.HTTPBadRequest(text="缺少公告正文")
        try:
            node.set_document(document_key(request), body["text"])
        except ValueError as error:
            raise web.HTTPBadRequest(text=str(error)) from error
        return await bulletin(request)

    async def register(request):
        if request.headers.get("Origin") not in (f"http://{request.host}", f"https://{request.host}"):
            raise web.HTTPForbidden(text="请从复活站首页注册")
        body = await json_body(request)
        name, password = body.get("name"), body.get("password")
        if not isinstance(name, str) or not isinstance(password, str):
            raise web.HTTPBadRequest(text="请输入用户名与口令")
        now = monotonic()
        while registration_times and now - registration_times[0] >= 60:
            registration_times.popleft()
        if len(registration_times) >= 20:
            raise web.HTTPTooManyRequests(text="注册请求过多，请一分钟后再试")
        registration_times.append(now)
        try:
            name = await asyncio.to_thread(accounts.register, name, password)
        except ValueError as error:
            raise web.HTTPBadRequest(text=str(error)) from error
        except RuntimeError as error:
            raise web.HTTPServiceUnavailable(text=str(error)) from error
        return web.json_response({"name": name}, status=201)

    async def change_own_password(request):
        """Logged-in users change their own password after re-verifying the old one."""
        origin = same_site_origin(request)
        session = require_site_session(request, origin)
        if session.name == accounts.demo:
            raise web.HTTPBadRequest(text="演示账号的口令由服务端启动配置管理")
        body = await json_body(request)
        current, secret = body.get("current"), body.get("password")
        if not isinstance(current, str) or not isinstance(secret, str):
            raise web.HTTPBadRequest(text="请输入旧口令与新口令")
        now = monotonic()
        while password_times and now - password_times[0] >= 60:
            password_times.popleft()
        if len(password_times) >= 10:
            raise web.HTTPTooManyRequests(text="操作过于频繁，请一分钟后再试")
        password_times.append(now)
        async with account_lock:
            try:
                account = accounts.lookup(session.name.encode("ascii"))
                if account is None or not await asyncio.to_thread(account[1], current.encode("ascii")):
                    raise ValueError("旧口令不正确")
                await asyncio.to_thread(accounts.update, session.name, session.name, secret)
            except ValueError as error:
                raise web.HTTPBadRequest(text=str(error)) from error
            except RuntimeError as error:
                raise web.HTTPServiceUnavailable(text=str(error)) from error
        return web.json_response({"name": session.name})

    async def delete_own_account(request):
        """用户自助注销：重验口令后删除账号，所有站点会话一并失效。

        与管理员删除一致的安全约束：账号仍在原版客户端在线时拒绝（先断开）。
        注销后清掉站点 Cookie，浏览器回到未登录态。
        """
        origin = same_site_origin(request)
        secure = origin.scheme == "https"
        session = require_site_session(request, origin)
        name = session.name
        if name == accounts.demo:
            raise web.HTTPBadRequest(text="演示账号由服务端启动配置管理，不可注销")
        body = await json_body(request)
        current = body.get("password")
        if not isinstance(current, str):
            raise web.HTTPBadRequest(text="请输入账号口令以确认注销")
        now = monotonic()
        while password_times and now - password_times[0] >= 60:
            password_times.popleft()
        if len(password_times) >= 10:
            raise web.HTTPTooManyRequests(text="操作过于频繁，请一分钟后再试")
        password_times.append(now)
        async with account_lock:
            try:
                account = accounts.lookup(name.encode("ascii"))
                if account is None or not await asyncio.to_thread(account[1], current.encode("ascii")):
                    raise ValueError("口令不正确")
            except ValueError as error:
                raise web.HTTPBadRequest(text=str(error)) from error
            if any(peer.name == name for peer in node.online.values()):
                raise web.HTTPConflict(text="账号正在原版客户端上使用，请先退出再注销")
            try:
                await asyncio.to_thread(accounts.delete, name)
            except KeyError:
                raise web.HTTPNotFound(text="账号不存在") from error
            except RuntimeError as error:
                raise web.HTTPServiceUnavailable(text=str(error)) from error
            invalidate_site_sessions(name)
        response = web.json_response({"deleted": True}, headers={"Cache-Control": "no-store"})
        # 清掉站点 Cookie：注销后浏览器回到未登录态。
        response.set_cookie(SITE_COOKIE, "", max_age=0, path="", secure=secure,
                            httponly=True, samesite="Strict")
        return response

    async def stock_download(_request):
        return web.Response(body=STOCK_DOCUMENT, content_type="text/plain", charset="gb2312",
                            headers={"Content-Disposition": f'attachment; filename="{STOCK_FILENAME.decode()}"'})

    async def stock(_request):
        return web.json_response({"text": STOCK_DOCUMENT.decode("gb2312")})

    async def text_browser(request):
        same_site_origin(request)
        data = await json_body(request)
        url = data.get("url")
        if not isinstance(url, str):
            raise web.HTTPBadRequest(text="请输入网页地址")
        try:
            page_url, lines, links = local_browser_page(url) or await read_external_page(url)
        except ValueError as error:
            raise web.HTTPBadRequest(text=str(error)) from error
        except (OSError, TimeoutError, ClientError) as error:
            raise web.HTTPBadGateway(text="目标网页暂时无法读取") from error
        return web.json_response({"url": page_url, "lines": lines, "links": links})

    async def read_external_page(url):
        if web_fetch_slots.locked():
            raise ValueError("网页服务繁忙，请稍后再试")
        async with web_fetch_slots:
            return await fetch_page(url)

    def decode_attachment(attachment):
        if attachment is None:
            return None
        if not isinstance(attachment, dict):
            raise ValueError("附件格式无效")
        filename, encoded = attachment.get("name"), attachment.get("data")
        if (not isinstance(filename, str) or not isinstance(encoded, str)
                or len(encoded) > (MAX_ATTACHMENT_BYTES + 2) // 3 * 4):
            raise ValueError("附件格式无效或超过 1024 字节")
        try:
            return filename, b64decode(encoded, validate=True)
        except (Base64Error, ValueError) as error:
            raise ValueError("附件格式无效") from error

    def attachment_response(filename, data):
        return web.Response(body=data, content_type="application/octet-stream", headers={
            "Content-Disposition": f'attachment; filename="{filename}"',
            "Cache-Control": "no-store", "X-Content-Type-Options": "nosniff",
        })

    async def mailbox(request):
        origin = same_site_origin(request)
        data = await json_body(request)
        action = request.match_info["action"]
        async with account_lock:
            name = require_site_session(request, origin).name
            try:
                if action == "send":
                    fields = [data.get(key) for key in ("to", "subject", "body")]
                    if not all(isinstance(field, str) for field in fields):
                        raise ValueError("请输入收件人、主题和正文")
                    attachment = decode_attachment(data.get("attachment"))
                    await asyncio.to_thread(mail.send, name, *fields, attachment)
                    payload = {"sent": True}
                elif action == "open":
                    message_id = data.get("id")
                    if type(message_id) is not int or not 1 <= message_id <= 999_999_999_999_999:
                        raise ValueError("邮件编号无效")
                    await asyncio.to_thread(mail.mark_opened, name, message_id)
                    payload = {"opened": True}
                else:
                    payload = {"name": name, "messages": await asyncio.to_thread(mail.messages, name, action)}
            except ValueError as error:
                raise web.HTTPBadRequest(text=str(error)) from error
            except RuntimeError as error:
                raise web.HTTPServiceUnavailable(text=str(error)) from error
        return web.json_response(payload, headers={"Cache-Control": "no-store"})

    async def mail_attachment(request):
        if request.headers.get("Origin"):
            same_site_origin(request)
        if request.headers.get("Sec-Fetch-Site", "same-origin") not in ("same-origin", "none"):
            raise web.HTTPForbidden()
        async with account_lock:
            saved = saved_site_session(request)
            if saved is None:
                raise web.HTTPUnauthorized(text="请先登录复活站")
            try:
                attachment = await asyncio.to_thread(mail.attachment, saved.name, int(request.match_info["id"]))
            except (ValueError, RuntimeError):
                attachment = None
        if attachment is None:
            raise web.HTTPNotFound(text="附件不存在")
        return attachment_response(*attachment)

    async def forum_attachment(request):
        store = discussions[request.match_info["area"]]
        attachment = await asyncio.to_thread(store.attachment, int(request.match_info["id"]))
        if attachment is None:
            raise web.HTTPNotFound(text="附件不存在")
        return attachment_response(*attachment)

    async def forum_posts(request):
        store = discussions[request.match_info["area"]]
        return web.json_response({"posts": await asyncio.to_thread(store.posts)},
                                 headers={"Cache-Control": "no-store"})

    async def forum_publish(request):
        origin = same_site_origin(request)
        data = await json_body(request)
        title, body = data.get("title"), data.get("body")
        reply_to = data.get("replyTo")
        if reply_to is not None and (type(reply_to) is not int or reply_to <= 0):
            raise web.HTTPBadRequest(text="原帖编号无效")
        if not isinstance(title, str) or not isinstance(body, str):
            raise web.HTTPBadRequest(text="请输入标题和正文")
        async with account_lock:
            name = require_site_session(request, origin).name
            try:
                store = discussions[request.match_info["area"]]
                await asyncio.to_thread(store.add, name, title, body, reply_to, decode_attachment(data.get("attachment")))
            except ValueError as error:
                raise web.HTTPBadRequest(text=str(error)) from error
            except RuntimeError as error:
                raise web.HTTPServiceUnavailable(text=str(error)) from error
        return web.json_response({"saved": True}, status=201)

    async def admin(request):
        return web.FileResponse(DASHBOARD.with_name("admin.html"))

    async def admin_script(request):
        return web.FileResponse(DASHBOARD.with_name("admin.js"))

    async def list_accounts(request):
        authorize(request)
        names = await asyncio.to_thread(accounts.names)
        online = {peer.name for peer in node.online.values()}
        return web.json_response({"accounts": [{"name": name, "online": name in online} for name in names],
                                  "persistent": accounts.path is not None}, headers={"Cache-Control": "no-store"})

    async def online_sessions(request):
        authorize(request)
        sessions = [{"name": name, "kind": node.access_label(group),
                     "channel": " / ".join(f"{peer.channel:03d}" for peer in group),
                     "signedInAt": min(peer.signed_in_at for peer in group).isoformat(timespec="seconds")}
                    for name, group in node.accounts_online().items()]
        return web.json_response({"sessions": sessions}, headers={"Cache-Control": "no-store"})

    async def change_account(request):
        authorize(request)
        current = request.match_info.get("name")
        deleting = request.method == "DELETE"
        if current == accounts.demo:
            raise web.HTTPBadRequest(text="演示账号由服务端启动配置管理")
        if not deleting:
            body = await json_body(request)
            name, secret = body.get("name", current), body.get("password")
            if not isinstance(name, str) or (secret is not None and not isinstance(secret, str)):
                raise web.HTTPBadRequest(text="用户名或口令格式错误")
            if current is None and secret is None:
                raise web.HTTPBadRequest(text="新增账号需要口令")
        async with account_lock:
            if current is not None and any(peer.name == current for peer in node.online.values()):
                raise web.HTTPConflict(text="请先让该账号下线")
            try:
                if deleting:
                    await asyncio.to_thread(accounts.delete, current)
                    invalidate_site_sessions(current)
                    return web.Response(status=204)
                if current is None:
                    name = await asyncio.to_thread(accounts.register, name, secret)
                    return web.json_response({"name": name}, status=201)
                name = await asyncio.to_thread(accounts.update, current, name, secret)
                if name != current or secret is not None:
                    invalidate_site_sessions(current)
            except KeyError as error:
                raise web.HTTPNotFound(text="账号不存在") from error
            except ValueError as error:
                raise web.HTTPBadRequest(text=str(error)) from error
            except RuntimeError as error:
                raise web.HTTPServiceUnavailable(text=str(error)) from error
        return web.json_response({"name": name})

    def invalidate_site_sessions(name):
        # Admin edits are already serialized with web and native sign-in and require the account to be offline.
        for key in [key for key, session in site_sessions.items() if session.name == name]:
            del site_sessions[key]

    def site_session_key(request):
        token = request.cookies.get(SITE_COOKIE, "")
        return sha256(token.encode("ascii")).digest() if len(token) == 43 and token.isascii() else None

    def saved_site_session(request):
        saved = site_sessions.get(site_session_key(request))
        return saved if saved is not None and saved.expires_at > monotonic() else None

    def current_site_session(request, origin):
        if origin.scheme != "https" and origin.hostname not in LOOPBACK_HOSTS:
            return None
        return saved_site_session(request)

    def require_site_session(request, origin):
        session = current_site_session(request, origin)
        if session is None:
            raise web.HTTPUnauthorized(text="请先登录复活站")
        return session

    async def site_identity(request):
        if request.headers.get("Origin"):
            same_site_origin(request)
        if request.headers.get("Sec-Fetch-Site", "same-origin") not in ("same-origin", "none"):
            raise web.HTTPForbidden()
        saved = saved_site_session(request)
        return web.json_response({"name": saved.name if saved else None}, headers={"Cache-Control": "no-store"})

    async def verify_account(name, supplied):
        if (not isinstance(name, str) or not NAME.fullmatch(name)
                or not isinstance(supplied, str) or not supplied.isascii() or len(supplied) > 14):
            raise ValueError("请输入正确的用户名和口令")
        account = accounts.lookup(name.encode("ascii"))
        if account is None or not await asyncio.to_thread(account[1], supplied.encode("ascii")):
            raise ValueError("用户名或口令错误")
        return account[0]

    async def change_site_session(request):
        origin = same_site_origin(request)
        secure = origin.scheme == "https"
        if not secure and origin.hostname not in LOOPBACK_HOSTS:
            raise web.HTTPForbidden(text="请通过 HTTPS 登录复活站")
        key = site_session_key(request)
        headers = {"Cache-Control": "no-store"}
        previous = None
        if request.method == "DELETE":
            async with account_lock:
                previous = site_sessions.pop(key, None)
            token, max_age = "", 0
            response = web.json_response({"signedOut": True}, headers=headers)
        else:
            body = await json_body(request)
            now = monotonic()
            while login_times and now - login_times[0] >= 60:
                login_times.popleft()
            if len(login_times) >= 60:
                raise web.HTTPTooManyRequests(text="登录请求过多，请稍后再试")
            login_times.append(now)
            async with account_lock:
                try:
                    name = await verify_account(body.get("name"), body.get("password"))
                except ValueError as error:
                    raise web.HTTPUnauthorized(text=str(error)) from error
                now = monotonic()
                for expired in [key for key, session in site_sessions.items() if session.expires_at <= now]:
                    del site_sessions[expired]
                if key not in site_sessions and len(site_sessions) >= MAX_SITE_SESSIONS:
                    raise web.HTTPServiceUnavailable(text="登录会话已满，请稍后再试")
                previous = site_sessions.pop(key, None)
                token = token_urlsafe(32)
                site_sessions[sha256(token.encode("ascii")).digest()] = SiteSession(name, now + SITE_SESSION_SECONDS)
            max_age = SITE_SESSION_SECONDS if body.get("remember") is True else None
            response = web.json_response({"name": name}, headers=headers)
        if previous is not None:
            await asyncio.gather(*(socket.close(code=1008) for socket in tuple(previous.sockets)))
        # The browser derives the cookie path from the public /session URL, including any proxy prefix.
        response.set_cookie(SITE_COOKIE, token, max_age=max_age, path="", secure=secure,
                            httponly=True, samesite="Strict")
        return response

    async def chat(request):
        origin = same_site_origin(request)
        if len(web_users) >= MAX_SESSIONS:
            raise web.HTTPServiceUnavailable(text="在线人数已满")
        socket = web.WebSocketResponse(heartbeat=20, max_msg_size=2048)
        user = session = None
        session_key = site_session_key(request)
        web_users[socket] = None
        try:
            await socket.prepare(request)
            while True:
                timeout = None
                if session is not None:
                    timeout = session.expires_at - monotonic()
                    if timeout <= 0:
                        raise TimeoutError
                message = await socket.receive(timeout=timeout)
                if message.type != WSMsgType.TEXT:
                    break
                if session is not None:
                    if session.expires_at <= monotonic():
                        raise TimeoutError
                    if site_sessions.get(session_key) is not session or socket not in session.sockets:
                        await socket.close(code=1008)
                        break
                try:
                    command = message.json()
                    if not isinstance(command, dict):
                        raise ValueError("无效的聊天请求")
                    if user is None:
                        async with account_lock:
                            saved = current_site_session(request, origin)
                            if saved is None:
                                await socket.send_json({"error": "请先登录复活站", "code": "sign_in_required"})
                                break
                            if command.get("type") != "resume":
                                raise ValueError("请通过复活站打开网上对话")
                            name = saved.name
                            user = next((peer for peer in node.online.values()
                                         if peer.name == name and peer.kind == "网页"), None)
                            if user is None:
                                user = node.join(name, "网页")
                            web_users[socket] = user
                            session = saved
                            session.sockets.add(socket)
                    elif command.get("type") == "receive":
                        preferred = command.get("on")
                        if preferred not in ("网页", "裕兴"):
                            raise ValueError("请选择接听端")
                        receive_preferences[user.name] = preferred
                    elif command.get("type") == "send":
                        target, text = command.get("to"), command.get("text")
                        if not isinstance(target, str) or not NAME.fullmatch(target) or not isinstance(text, str):
                            raise ValueError("请选择接收人并输入消息")
                        if not await deliver_message(user, target, text):
                            raise ValueError("对方已下线或客户端暂不支持收信")
                        await socket.send_json({"sent": True})
                    await socket.send_json({"peers": node.peers(user, guest_receivers), "name": user.name,
                                            "receiveOn": receive_preferences.get(user.name, "网页")})
                except ValueError as error:
                    await socket.send_json({"error": str(error)})
        except TimeoutError:
            if (session is not None and socket in session.sockets
                    and site_sessions.get(session_key) is session):
                site_sessions.pop(session_key, None)
            await socket.close(code=1008)
        except ConnectionResetError:
            pass
        finally:
            if session is not None:
                session.sockets.discard(socket)
            peer = web_users.pop(socket, None)
            if peer is not None and peer not in web_users.values():
                leave(peer)
        return socket

    async def dashboard(_request):
        return web.FileResponse(DASHBOARD)

    async def status(_request):
        return web.json_response({"online": True, "onlineCount": len(node.accounts_online()), "endpoint": "/ws"},
                                 headers={"Cache-Control": "no-store"})

    async def modem(request):
        origin = request.headers.get("Origin", "")
        if origin not in origins and not ("*" in origins and is_web_origin(origin)):
            raise web.HTTPForbidden(text="Emulator origin is not allowed")
        if len(active) >= MAX_SESSIONS:
            raise web.HTTPServiceUnavailable(text="All sessions are in use")
        socket = web.WebSocketResponse(heartbeat=20, max_msg_size=MAX_COMPOSE_BYTES, protocols=(NATIVE, DISK_LOCAL_PROTOCOL, DISK_PROTOCOL, TRANSFER_PROTOCOL, MANAGEMENT_PROTOCOL, COMPOSE_PROTOCOL, CHAT_PROTOCOL))
        session = Session(username, password, get_document=node.documents.__getitem__, lookup_account=accounts.lookup)

        def current_discussion():
            return board if session.board else forum

        def submit_guest_message(is_forum, sender, recipient, subject, body, reply_to):
            if is_forum:
                return current_discussion().add(sender, subject, body, reply_to)
            return mail.send(sender, recipient, subject, body)

        session.list_posts = lambda: current_discussion().posts()
        user = None
        last_mail = 0
        image_offer = None
        native = None
        continuation = None
        disk_catalog = {}
        disk_category = None
        pending_image = None
        attachment_offer = None
        mail_action = None
        mail_has_previous = False
        download = None
        upload = None
        upload_id = None
        upload_handler = None
        management = ""
        password_padding = 0
        new_password: str | None = None
        active.add(socket)
        try:
            await socket.prepare(request)
            transfer_capable = socket.ws_protocol in (NATIVE, DISK_LOCAL_PROTOCOL, DISK_PROTOCOL, TRANSFER_PROTOCOL)
            if socket.ws_protocol in (NATIVE, DISK_LOCAL_PROTOCOL, DISK_PROTOCOL, TRANSFER_PROTOCOL, MANAGEMENT_PROTOCOL, COMPOSE_PROTOCOL):
                session.submit_message = submit_guest_message
            session.offer_forum_attachments = transfer_capable
            await socket.send_bytes(session.greeting())
            while session.phase is not Phase.CLOSED:
                message = await socket.receive(timeout=IDLE_TIMEOUT_SECONDS)
                if message.type in (WSMsgType.CLOSE, WSMsgType.CLOSING, WSMsgType.CLOSED, WSMsgType.ERROR):
                    break
                if (message.type == WSMsgType.TEXT and user is not None and socket.ws_protocol in (NATIVE, DISK_LOCAL_PROTOCOL, DISK_PROTOCOL)
                        and message.data.startswith("disk:")):
                    if image_offer is None or message.data != "disk:" + image_offer["sha256"]:
                        await socket.send_json({"type": "disk-error", "text": "下载请求已失效，请重新选择软件。"})
                        continue
                    offer, image_offer = image_offer, None
                    try:
                        source = await asyncio.to_thread(software.image, offer["id"])
                    except (OSError, sqlite3.Error):
                        source = None
                    if (not source or source[0] != offer or len(source[1]) != IMAGE_SIZE
                            or sha256(source[1]).hexdigest() != offer["sha256"]):
                        await socket.send_json({"type": "disk-error", "text": "镜像已变更、下架或校验失败。"})
                        continue
                    for offset in range(0, IMAGE_SIZE, 61440):
                        await socket.send_json({"type": "disk-chunk", "offset": offset, "sha256": offer["sha256"],
                                                "data": b64encode(source[1][offset:offset+61440]).decode("ascii")})
                    continue
                if socket.ws_protocol == NATIVE and message.type == WSMsgType.TEXT and message.data.startswith('next:'):
                    if not continuation or message.data != 'next:' + continuation[0]:
                        break
                    continuation = ('ready', *continuation[1:])
                    continue
                if upload is not None:
                    if message.type != WSMsgType.BINARY:
                        break
                    try:
                        packet = upload.receive(message.data)
                        if upload.phase == "metadata_xon":
                            # Validate the filename before requesting payload data.
                            mail.validate_attachment(upload.filename, b"x")
                    except ValueError:
                        await socket.send_json({"type": "transfer-end", "text": "附件上传中止，正文已保存。"})
                        await socket.close(code=1002, message=b"Invalid upload")
                        break
                    if upload.finished:
                        notice = "附件已保存。"
                        try:
                            async with account_lock:
                                await asyncio.to_thread(upload_handler, user.name, upload_id,
                                                        upload.filename, upload.content)
                        except (ValueError, RuntimeError, OSError, sqlite3.Error):
                            notice = "附件未保存，正文已保存。"
                        await socket.send_json({"type": "transfer-end", "text": notice})
                        upload = None
                        upload_id = None
                    if packet:
                        await socket.send_bytes(packet)
                    continue
                if download is not None:
                    if message.type != WSMsgType.BINARY:
                        break
                    try:
                        # The guest pushes raw serial bytes and several of them
                        # can ride in one frame, so drive the state machine one
                        # byte at a time instead of demanding single-byte frames.
                        packet = b""
                        for value in message.data:
                            packet += download.receive(bytes((value,)))
                    except ValueError:
                        await socket.close(code=1002, message=b"Invalid download handshake")
                        break
                    if packet:
                        # The guest's serial FIFO is small, so hand the payload
                        # over in slices it can absorb one by one.
                        for k in range(0, len(packet), 512):
                            await socket.send_bytes(packet[k:k+512])
                    if download.finished:
                        status = '文件传输结束，写盘结果请查看裕兴提示。' if download.content is not None else '文件不可用，请重新选择。'
                        if native:
                            await socket.send_json({'type':'transfer-end', 'native':native})
                            native = None
                        else:
                            await socket.send_json({'type':'transfer-end', 'text':status})
                        download = None
                    continue
                if (message.type == WSMsgType.BINARY and session.draft_phase == "body"):
                    try:
                        async with account_lock:
                            reply = await asyncio.to_thread(session.respond, message.data)
                    except (OSError, sqlite3.Error):
                        reply = "未能保存消息。".encode("gb2312") + END
                    await socket.send_bytes(reply)
                    continue
                if (message.type != WSMsgType.BINARY or len(message.data) > MAX_LINE_BYTES
                        or b"\r" in message.data or b"\n" in message.data):
                    await socket.close(code=1003, message=b"Expected one binary command per message")
                    break
                line = message.data
                if session.submitted_message_id is not None:
                    sent_id, session.submitted_message_id = session.submitted_message_id, None
                    if user is not None and session.mail_open and line.upper() == b"R" and not session.draft_phase:
                        try:
                            async with account_lock:
                                await asyncio.to_thread(mail.request_receipt, user.name, sent_id)
                            # The original can request an attachment immediately after R.
                            session.submitted_message_id = sent_id
                        except (ValueError, RuntimeError, OSError, sqlite3.Error):
                            if transfer_capable:
                                await socket.send_json({"type": "management-status", "text": "邮件已保存，回执请求未保存。"})
                        await socket.send_bytes(END)
                        continue

                    if (user is not None and (session.mail_open or session.forum_open) and not session.draft_phase
                            and line.upper() == b"A" and transfer_capable):
                        upload_id = sent_id
                        upload_handler = current_discussion().attach if session.forum_open else mail.attach_to_sent
                        upload = Upload(MAX_ATTACHMENT_BYTES)
                        await socket.send_json({"type": "transfer-start"})
                        await socket.send_bytes(END)
                        continue

                if (user is not None and socket.ws_protocol in (NATIVE, DISK_LOCAL_PROTOCOL, DISK_PROTOCOL, TRANSFER_PROTOCOL, MANAGEMENT_PROTOCOL)
                        and not session.draft_phase and session.browser is None
                        and not session.forum_open and not session.mail_open and not session.library_open):
                    command = line.upper()
                    notice = None
                    response = None
                    if command == b"A" and management in ("", "menu"):
                        management = "menu"
                    elif management == "menu" and command == b"Y":
                        management = "padding"
                        password_padding = 0
                        new_password = None
                        response = END
                    elif management == "padding" and not line:
                        password_padding += 1
                        if password_padding == 11:
                            management = "password"
                        response = b"\x06"
                    elif management == "password" and command != b"X":
                        new_password = line.decode("ascii", errors="replace")
                        management = "confirm"
                        response = b"\x06"
                    elif management == "confirm" and command == b"S":
                        management = "menu"
                        if user.name == accounts.demo:
                            notice = "演示账号口令由服务端管理，未修改。"
                        elif new_password is None or not 8 <= len(new_password) <= 9 or not NAME.fullmatch(new_password):
                            notice = "口令未修改。原版客户端请输入 8–9 位英文字母或数字。"
                        else:
                            try:
                                async with account_lock:
                                    await asyncio.to_thread(accounts.update, user.name, user.name, new_password)
                                    expired = [sock for saved in site_sessions.values() if saved.name == user.name
                                               for sock in saved.sockets]
                                    invalidate_site_sessions(user.name)
                                await asyncio.gather(*(sock.close(code=1008) for sock in expired), return_exceptions=True)
                                notice = "口令已修改，下次请使用新口令登录。"
                            except (ValueError, KeyError, RuntimeError, OSError, sqlite3.Error):
                                notice = "口令未修改。请稍后重试。"
                        new_password = None
                        response = END
                    elif management == "menu" and command == b"T":
                        management = "transfer_account"
                        response = END
                    elif management == "transfer_account" and command != b"X":
                        management = "transfer_amount"
                        response = b"Amount:" + END
                    elif management == "transfer_amount" and command != b"X":
                        management = "menu"
                        response = b"Sorry, insufficient credit" + END
                        notice = "本站信用点余额为 0，未转账。"
                    elif command == b"X" or management:
                        management = ""
                        new_password = None
                    if response is not None:
                        if notice:
                            await socket.send_json({"type": "management-status", "text": notice})
                        await socket.send_bytes(response)
                        continue
                if user is not None and not session.draft_phase and line == b"/#":
                    await socket.send_bytes(node.guest_listing(user, guest_receivers) + END)
                    continue
                if user is not None and not session.draft_phase and line[:3].upper() == b"/P ":
                    name, separator, raw = line[3:].partition(b" ")
                    if separator and name.lower() != b"off" and name.lower() != b"on":
                        try:
                            await deliver_message(user, name.decode("ascii").lower(), raw.lstrip(b" ").decode("gb2312"))
                        except ValueError:
                            pass
                        # This command uses a byte-level acknowledgement even for CR.
                        await socket.send_bytes(b"\x06")
                        continue
                if (user is not None and session.mail_open and not session.draft_phase
                        and session.reply_mail is not None and attachment_offer == session.reply_mail["id"]
                        and line.upper() in (b"Y", b"N")):
                    offer, attachment_offer = attachment_offer, None
                    if line.upper() == b"Y" and transfer_capable:
                        file = await asyncio.to_thread(mail.attachment, user.name, offer, recipient_only=True)
                        filename, content = file if file is not None else ("ATTACH.TXT", None)
                        download = Download(filename.encode("ascii"), content)
                        await socket.send_json({"type": "transfer-start"})
                    await socket.send_bytes(END)
                    continue
                if (user is not None and session.mail_open and not session.draft_phase
                        and session.reply_mail is not None):
                    command = line.upper()
                    if mail_action == "hide":
                        mail_action = None
                        if command == b"X":
                            try:
                                await asyncio.to_thread(mail.hide_received, user.name, session.reply_mail["id"])
                                notice = "已从收件箱移除这封邮件。"
                            except (ValueError, RuntimeError, OSError, sqlite3.Error):
                                notice = "未能移除邮件。"
                            attachment_offer = None
                            session.reply_mail = None
                            if transfer_capable:
                                await socket.send_json({"type": "management-status", "text": notice})
                            await socket.send_bytes(END)
                            continue
                    elif mail_action == "forward":
                        mail_action = None
                        if command == b"X":
                            await socket.send_bytes(END)
                            continue
                        try:
                            name = line.decode("ascii").strip()
                            await asyncio.to_thread(mail.forward, user.name, session.reply_mail["id"], name)
                            notice, reply = "邮件已转发。", b"Forwarded" + END
                        except (ValueError, RuntimeError, OSError, sqlite3.Error):
                            notice = "转发未完成，请检查站内收件人账号。"
                            reply = b"Unknown user:" + END
                            mail_action = "forward"
                        if transfer_capable:
                            await socket.send_json({"type": "management-status", "text": notice})
                        await socket.send_bytes(reply)
                        continue
                    elif command in (b"E", b"C"):
                        # In the inbox reader C deletes on the second and later
                        # pages, and forwards when the previous-page flag is clear.
                        mail_action = "hide" if command == b"E" or mail_has_previous else "forward"
                        await socket.send_bytes(END)
                        continue
                if (session.forum_open and not session.draft_phase and session.forum_attachment_offer is not None
                        and line.upper() in (b"Y", b"N")):
                    offer, session.forum_attachment_offer = session.forum_attachment_offer, None
                    if line.upper() == b"Y":
                        file = await asyncio.to_thread(current_discussion().attachment, offer)
                        filename, content = file if file is not None else ("ATTACH.TXT", None)
                        download = Download(filename.encode("ascii"), content)
                        await socket.send_json({"type": "transfer-start"})
                    await socket.send_bytes(END)
                    continue
                if (user is not None and socket.ws_protocol in (NATIVE, DISK_LOCAL_PROTOCOL, DISK_PROTOCOL) and session.library_open
                        and not session.draft_phase and session.browser is None):
                    command = line.strip().upper()
                    categories = {f"CAT{i}".encode(): label for i, label in enumerate(CATEGORIES, 1)}
                    if command == b"S?":
                        try:
                            available = await asyncio.to_thread(software.items)
                        except (OSError, sqlite3.Error):
                            available = []
                        # The guest expands rows in-place to 32 bytes. Shorter input
                        # would overwrite the unread start of the following record.
                        rows = []
                        for key, label in [(b"ALL", "全部软件"), *categories.items()]:
                            count = min(50, sum(1 for item in available if key == b"ALL" or item["category"] == label))
                            rows.append((b" " + key.ljust(9) + str(count).encode().ljust(7)
                                         + label.encode("gb2312")).ljust(30))
                        await socket.send_bytes(b"-\r\n" + b"\r\n".join(rows) + b"\r\n\r\n" + END)
                        continue
                    if command in categories or command == b"ALL":
                        disk_category = categories.get(command)
                        await socket.send_bytes(library_prompt(session.username))
                        continue
                    if command == b"LCL":
                        try:
                            listed = await asyncio.to_thread(software.items)
                        except (OSError, sqlite3.Error):
                            listed = []
                        disk_catalog.clear()
                        rows = []
                        for item in listed:
                            if disk_category and item["category"] != disk_category:
                                continue
                            # The guest uses the ASCII filename to request a file and
                            # shows 11 bytes of description. The dialog shows full details.
                            token = f"I{item['id']:07X}.IMG".encode("ascii")
                            disk_catalog[token] = item
                            title = item["title"].replace("~", "-").encode("gb2312")[:11].decode("gb2312", "ignore")
                            rows.append((token.ljust(16) + b"1.44M".ljust(11) + title.encode("gb2312")).ljust(30))
                            if len(rows) == 50:
                                break
                        await socket.send_bytes(b"=\r\n" + b"\r\n".join(rows) + b"\r\n\r\n" + END)
                        continue
                    if command == b"X":
                        disk_category = None
                        disk_catalog.clear()
                command, _, argument = line.upper().partition(b" ")
                stock_download_requested = command == b"LD" and argument and not argument.endswith(b" A")
                library_download_requested = session.library_open and command == b"D" and argument
                if (user is not None and transfer_capable and not session.draft_phase
                        and session.browser is None and (stock_download_requested or library_download_requested)):
                    name = argument.strip()
                    pending_image = disk_catalog.get(name) if library_download_requested else None
                    if library_download_requested:
                        if socket.ws_protocol != NATIVE:
                            await socket.send_json({'type':'transfer-start'})
                            download = Download(name, None)
                            await socket.send_bytes(END)
                            continue
                        content = None
                        part = 0
                        if continuation and continuation[0] == 'ready':
                            _, previous, part = continuation
                            if previous != pending_image:
                                pending_image = None
                        continuation = None
                        if pending_image:
                            try:
                                source = await asyncio.to_thread(software.image, pending_image['id'])
                            except (OSError, sqlite3.Error):
                                source = None
                            if (source and source[0] == pending_image and len(source[1]) == IMAGE_SIZE
                                    and sha256(source[1]).hexdigest() == pending_image['sha256']):
                                parts = list(disk_parts(source[1]))
                                if part < len(parts):
                                    start, stop, content = parts[part]
                                    token = token_urlsafe(16) if part+1 < len(parts) else ''
                                    native = dict(part=part+1, total=len(parts), stop=stop, token=token,
                                                  sha=sha256(source[1][:stop*512]).hexdigest())
                                    if token:
                                        continuation = (token, pending_image, part+1)
                        download = Download(name, content)
                        await socket.send_json({'type':'transfer-start', 'native':native})
                        await socket.send_bytes(END)
                        continue
                    filename, content = STOCK_FILENAME, STOCK_DOCUMENT
                    download = Download(filename, content)
                    await socket.send_json({"type": "transfer-start"})
                    await socket.send_bytes(END)
                    continue
                command = line.upper()
                if (user is not None and not session.draft_phase and session.mail_open
                        and command in (b"RL", b"N", b"P") and user.name != accounts.demo and data_dir is not None):
                    messages = list(reversed(await asyncio.to_thread(mail.messages, user.name, "inbox")))
                    index = None
                    if command == b"RL":
                        index = next((i for i, item in enumerate(messages) if item["id"] > last_mail), None)
                    elif session.reply_mail is not None:
                        current = next((i for i, item in enumerate(messages) if item["id"] == session.reply_mail["id"]), None)
                        if current is not None:
                            index = min(len(messages) - 1, max(0, current + (1 if command == b"N" else -1)))
                    if index is None:
                        await socket.send_bytes(b"Sorry, no more messages.\r\n" + END)
                        continue
                    message = messages[index]
                    last_mail = max(last_mail, message["id"])
                    session.reply_mail = message
                    mail_has_previous = index > 0
                    if transfer_capable and message.get("attachment_name"):
                        attachment_offer = message["id"]
                    else:
                        attachment_offer = None
                        message = dict(message, attachment_name=None)
                    await socket.send_bytes(guest_message(message, has_previous=index > 0, has_next=index + 1 < len(messages)))
                    if message["opened_at"] is None:
                        try:
                            await asyncio.to_thread(mail.mark_opened, user.name, message["id"])
                        except (ValueError, OSError, sqlite3.Error):
                            pass  # Mail was sent to the reader; status is supplementary.

                    continue
                if session.phase is Phase.PASSWORD:
                    async with account_lock:
                        account = accounts.lookup(session.username)
                        if account is None:
                            session.phase = Phase.CLOSED
                            reply = b"Invalid password" + END
                        else:
                            session.verify_password = account[1]
                            reply = await asyncio.to_thread(session.respond, line)
                            if session.phase is Phase.ONLINE:
                                name = session.username.decode("ascii")
                                if any(peer.name == name and peer.kind == "裕兴" for peer in node.online.values()):
                                    reply = b"Account already online" + END
                                    session.phase = Phase.CLOSED
                                else:
                                    user = node.join(name, "裕兴")
                                    if socket.ws_protocol in (CHAT_PROTOCOL, COMPOSE_PROTOCOL, MANAGEMENT_PROTOCOL, TRANSFER_PROTOCOL, DISK_PROTOCOL, DISK_LOCAL_PROTOCOL, NATIVE):
                                        guest_receivers[user.channel] = socket
                else:
                    reply = session.respond(line)
                browser = session.browser
                if browser is not None and browser.requested_url is not None:
                    url, browser.requested_url = browser.requested_url, None
                    try:
                        reply = browser.external_page(*await read_external_page(url))
                    except ValueError as error:
                        reply = browser.external_error(str(error))
                    except (OSError, TimeoutError, ClientError):
                        reply = browser.external_error("目标站点无法连接或响应超时。")
                if reply:
                    await socket.send_bytes(reply)
        except TimeoutError:
            await socket.close(code=1001, message=b"Idle timeout")
        except OSError:
            pass
        finally:
            if user is not None:
                leave(user)
                guest_receivers.pop(user.channel, None)
            active.discard(socket)
            if socket.prepared:
                await socket.close()
        return socket

    async def shutdown(_app):
        await asyncio.gather(*(socket.close(code=1001) for socket in tuple(active) + tuple(web_users)))

    software.register(app, authorize)
    app.router.add_get("/", dashboard)
    app.router.add_get("/index.html", dashboard)
    async def controls(_request):
        return web.FileResponse(DASHBOARD.with_name("control.js"))

    async def homepage_asset(request):
        return web.FileResponse(DASHBOARD.with_name(request.match_info["asset"]))

    app.router.add_get(r"/{asset:home\.css|ihw-title\.jpg}", homepage_asset)
    app.router.add_get("/control.js", controls)
    app.router.add_get("/status", status)
    app.router.add_get("/ws", modem)
    app.router.add_get("/api/bulletin", bulletin)
    app.router.add_put("/api/bulletin", save_bulletin)
    app.router.add_get("/api/documents/{key}", bulletin)
    app.router.add_put("/api/documents/{key}", save_bulletin)
    app.router.add_get("/chat", chat)
    app.router.add_get("/api/stock", stock)
    app.router.add_get("/api/stock/download", stock_download)
    app.router.add_post("/api/text-browser", text_browser)
    app.router.add_post(r"/api/mail/{action:inbox|sent|send|open}", mailbox)
    app.router.add_get(r"/api/mail/attachment/{id:[0-9]{1,15}}", mail_attachment)
    app.router.add_get("/session", site_identity)
    app.router.add_post("/session", change_site_session)
    app.router.add_delete("/session", change_site_session)
    app.router.add_get("/api/{area:forum|board}/posts", forum_posts)
    app.router.add_get(r"/api/{area:forum|board}/attachment/{id:[0-9]{1,15}}", forum_attachment)
    app.router.add_post("/api/{area:forum|board}/posts", forum_publish)
    app.router.add_post("/api/register", register)
    app.router.add_post("/api/password", change_own_password)
    app.router.add_delete("/api/account", delete_own_account)
    app.router.add_get("/admin.html", admin)
    app.router.add_get("/admin.js", admin_script)
    app.router.add_get("/api/admin/sessions", online_sessions)
    app.router.add_get("/api/admin/accounts", list_accounts)
    app.router.add_post("/api/admin/accounts", change_account)
    app.router.add_patch("/api/admin/accounts/{name}", change_account)
    app.router.add_delete("/api/admin/accounts/{name}", change_account)
    app.on_shutdown.append(shutdown)
    return app


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1", help="Bind address")
    parser.add_argument("--port", default=8765, type=int)
    parser.add_argument("--origin", action="append",
                        help="Allowed emulator origin, or * for any HTTP(S) origin. Overrides IHW_ALLOWED_ORIGINS.")
    args = parser.parse_args()
    origins = args.origin or [origin.strip() for origin in os.environ.get("IHW_ALLOWED_ORIGINS", "").split(",") if origin.strip()]
    if not origins:
        parser.error("use --origin or set IHW_ALLOWED_ORIGINS to a comma-separated list")
    for origin in origins:
        if origin != "*" and not is_web_origin(origin):
            parser.error("use * or an HTTP(S) origin without path or credentials")
    if not 1 <= args.port <= 65535:
        parser.error("port must be between 1 and 65535")
    account = os.environ.get("IHW_USERNAME", "demo"), os.environ.get("IHW_PASSWORD", "demo")
    if any(not value.isascii() or not value.isalnum() or len(value) > 14 for value in account):
        parser.error("IHW_USERNAME and IHW_PASSWORD must be 1–14 ASCII letters or digits")
    web.run_app(create_app(frozenset(origins), *(value.encode("ascii") for value in account),
                           data_dir=Path(os.environ["IHW_DATA_DIR"]) if os.environ.get("IHW_DATA_DIR") else None,
                           admin_token=os.environ.get("IHW_ADMIN_TOKEN", "")),
                host=args.host, port=args.port, access_log=None)


if __name__ == "__main__":
    main()
