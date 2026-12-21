"""Persistent bulletin and in-memory online sessions for the iHW node."""

from collections.abc import Collection
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path
import os
import re
import tempfile

from server import DOCUMENTS

NAME = re.compile(r"[a-zA-Z0-9]{1,14}")
MAX_BULLETIN_BYTES = 2800  # Leave room for the document prefix and reply terminator.
MAX_MESSAGE_BYTES = 90


def guest_text(text: str, limit: int, *, multiline: bool = False) -> bytes:
    if multiline:
        text = text.replace("\r\n", "\n").replace("\r", "\n").replace("\n", "\r\n")
    if not text.strip() or any((ord(c) < 32 and not (multiline and c in "\r\n"))
                               or c in "~`\x7f" for c in text):
        raise ValueError("请输入正文，正文不能含协议控制符、波浪线或反引号")
    try:
        encoded = text.encode("gb2312")
    except UnicodeEncodeError as error:
        raise ValueError("有字符超出裕兴支持的 GB2312 字符集") from error
    if len(encoded) > limit:
        raise ValueError(f"正文不能超过 {limit} 个 GB2312 字节")
    return encoded


@dataclass(eq=False)
class OnlineUser:
    channel: int
    name: str
    kind: str
    signed_in_at: datetime = field(default_factory=lambda: datetime.now(timezone.utc))


class NodeState:
    def __init__(self, directory: Path | None):
        self.directory = directory
        self.documents = {}
        for key, (_, _, default) in DOCUMENTS.items():
            path = directory / f"{key}.gb2312" if directory else None
            self.documents[key] = path.read_bytes() if path and path.is_file() else default
        self.online: dict[int, OnlineUser] = {}

    def set_document(self, key: str, text: str):
        content = guest_text(text, MAX_BULLETIN_BYTES, multiline=True)
        path = self.directory / f"{key}.gb2312" if self.directory else None
        if path is not None:
            path.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as out:
                temp = Path(out.name)
                try:
                    out.write(content)
                    out.flush()
                    os.fsync(out.fileno())
                    os.replace(temp, path)
                finally:
                    temp.unlink(missing_ok=True)
        self.documents[key] = content

    def join(self, name: str, kind: str) -> OnlineUser:
        channel = next(number for number in range(1, 100) if number not in self.online)
        user = OnlineUser(channel, name, kind)
        self.online[channel] = user
        return user

    def leave(self, user: OnlineUser | None):
        if user is not None and self.online.get(user.channel) is user:
            self.online.pop(user.channel)

    def accounts_online(self):
        groups: dict[str, list[OnlineUser]] = {}
        for peer in self.online.values():
            groups.setdefault(peer.name, []).append(peer)
        return groups

    @staticmethod
    def access_label(group):
        return " + ".join(kind for kind in ("网页", "裕兴") if any(peer.kind == kind for peer in group))

    def peers(self, user: OnlineUser, receiving_channels: Collection[int]):
        return [{"name": name, "kind": self.access_label(group),
                 "canReceive": any(peer.kind == "网页" or peer.channel in receiving_channels for peer in group)}
                for name, group in self.accounts_online().items() if name != user.name]

    def guest_listing(self, source: OnlineUser, receiving_channels: Collection[int]) -> bytes:
        # The client reads a legacy channel field but calls the account by name.
        rows = []
        for name, group in self.accounts_online().items():
            if name == source.name:
                continue
            if any(peer.kind == "网页" or peer.channel in receiving_channels for peer in group):
                rows.append(f"{group[0].channel:03d}     {name:<14}".encode("ascii"))
        return b"\r\n".join([b"Users", *rows, b"", b""])
