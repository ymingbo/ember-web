"""Local Yuxing iHW service. The virtual modem owns AT commands and serial ACKs."""

import argparse
import asyncio
from dataclasses import dataclass, field
from typing import Callable
from enum import Enum, auto
import hmac


END = b"~\x08"
BULLETIN = (
    "裕兴世界公告栏\r\n"
    "欢迎来到复古实验站。\r\n"
    "这是一份自编的演示公告。\r\n"
    "您正在使用裕兴瀛海威时空客户端。\r\n"
    "本地节点提供历史软件体验。\r\n"
    "请使用翻页键阅读后续内容。\r\n"
    "\r\n"
    "电脑学校：第一课\r\n"
    "拨号成功后，电脑会向节点请求栏目目录。\r\n"
    "此页由节点发给裕兴客户端。\r\n"
    "\r\n"
    "实验站公告完。\r\n"
).encode("gb2312")
# File names are taken from the original client's document command table.
DOCUMENTS = {
    "bulletin": ("公告栏", "公告栏.TXT", BULLETIN),
    "classroom": ("电脑学校", "电脑课堂.TXT", "电脑学校\r\n第一课：拨号与电子邮件\r\n打开瀛海威主菜单可以找到各项服务。\r\n".encode("gb2312")),
    "library": ("图书馆", "图书馆.TXT", "裕兴图书馆\r\n阅读目录：拨号历史、学习机与软盘资料。\r\n".encode("gb2312")),
    "catalog": ("裕兴超市", "软件超市.TXT", "裕兴软件目录\r\n文字处理、电脑课堂、趣味软件。\r\n以上为仿真节点编写的介绍。\r\n".encode("gb2312")),
}
DOCUMENT_KEYS = {filename.encode("gb2312"): key for key, (_, filename, _) in DOCUMENTS.items()}
STOCK_FILENAME = b"DEMO.TXT"
STOCK_DIRECTORY = (
    b"=\r\n" + STOCK_FILENAME.ljust(27) + "演示行情".encode("gb2312") + b"\r\n\r\n" + END
)
STOCK_DOCUMENT = (
    "股市传真 - 演示行情\r\n"
    "这是复活站提供的示例数据。\r\n"
    "样例证券    昨收    今收\r\n"
    "000000      10.00   10.25\r\n"
).encode("gb2312")
# The library lists only the real published images; no placeholder entry.
LIBRARY_DIRECTORY = b"=\r\n\r\n" + END
MAX_LINE_BYTES = 128
MAX_COMPOSE_BYTES = 4096
COMPOSE_READY = b"Text>" + END
IDLE_TIMEOUT_SECONDS = 120


# The native forum directory parser starts at $6080 and reads fixed-width fields.
BOARD_NAME = "留言板".encode("gb2312")
FORUM_NAME = b"General"
FORUM_TITLE = "复活站论坛".encode("gb2312")
FORUM_PROMPT = b":  " + FORUM_NAME + b"\r\n" + END
FORUM_DIRECTORY = (
    b" " * 128 + b"----\r\n" + FORUM_NAME.ljust(16) + b"0000".ljust(15)
    + b"Revival   " + FORUM_TITLE + b"\r\n\r\n" + END
)


def library_prompt(username: bytes) -> bytes:
    # $AE82..$AE8B holds at most eight ASCII bytes followed by CR and NUL.
    # Preserve the full login identity everywhere outside this display field.
    return b"the " + username[:8] + b" \r\n" + END


def document_frame(content: bytes) -> bytes:
    document = b"*" + content
    if not document.endswith(b"\r\n"):
        document += b"\r\n"
    # The original document viewer reads complete 384-byte pages.
    padding = min((-len(document)) % 384, 3072 - len(END) - len(document))
    return document + b" " * padding + END


BROWSER_HOME = "http://revival.local/"
BROWSER_ABOUT = BROWSER_HOME + "about"


def local_browser_page(url):
    address = url.strip().lower().removeprefix("http://").removeprefix("https://").rstrip("/")
    if address == "revival.local":
        return BROWSER_HOME, ["裕兴瀛海威时空复活站", "欢迎使用原版裕兴浏览器。"], [("关于复活站", BROWSER_ABOUT)]
    if address == "revival.local/about":
        return BROWSER_ABOUT, ["关于复活站", "这里是供裕兴浏览器阅读的本地文字页面。"], []
    return None


def browser_frame(text: str, status: bytes = b"01") -> bytes:
    # Unlike normal iHW replies, Lynx screen frames finish with two status digits.
    return text.encode("gb2312") + b"~~" + status


