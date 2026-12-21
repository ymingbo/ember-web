"""Posts shared by the original Yuxing client and the web forum."""

from contextlib import closing
import sqlite3
from datetime import datetime, timezone
import textwrap

from station_mail import Mailbox


class Forum:
    def __init__(self, directory, *, board=False):
        self.path = directory / ("board.sqlite3" if board else "forum.sqlite3") if directory else None
        if self.path:
            directory.mkdir(parents=True, exist_ok=True)
            with closing(sqlite3.connect(self.path, timeout=10)) as db, db:
                db.execute("CREATE TABLE IF NOT EXISTS posts (id INTEGER PRIMARY KEY, author TEXT NOT NULL, "
                           "title TEXT NOT NULL, body TEXT NOT NULL, created TEXT NOT NULL)")
                if not any(column[1] == "reply_to" for column in db.execute("PRAGMA table_info(posts)")):
                    db.execute("ALTER TABLE posts ADD COLUMN reply_to INTEGER")
                db.execute("CREATE TABLE IF NOT EXISTS post_attachments (post_id INTEGER PRIMARY KEY "
                           "REFERENCES posts(id) ON DELETE CASCADE, filename TEXT NOT NULL, data BLOB NOT NULL)")

    def posts(self):
        if self.path is None:
            return []
        with closing(sqlite3.connect(self.path, timeout=10)) as db:
            db.row_factory = sqlite3.Row
            return [dict(row) for row in db.execute("SELECT posts.*, filename AS attachment_name, length(data) AS attachment_size "
                                                    "FROM posts LEFT JOIN post_attachments ON post_id = posts.id "
                                                    "ORDER BY posts.id DESC LIMIT 100")]

    def attachment(self, post_id):
        if self.path is None:
            return None
        with closing(sqlite3.connect(self.path, timeout=10)) as db:
            return db.execute("SELECT filename, data FROM post_attachments JOIN posts ON posts.id = post_id "
                              "WHERE posts.id = ?", (post_id,)).fetchone()

    def attach(self, author, post_id, filename, data):
        filename = Mailbox.validate_attachment(filename, data)
        with closing(sqlite3.connect(self.path, timeout=10)) as db, db:
            row = db.execute("INSERT OR IGNORE INTO post_attachments(post_id,filename,data) "
                             "SELECT id, ?, ? FROM posts WHERE id = ? AND author = ?",
                             (filename, data, post_id, author))
            if row.rowcount != 1:
                raise ValueError("帖子不存在或已有附件")

    def add(self, author, title, body, reply_to=None, attachment=None):
        if attachment is not None:
            filename, data = attachment
            filename = Mailbox.validate_attachment(filename, data)
        title, body = title.strip(), body.strip()
        if not title or not body or len(title) > 32 or len(body) > 1000 or "\n" in title or "\r" in title:
            raise ValueError("请输入标题和正文，标题最多 32 字，正文最多 1000 字")
        for text in (title, body):
            if any((ord(char) < 32 and char not in "\r\n") or char in "~\x7f" for char in text):
                raise ValueError("帖子不能含协议控制字符")
            try:
                text.encode("gb2312")
            except UnicodeEncodeError as error:
                raise ValueError("帖子含裕兴客户端无法显示的字符") from error
        if self.path is None:
            raise RuntimeError("论坛尚未配置持久化目录")
        created = datetime.now(timezone.utc).isoformat(timespec="seconds")
        with closing(sqlite3.connect(self.path, timeout=10)) as db, db:
            if reply_to is not None and db.execute("SELECT 1 FROM posts WHERE id = ?", (reply_to,)).fetchone() is None:
                raise ValueError("原帖已不存在")
            row = db.execute("INSERT INTO posts(author,title,body,created,reply_to) VALUES(?,?,?,?,?)",
                             (author, title, body, created, reply_to))
            if attachment is not None:
                db.execute("INSERT INTO post_attachments(post_id,filename,data) VALUES(?,?,?)",
                           (row.lastrowid, filename, data))
            return row.lastrowid


def field(text, size):
    data = text.encode("gb2312")[:size].decode("gb2312", "ignore").encode("gb2312")
    return data.ljust(size)


def guest_threads(posts):
    # The original FLFBF reader expects #, seven command bytes, eight
    # metadata bytes, a ten-byte label, and a slash-terminated description.
    # Keep the response within the original receive buffer.
    rows = []
    targets = {}
    for index, post in enumerate(posts[:50], 1):
        key = f"{index:06d}".encode("ascii")
        title = post["title"].replace("/", "-")
        targets[key] = post["id"]
        rows.append(b"# " + key + b" " * 8 + field(title, 10) + field(title, 20).rstrip() + b"/\r\n")
    return b"".join(rows) + b"End\r\n~\x08", targets


def guest_post(post, *, offer_attachment=False, board=False):
    # The guest extracts metadata and starts rendering the body 158 bytes after
    # the fifth header line. Use bounded fixed-width fields and an explicit footer.
    first = field(f"{post['id'] % 1_000_000:06}", 6) + b" " + field("MSG", 3) + b" " + b"12:00pm"
    lines = [first, field("From: " + post["author"], 30), b"Subject: " + field(post["title"], 22),
             field("Date: " + post["created"][:10], 30), field("Forum: 留言板" if board else "Forum: General", 30)]
    body = []
    for line in post["body"].splitlines():
        body.extend(textwrap.wrap(line.strip(), width=15) or [""])
    text = "\r\n".join(body).encode("gb2312")
    filename = post.get("attachment_name") if offer_attachment else None
    footer = (b'\r\nThe file "' + filename.encode("ascii") + b'" is attached. Download (Y/N)?~\x08'
              if filename else b"\r\n(R)eply\r\n~\x08")
    return b"\r\n".join(lines) + b"\r\n" + b" " * 158 + text + footer
