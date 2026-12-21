"""Private station mail for registered accounts."""

from contextlib import closing
from datetime import datetime, timezone
import sqlite3
import re

from node_state import NAME, guest_text

MAX_ATTACHMENT_BYTES = 1024
ATTACHMENT_NAME = re.compile(r"[A-Z0-9_-]{1,8}\.[A-Z0-9]{1,3}")


class Mailbox:
    def __init__(self, accounts):
        self.accounts = accounts
        if accounts.path is not None:
            with closing(accounts.connect()) as db, db:
                db.execute("""
                    CREATE TABLE IF NOT EXISTS mail (
                        id INTEGER PRIMARY KEY, sender BLOB NOT NULL, recipient BLOB NOT NULL,
                        sender_name TEXT NOT NULL, recipient_name TEXT NOT NULL,
                        subject TEXT NOT NULL, body TEXT NOT NULL, created TEXT NOT NULL
                    )
                    """)
                columns = {column[1] for column in db.execute("PRAGMA table_info(mail)")}
                if "hidden_inbox" not in columns:
                    db.execute("ALTER TABLE mail ADD COLUMN hidden_inbox INTEGER NOT NULL DEFAULT 0")
                if "opened_at" not in columns:
                    db.execute("ALTER TABLE mail ADD COLUMN opened_at TEXT")
                if "receipt_state" not in columns:
                    db.execute("ALTER TABLE mail ADD COLUMN receipt_state INTEGER NOT NULL DEFAULT 0")
                db.execute("CREATE INDEX IF NOT EXISTS mail_inbox ON mail(recipient, id DESC)")
                db.execute("CREATE INDEX IF NOT EXISTS mail_sent ON mail(sender, id DESC)")
                db.execute("""
                    CREATE TABLE IF NOT EXISTS mail_attachments (
                        mail_id INTEGER PRIMARY KEY REFERENCES mail(id) ON DELETE CASCADE,
                        filename TEXT NOT NULL, data BLOB NOT NULL
                    )
                    """)

    def connection(self):
        if self.accounts.path is None:
            raise RuntimeError("电子邮件尚未配置持久化目录")
        return self.accounts.connect()

    @staticmethod
    def mailbox_id(db, name):
        row = db.execute("SELECT mailbox_id FROM accounts WHERE name = ?", (name,)).fetchone()
        if row is None:
            raise ValueError("电子邮件仅供注册账号使用")
        return row[0]

    def messages(self, name, folder):
        if folder not in ("inbox", "sent"):
            raise ValueError("未知的信箱")
        column = "recipient" if folder == "inbox" else "sender"
        visible = " AND mail.hidden_inbox = 0" if folder == "inbox" else ""
        with closing(self.connection()) as db:
            db.row_factory = sqlite3.Row
            key = self.mailbox_id(db, name)
            rows = db.execute(f"SELECT mail.id, sender_name, recipient_name, subject, body, created, opened_at, "
                              f"attachment.filename AS attachment_name, length(attachment.data) AS attachment_size "
                              f"FROM mail LEFT JOIN mail_attachments AS attachment ON attachment.mail_id = mail.id "
                              f"WHERE mail.{column} = ?{visible} ORDER BY mail.id DESC LIMIT 50", (key,))
            return [dict(row) for row in rows]

    def attachment(self, name, message_id, *, recipient_only=False):
        with closing(self.connection()) as db:
            key = self.mailbox_id(db, name)
            return db.execute("SELECT filename, data FROM mail_attachments AS attachment "
                              "JOIN mail ON mail.id = attachment.mail_id "
                              "WHERE mail.id = ? AND ((recipient = ? AND hidden_inbox = 0) OR (sender = ? AND ? = 0))",
                              (message_id, key, key, recipient_only)).fetchone()

    @staticmethod
    def send_read_receipt(db, message_id):
        # Both the request and the first open may arrive first. The enclosing
        # write transaction keeps the receipt and state change atomic.
        row = db.execute("SELECT mail.sender, mail.recipient, sender.name, recipient.name, mail.subject "
                         "FROM mail JOIN accounts AS sender ON sender.mailbox_id = mail.sender "
                         "JOIN accounts AS recipient ON recipient.mailbox_id = mail.recipient "
                         "WHERE mail.id = ? AND receipt_state = 1 AND opened_at IS NOT NULL", (message_id,)).fetchone()
        if row is None:
            return
        sender_id, recipient_id, sender, recipient, subject = row
        body = f"{recipient} 已打开您发送的邮件《{subject}》。"
        db.execute("INSERT INTO mail(sender,recipient,sender_name,recipient_name,subject,body,created) "
                   "VALUES (?,?,?,?,?,?,datetime('now'))", (recipient_id, sender_id, recipient, sender, "阅读回执", body))
        db.execute("UPDATE mail SET receipt_state = 2 WHERE id = ?", (message_id,))

    def request_receipt(self, name, message_id):
        with closing(self.connection()) as db, db:
            key = self.mailbox_id(db, name)
            result = db.execute("UPDATE mail SET receipt_state = CASE WHEN receipt_state = 0 THEN 1 ELSE receipt_state END "
                                "WHERE id = ? AND sender = ?", (message_id, key))
            if result.rowcount != 1:
                raise ValueError("找不到已发送的邮件")
            self.send_read_receipt(db, message_id)

    def mark_opened(self, name, message_id):
        with closing(self.connection()) as db, db:
            key = self.mailbox_id(db, name)
            result = db.execute("UPDATE mail SET opened_at = COALESCE(opened_at, datetime('now')) "
                                "WHERE id = ? AND recipient = ? AND hidden_inbox = 0", (message_id, key))
            if result.rowcount != 1:
                raise ValueError("收件箱中没有这封邮件")
            self.send_read_receipt(db, message_id)

    def hide_received(self, name, message_id):
        with closing(self.connection()) as db, db:
            key = self.mailbox_id(db, name)
            result = db.execute("UPDATE mail SET hidden_inbox = 1 WHERE id = ? AND recipient = ?",
                                (message_id, key))
            if result.rowcount != 1:
                raise ValueError("收件箱中没有这封邮件")

    def forward(self, sender, message_id, recipient):
        with closing(self.connection()) as db:
            key = self.mailbox_id(db, sender)
            item = db.execute("SELECT mail.subject, mail.body, attachment.filename, attachment.data "
                              "FROM mail LEFT JOIN mail_attachments AS attachment ON attachment.mail_id = mail.id "
                              "WHERE mail.id = ? AND recipient = ? AND hidden_inbox = 0", (message_id, key)).fetchone()
        if item is None:
            raise ValueError("收件箱中没有这封邮件")
        subject, body, filename, data = item
        if not subject.lower().startswith("fw:"):
            subject = "Fw: " + subject
        subject = subject[:32].encode("gb2312")[:64].decode("gb2312", "ignore")
        return self.send(sender, recipient, subject, body, (filename, data) if filename else None)

    @staticmethod
    def validate_attachment(filename, data):
        filename = filename.upper()
        if not ATTACHMENT_NAME.fullmatch(filename) or not 1 <= len(data) <= MAX_ATTACHMENT_BYTES:
            raise ValueError("附件须为 1–1024 字节，文件名使用 DOS 8.3 格式（例如 NOTE.TXT）")
        return filename

    def attach_to_sent(self, sender, message_id, filename, data):
        filename = self.validate_attachment(filename, data)
        with closing(self.connection()) as db, db:
            key = self.mailbox_id(db, sender)
            result = db.execute("INSERT OR IGNORE INTO mail_attachments(mail_id,filename,data) "
                                "SELECT id, ?, ? FROM mail WHERE id = ? AND sender = ?",
                                (filename, data, message_id, key))
            if result.rowcount != 1:
                raise ValueError("邮件不存在或已有附件")

    def send(self, sender, recipient, subject, body, attachment=None):
        if not NAME.fullmatch(recipient):
            raise ValueError("请输入站内收件人账号")
        recipient = recipient.lower()
        if attachment is not None:
            filename, data = attachment
            filename = self.validate_attachment(filename, data)
        subject = subject.strip()
        body = body.strip()
        guest_text(subject, 64)
        guest_text(body, 1600, multiline=True)
        with closing(self.connection()) as db, db:
            # Resolve both account identities and write the message in one transaction.
            db.execute("BEGIN IMMEDIATE")
            sender_id = self.mailbox_id(db, sender)
            receiver = db.execute("SELECT mailbox_id FROM accounts WHERE name = ?", (recipient,)).fetchone()
            if receiver is None:
                raise ValueError("收件人不存在")
            recent = db.execute("SELECT COUNT(*) FROM mail WHERE sender = ? AND created >= datetime('now', '-1 minute')",
                                (sender_id,)).fetchone()[0]
            if recent >= 10:
                raise ValueError("发送过于频繁，请稍后再试")
            row = db.execute("INSERT INTO mail(sender,recipient,sender_name,recipient_name,subject,body,created) "
                       "VALUES (?,?,?,?,?,?,?)",
                       (sender_id, receiver[0], sender, recipient, subject, body,
                        datetime.now(timezone.utc).strftime('%Y-%m-%d %H:%M:%S')))
            if attachment is not None:
                db.execute("INSERT INTO mail_attachments(mail_id,filename,data) VALUES (?,?,?)",
                           (row.lastrowid, filename, data))
            return row.lastrowid