class BrowserPhase(Enum):
    USERNAME = auto()
    PASSWORD = auto()
    SHELL = auto()
    PAGE = auto()
    ADDRESS = auto()
    COMMAND = auto()
    HOME_PROMPT = auto()


@dataclass
class BrowserSession:
    phase: BrowserPhase = BrowserPhase.USERNAME
    page: str = "home"
    requested_url: str | None = None
    external_view: tuple | None = None
    link_index: int = 0
    history: list[tuple] = field(default_factory=list)

    def external_page(self, url, lines, links) -> bytes:
        if self.external_view is not None:
            self.history.append(self.external_view)
            del self.history[:-8]
        self.external_view = (url, lines, links)
        self.link_index = 0
        return self.screen()

    def external_error(self, text) -> bytes:
        return browser_frame("\x1b[2J\x1b[1;1H无法打开网页\r\n" + text + "\r\n按 G 可重新输入网址。\r\n")

    def external_links(self) -> str:
        links = self.external_view[2] if self.external_view else []
        return "".join(("\x1b[7m" if i == self.link_index else "\x1b[0m")
                       + label + "\x1b[0m\r\n" for i, (label, _) in enumerate(links))

    def screen(self) -> bytes:
        if self.external_view:
            _, lines, links = self.external_view
            content = "\x1b[2J\x1b[1;1H"
            if links:
                content += self.external_links() + "\r\n"
            content += "\r\n".join(lines or ["此页无可显示的正文。"])
            return browser_frame(content + "\r\n")
        url = BROWSER_ABOUT if self.page == "about" else BROWSER_HOME
        _, lines, links = local_browser_page(url)
        content = "\x1b[1;1H" + "\r\n".join(lines) + "\r\n"
        if links:
            content += "\x1b[7m" + links[0][0] + "\x1b[0m\r\n"
        return browser_frame(content)

    def respond(self, line: bytes) -> bytes:
        if line == b"\x03" and self.phase in (BrowserPhase.PAGE, BrowserPhase.ADDRESS, BrowserPhase.HOME_PROMPT):
            # The original browser waits for a complete ~~NN screen frame after Ctrl+C.
            self.phase = BrowserPhase.COMMAND
            self.requested_url = None
            return self.screen()
        if self.phase is BrowserPhase.USERNAME:
            self.phase = BrowserPhase.PASSWORD
            return b"Password:"
        if self.phase is BrowserPhase.PASSWORD:
            # The original client sends embedded legacy login fields here. This
            # simulated node discards them; the account was verified by iHW login.
            self.phase = BrowserPhase.SHELL
            return b"node:"
        if self.phase is BrowserPhase.SHELL:
            if line.lower().startswith(b"lynx "):
                self.phase = BrowserPhase.PAGE
                return self.screen()
            return b"node:"
        if self.phase in (BrowserPhase.ADDRESS, BrowserPhase.COMMAND):
            self.phase = BrowserPhase.PAGE
            url = line.decode("ascii", "replace").strip()
            if not url:
                return self.screen()
            if url.upper() == "EXIT":
                # G opens a station-address field. The original exits locally
                # only when EXIT is entered in the prompt opened by Ctrl+C.
                return browser_frame("\x1b[2J\x1b[1;1H退出裕兴浏览器\r\n按 Ctrl+C 打开退出提示，\r\n输入 EXIT 并按回车。\r\n")
            local = local_browser_page(url)
            if local is not None:
                self.external_view = None
                self.history.clear()
                self.page = "about" if local[0] == BROWSER_ABOUT else "home"
                return self.screen()
            self.requested_url = url
            return b""
        if self.phase is BrowserPhase.HOME_PROMPT:
            self.phase = BrowserPhase.PAGE
            if line.lower() == b"y":
                self.page = "home"
                self.external_view = None
                self.history.clear()
                return self.screen()
            return self.screen()
        if self.external_view:
            _, _, links = self.external_view
            if line in (b"2", b"8") and links:
                direction = 1 if line == b"2" else -1
                self.link_index = (self.link_index + direction) % len(links)
                return browser_frame("\x1b[1;1H" + self.external_links(), b"02")
            if line == b"6" and links:
                self.requested_url = links[self.link_index][1]
                return b""
            if line in (b"4", b"b"):
                self.external_view = self.history.pop() if self.history else None
                self.link_index = 0
                return self.screen()
        if line in (b"2", b"8"):
            line_update = "\x1b[3;1H\x1b[7m关于复活站\x1b[0m" if self.page == "home" else ""
            return browser_frame(line_update, b"02")
        if line == b"6" and self.page == "home":
            self.page = "about"
            return self.screen()
        if line in (b"4", b"b") and self.page != "home":
            self.page = "home"
            return self.screen()
        if line == b"g":
            self.phase = BrowserPhase.ADDRESS
            # 07 selects the guest's built-in station-address prompt.
            return browser_frame("", b"07")
        if line == b"m":
            self.phase = BrowserPhase.HOME_PROMPT
            return browser_frame("\x1b[22;1H返回主页？(Y/N)")
        if line == b"d":
            # 历史：列出已访问页面并允许跳回。
            if not self.history:
                return browser_frame("\x1b[22;1H没有历史记录。")
            entries = "\r\n".join(f"{index + 1}. {url}" for index, url in enumerate(self.history))
            return browser_frame("\x1b[1;1H历史记录：\r\n" + entries + "\r\n")
        if line == b"s":
            # 存盘：原版把当前页面存到本地磁盘；此处按原版提示回显。
            return browser_frame("\x1b[22;1H存盘完成。")
        return self.screen()


