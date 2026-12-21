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
        return sqlite3.connect(self.path)

    def register(self, name: str, password: str) -> str:
        if self.path is None:
            raise RuntimeError("服务端尚未配置持久化目录，暂不能注册")
        if not CREDENTIAL.fullmatch(name) or not CREDENTIAL.fullmatch(password) or len(password) < 8:
            raise ValueError("用户名须为 1–14 位英文字母或数字，口令须为 8–14 位英文字母或数字")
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
        return key, lambda password: len(password) <= 14 and hmac.compare_digest(self.digest(password, salt), digest)

    @staticmethod
    def digest(password: bytes, salt: bytes):
        return hashlib.pbkdf2_hmac("sha256", password, salt, ITERATIONS)