def guest_message(message, *, has_previous=False, has_next=False):
    # RL uses the legacy message header parser. It scans for a time ending in
    # 'm', then reads fixed headers and skips 158 bytes before the body.
    created = datetime.fromisoformat(message["created"])
    clock = created.strftime("%I:%M%p").lower().lstrip("0").encode("ascii")
    number = f"{message['id'] % 1_000_000:06}".encode("ascii")
    sender = (b"From: " + message["sender_name"].encode("ascii")).ljust(30)
    title = message["subject"].encode("gb2312")[:28].decode("gb2312", "ignore").encode("gb2312")
    date = (b"Date: " + created.date().isoformat().encode("ascii")).ljust(30)
    body = message["body"].replace("\r\n", "\n").replace("\r", "\n")
    # The client reads navigation flags at end-49 and end-44. This trailer
    # follows the reply marker, which the document renderer strips off.
    trailer = bytearray(b" " * 48 + b"~\x08")
    if has_previous:
        trailer[-49] = ord("C")
    if has_next:
        trailer[-44] = ord("A")
    attachment = message.get("attachment_name")
    footer = (b'\r\nThe file "' + attachment.encode("ascii") + b'" is attached. Download (Y/N)?~\x08'
              if attachment else b"\r\n(R)eply\r\n" + trailer)
    return (b"\r\n".join((number + b" MSG " + clock, sender, title, date))
            + b"\r\n" + b" " * 158 + b"\r\n" + body.replace("\n", "\r\n").encode("gb2312")
            + footer)