class Phase(Enum):
    USERNAME = auto()
    PASSWORD = auto()
    ONLINE = auto()
    CLOSED = auto()


@dataclass
class Session:
    username: bytes
    password: bytes
    phase: Phase = Phase.USERNAME
    get_document: Callable[[str], bytes] = lambda key: DOCUMENTS[key][2]
    lookup_account: Callable | None = None
    browser: BrowserSession | None = None
    forum_open: bool = False
    board: bool = False
    discussion_selected: bool = False
    library_open: bool = False
    list_posts: Callable = lambda: []
    forum_position: int = 0
    mail_open: bool = False
    submit_message: Callable | None = None
    draft_phase: str = ""
    draft_to: str = ""
    draft_title: str = ""
    reply_post: dict | None = None
    reply_mail: dict | None = None
    draft_reply_to: int | None = None
    draft_original: str = ""
    draft_quote: bool = False
    submitted_message_id: int | None = None
    offer_forum_attachments: bool = False
    forum_attachment_offer: int | None = None
    forum_threads: dict[bytes, int] = field(default_factory=dict)

    def compose(self, line: bytes) -> bytes:
        if self.draft_phase == "body":
            self.draft_phase = ""
            self.submitted_message_id = None
            if line == b"\0X":
                return END
            try:
                body = line.decode("gb2312").replace("\r\n", "\n").replace("\r", "\n").strip()
                if self.draft_quote and self.draft_original and body:
                    prefix = "\n\n引用原文：\n"
                    excerpt = self.draft_original.replace("\r\n", "\n").replace("\r", "\n")[:200]
                    if self.forum_open:
                        excerpt = excerpt[:max(0, 1000 - len(body) - len(prefix))]
                    else:
                        used = len((body + prefix).replace("\n", "\r\n").encode("gb2312"))
                        remaining = max(0, 1600 - used)
                        excerpt = excerpt.replace("\n", "\r\n").encode("gb2312")[:remaining].decode("gb2312", "ignore")
                    if excerpt:
                        body += prefix + excerpt.rstrip()
                self.submitted_message_id = self.submit_message(self.forum_open, self.username.decode("ascii"), self.draft_to,
                                    self.draft_title, body, self.draft_reply_to)
            except (ValueError, RuntimeError):
                return "未能保存消息，请检查标题和正文。".encode("gb2312") + END
            return b"Message queued" + END
        if line.upper() == b"X":
            self.draft_phase = ""
            return END
        if self.draft_phase in ("quote", "quote_ack"):
            choice = line.upper()
            if self.draft_phase == "quote" and choice == b"Y":
                self.draft_phase = "quote_ack"
                self.draft_quote = True
                return END
            if (self.draft_phase, choice) not in (("quote", b"N"), ("quote_ack", b"A")):
                self.draft_phase = ""
                return END
            self.draft_phase = "body"
            return COMPOSE_READY
        if self.draft_phase == "recipient":
            recipient = line.strip().lower()
            if self.forum_open:
                valid = recipient in (b"", b"all")
            else:
                valid = bool(recipient and self.lookup_account(recipient))
            if not valid:
                self.draft_phase = ""
                return b"Unknown recipient" + END
            self.draft_to = recipient.decode("ascii")
            self.draft_phase = "title"
            # The original checks ')' two bytes before the normal terminator.
            return b"(To) " + END
        try:
            title = line.decode("gb2312").strip()
        except UnicodeDecodeError:
            title = ""
        if not title or len(title) > 32:
            self.draft_phase = ""
            # A trailing colon tells the original composer to cancel the upload.
            return b"Invalid subject:" + END
        self.draft_title = title
        self.draft_phase = "body"
        return COMPOSE_READY


    @staticmethod
    def greeting() -> bytes:
        return b"Welcome to the local iHW reconstruction" + END

    def respond(self, line: bytes) -> bytes:
        if self.phase is Phase.USERNAME:
            if self.lookup_account is not None:
                account = self.lookup_account(line)
                if account is not None:
                    name, self.verify_password = account
                    self.username = name.encode("ascii")
            else:
                account = hmac.compare_digest(line, self.username)
                self.verify_password = lambda password: hmac.compare_digest(password, self.password)
            if not account:
                self.phase = Phase.CLOSED
                return b"Unknown user" + END
            self.phase = Phase.PASSWORD
            # The client checks for a lowercase d four bytes before the end.
            return b"Password:" + END

        if self.phase is Phase.PASSWORD:
            if not self.verify_password(line):
                self.phase = Phase.CLOSED
                return b"Invalid password" + END
            self.phase = Phase.ONLINE
            # The client checks for t): immediately before the frame terminator.
            return b"(credit):" + END

        if self.phase is Phase.CLOSED:
            return b""

        command = line.upper()
        if self.draft_phase:
            return self.compose(line)
        if command == b"R" and self.submit_message and (self.forum_open or self.mail_open):
            item = self.reply_post if self.forum_open else self.reply_mail
            if item is not None:
                self.draft_to = "" if self.forum_open else item["sender_name"]
                title = item["title"] if self.forum_open else item["subject"]
                self.draft_title = title[:32] if title.lower().startswith("re:") else "Re: " + title[:28]
                self.draft_reply_to = item["id"] if self.forum_open else None
                self.draft_original = item["body"]
                self.draft_quote = False
                self.draft_phase = "quote"
            return END
        # The reader closes a post with X, yet remains in the same discussion.
        if (command == b"W" and self.discussion_selected and not self.mail_open
                and not self.library_open and self.browser is None):
            self.forum_open = True
        if command == b"W" and self.submit_message and (self.forum_open or self.mail_open):
            self.draft_reply_to = None
            self.draft_quote = False
            self.draft_phase = "recipient"
            return END
        if self.mail_open and command == b"X":
            self.mail_open = False
            return END
        if self.browser is None and command == b"E":
            self.discussion_selected = self.board = False
            self.reply_mail = None
            self.mail_open = True
            self.forum_open = self.library_open = False
            return END
        if self.browser is not None:
            if command == b"EXIT" and self.browser.phase in (BrowserPhase.SHELL, BrowserPhase.PAGE, BrowserPhase.COMMAND):
                self.browser = None
                return END
            return self.browser.respond(line)
        if command == b"T YUXING.IHW.COM.CN":
            self.forum_open = False
            self.browser = BrowserSession()
            return b"login:"
        if command == b"L":
            self.forum_open = self.mail_open = False
            self.library_open = True
            # The library waits for "he ", then a name ending in a space, before reading END.
            return library_prompt(self.username)
        if self.library_open:
            if command == b"S?":
                # The library selector looks for a dashed heading and a blank row.
                return b"-\r\n\r\n" + END
            if command == b"X":
                self.library_open = False
                return END
        if command in (b"F", b"BF"):
            self.discussion_selected = True
            self.board = command == b"BF"
            self.forum_position = 0
            self.forum_threads.clear()
            self.library_open = self.mail_open = False
            self.reply_post = None
            self.forum_attachment_offer = None
            self.forum_open = True
            return b":  " + BOARD_NAME + b"\r\n" + END if self.board else FORUM_PROMPT
        thread_request = command.startswith(b"R ") and bool(self.forum_threads)
        # Closing a reader with X also leaves the forum selector available.
        # Its next S? needs the directory frame, even without another F/BF.
        directory_request = command == b"S?" and self.discussion_selected
        if (command in (b"RF", b"FLFBF") or thread_request or directory_request) and not self.mail_open and not self.library_open:
            # The original can send X and then read again or select another
            # cached thread without sending F to reopen the forum.
            self.forum_open = True
        if self.forum_open:
            if command == b"FLFBF":
                from forum import guest_threads
                frame, self.forum_threads = guest_threads(self.list_posts())
                return frame
            if command == b"S?":
                count = f"{min(len(self.list_posts()), 9999):04}".encode()
                directory = FORUM_DIRECTORY.replace(b"0000", count, 1)
                if self.board:
                    directory = directory.replace(FORUM_NAME.ljust(16), b"Board".ljust(16)).replace(FORUM_TITLE, BOARD_NAME)
                return directory
            if self.board and command.rstrip(b" ") == b"BOARD":
                return b":  " + BOARD_NAME + b"\r\n" + END
            if command.rstrip(b" ") == FORUM_NAME.upper() and not self.board:
                return FORUM_PROMPT
            selected_thread = self.forum_threads.get(command[2:].strip()) if command.startswith(b"R ") else None
            if command in (b"RF", b"P", b"N") or command.startswith(b"R "):
                from forum import guest_post
                posts = self.list_posts()
                if command.startswith(b"R "):
                    self.forum_position = next((i for i, post in enumerate(posts) if post["id"] == selected_thread), -1)
                elif command == b"RF":
                    self.forum_position = 0
                elif command == b"P":
                    self.forum_position -= 1
                else:
                    self.forum_position += 1
                if not 0 <= self.forum_position < len(posts):
                    self.forum_position = min(max(self.forum_position, 0), max(0, len(posts) - 1))
                    self.reply_post = None
                    self.forum_attachment_offer = None
                    if command.startswith(b"R "):
                        return b"    Message no longer available\r\n" + END
                    # The reader parses P/N as a fixed-width post even at either edge.
                    # Keep the real post as the reply target, without re-offering its attachment.
                    if posts and command in (b"P", b"N"):
                        self.reply_post = posts[self.forum_position]
                        notice = "已到第一帖。" if command == b"P" else "已到最后一帖。"
                        display = dict(self.reply_post, body=notice + "\n" + self.reply_post["body"])
                        return guest_post(display, board=self.board)
                    return b"Sorry, no more messages.\r\n" + END
                self.reply_post = posts[self.forum_position]
                offer = self.offer_forum_attachments and self.reply_post.get("attachment_name")
                self.forum_attachment_offer = self.reply_post["id"] if offer else None
                return guest_post(self.reply_post, offer_attachment=bool(offer), board=self.board)
            if command == b"W":
                return END
            if command == b"X":
                self.forum_open = False
                return END
        if command == b"/P OFF":
            return END
        if command == b"LS YUXING2":
            return b"\r\n".join(DOCUMENT_KEYS) + b"\r\n" + END
        if command.startswith(b"LD ") and command.endswith(b" A"):
            key = DOCUMENT_KEYS.get(command[3:-2])
            if key is not None:
                return document_frame(self.get_document(key))
            if command[3:-2] == STOCK_FILENAME:
                return document_frame(STOCK_DOCUMENT)
            # A plain error frame leaves the guest waiting for the document's '*'.
            return document_frame("该文件在本站不可用。".encode("gb2312"))
        if command == b"LLCL":
            return STOCK_DIRECTORY
        if command == b"LCL":
            return LIBRARY_DIRECTORY if self.library_open else b"=\r\n\r\n" + END
        if command == b"RL":
            return b"Sorry, no new messages.\r\n" + END
        if command == b"A":
            return b"User:  " + self.username + b"\r\nCredit:  0\r\n" + END
        if command == b"EXIT":
            self.phase = Phase.CLOSED
            return b"Bye" + END
        return END


