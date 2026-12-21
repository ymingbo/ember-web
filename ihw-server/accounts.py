"""Persistent credentials compatible with the original Yuxing login fields."""

from contextlib import closing
from pathlib import Path
import hashlib
import hmac
import os
import re
import sqlite3


CREDENTIAL = re.compile(r"[A-Za-z0-9]{1,14}")
ITERATIONS = 600_000


class Accounts:
    def __init__(self, directory: Path | None, demo_name: bytes, demo_password: bytes):
        self.demo = demo_name.decode("ascii").lower()
        self.demo_password = demo_password
        self.path = directory / "accounts.sqlite3" if directory is not None else None
        if self.path is not None:
            directory.mkdir(parents=True, exist_ok=True)
            with closing(self.connect()) as db, db:
                db.execute("CREATE TABLE IF NOT EXISTS accounts (name TEXT PRIMARY KEY, salt BLOB NOT NULL, digest BLOB NOT NULL)")
                columns = {column[1] for column in db.execute("PRAGMA table_info(accounts)")}
                if "mailbox_id" not in columns:
                    db.execute("ALTER TABLE accounts ADD COLUMN mailbox_id BLOB")
                    db.execute("UPDATE accounts SET mailbox_id = randomblob(16) WHERE mailbox_id IS NULL")


    def connect(self):
        conn = sqlite3.connect(self.path, timeout=10)
        conn.execute("PRAGMA journal_mode=WAL")
        return conn

    def register(self, name: str, password: str) -> str:
        if self.path is None:
            raise RuntimeError("服务端尚未配置持久化目录，暂不能注册")
        if not CREDENTIAL.fullmatch(name) or not CREDENTIAL.fullmatch(password) or len(password) < 8:
            raise ValueError("用户名须为 1–14 位英文字母或数字，口令须为 8–14 位英文字母或数字")
        # 原版裕兴客户端的键盘输入恒为小写（实测：字母键发出 a-z，无 Shift 处理），
        # 口令统一按小写保存，网页注册时输大写也能在原版客户端登录。
        password = password.lower()
        name = name.lower()
        if name == self.demo:
            raise ValueError("该用户名已占用")
        salt = os.urandom(16)
        digest = self.digest(password.encode("ascii"), salt)
        try:
            with closing(self.connect()) as db, db:
                db.execute("INSERT INTO accounts (name, salt, digest, mailbox_id) VALUES (?, ?, ?, randomblob(16))",
                           (name, salt, digest))
        except sqlite3.IntegrityError as error:
            raise ValueError("该用户名已占用") from error
        return name

    def names(self) -> list[str]:
        if self.path is None:
            return []
        with closing(self.connect()) as db:
            return [name for (name,) in db.execute("SELECT name FROM accounts ORDER BY name")]

    def update(self, current: str, name: str, password: str | None) -> str:
        if self.path is None:
            raise RuntimeError("服务端尚未配置持久化目录")
        if not CREDENTIAL.fullmatch(name):
            raise ValueError("用户名须为 1–14 位英文字母或数字")
        name = name.lower()
        if name == self.demo:
            raise ValueError("演示账号由服务端启动配置管理")
        if password is not None and (not CREDENTIAL.fullmatch(password) or len(password) < 8):
            raise ValueError("口令须为 8–14 位英文字母或数字")
        if password is not None:
            password = password.lower()   # 与原版客户端恒小写输入保持一致（见 register）
        try:
            with closing(self.connect()) as db, db:
                if password is None:
                    result = db.execute("UPDATE accounts SET name = ? WHERE name = ?", (name, current))
                else:
                    salt = os.urandom(16)
                    digest = self.digest(password.encode("ascii"), salt)
                    result = db.execute("UPDATE accounts SET name = ?, salt = ?, digest = ? WHERE name = ?",
                                        (name, salt, digest, current))
                if result.rowcount == 0:
                    raise KeyError(current)
        except sqlite3.IntegrityError as error:
            raise ValueError("该用户名已占用") from error
        return name

    def delete(self, name: str):
        if self.path is None:
            raise RuntimeError("服务端尚未配置持久化目录")
        with closing(self.connect()) as db, db:
            if db.execute("DELETE FROM accounts WHERE name = ?", (name,)).rowcount == 0:
                raise KeyError(name)

    def lookup(self, name: bytes):
        try:
            key = name.decode("ascii").lower()
        except UnicodeDecodeError:
            return None
        if not CREDENTIAL.fullmatch(key):
            return None
        if key == self.demo:
            return key, lambda password: hmac.compare_digest(password, self.demo_password)
        if self.path is None:
            return None
        with closing(self.connect()) as db:
            row = db.execute("SELECT salt, digest FROM accounts WHERE name = ?", (key,)).fetchone()
        if row is None:
            return None
        salt, digest = row
        def check(password):
            if len(password) > 14:
                return False
            # 口令不区分大小写：原版客户端只发小写，网页输大写也能登录。
            # 哈希不可逆，历史口令的大小写形态只能枚举比对：
            #   原样（v5.8 前注册的形态）→ 小写（统一后的存储形态）→ 大写
            # 极少数混合大小写的历史口令无法枚举，请走网页改口令一次即永久解决。
            for candidate in (password, password.lower(), password.upper()):
                if hmac.compare_digest(self.digest(candidate, salt), digest):
                    return True
            return False
        return key, check

    @staticmethod
    def digest(password: bytes, salt: bytes):
        return hashlib.pbkdf2_hmac("sha256", password, salt, ITERATIONS)