async def handle_client(reader, writer, username: bytes, password: bytes):
    session = Session(username, password)
    try:
        writer.write(session.greeting())
        await writer.drain()
        while session.phase is not Phase.CLOSED:
            line = await asyncio.wait_for(reader.readuntil(b"\r"), IDLE_TIMEOUT_SECONDS)
            writer.write(session.respond(line[:-1]))
            await writer.drain()
    except (asyncio.IncompleteReadError, asyncio.LimitOverrunError, OSError, TimeoutError):
        pass
    finally:
        writer.close()
        try:
            await writer.wait_closed()
        except OSError:
            pass


async def serve(port: int, username: bytes, password: bytes):
    async def connection(reader, writer):
        await handle_client(reader, writer, username, password)

    server = await asyncio.start_server(connection, "127.0.0.1", port, limit=MAX_LINE_BYTES)
    async with server:
        print(f"iHW compatibility service listening on 127.0.0.1:{server.sockets[0].getsockname()[1]}", flush=True)
        await server.serve_forever()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--username", default="demo", help="local test account")
    parser.add_argument("--password", default="demo", help="local test account password")
    args = parser.parse_args()
    if not 0 <= args.port <= 65535:
        parser.error("port must be between 0 and 65535")
    if any(not value.isascii() or not value.isalnum() or len(value) > 14 for value in (args.username, args.password)):
        parser.error("local test credentials must be 1–14 ASCII letters or digits")
    try:
        asyncio.run(serve(args.port, args.username.encode("ascii"), args.password.encode("ascii")))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
