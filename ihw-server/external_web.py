"""Bounded public HTTP(S) to text conversion for the Yuxing browser."""

import asyncio
from html.parser import HTMLParser
import ipaddress
import socket
import textwrap
from urllib.parse import urljoin, urlsplit

from aiohttp import ClientSession, ClientTimeout, TCPConnector
from aiohttp.abc import AbstractResolver

MAX_BODY = 512 * 1024
MAX_REDIRECTS = 3


def public_url(value: str) -> str:
    if not value or len(value) > 500 or any(ord(char) < 33 for char in value) or "\\" in value:
        raise ValueError("无效的网址")
    if "://" not in value:
        value = "https://" + value
    parsed = urlsplit(value)
    if (parsed.scheme not in ("http", "https") or not parsed.hostname or parsed.username is not None
            or parsed.password is not None or parsed.port not in (None, 80 if parsed.scheme == "http" else 443)):
        raise ValueError("仅支持公共 HTTP 和 HTTPS 网页")
    try:
        ip = ipaddress.ip_address(parsed.hostname)
    except ValueError:
        return value
    if not ip.is_global or ip.is_multicast:
        raise ValueError("此地址不可访问")
    return value


class PublicResolver(AbstractResolver):
    async def resolve(self, host, port=0, family=socket.AF_UNSPEC):
        rows = await asyncio.get_running_loop().getaddrinfo(host, port, family=family, type=socket.SOCK_STREAM)
        addresses = []
        for af, _, proto, _, addr in rows:
            ip = ipaddress.ip_address(addr[0])
            if not ip.is_global or ip.is_multicast:
                raise OSError("Non-public address")
            addresses.append({"hostname": host, "host": addr[0], "port": port, "family": af,
                              "proto": proto, "flags": socket.AI_NUMERICHOST})
        return addresses

    async def close(self):
        pass


class TextPage(HTMLParser):
    SKIP = {"style", "script", "svg", "noscript", "template", "head"}
    BLOCK = {"p", "li", "main", "article", "div", "h1", "h2", "h3", "tr", "br", "section", "header", "footer"}

    def __init__(self, url):
        super().__init__()
        self.url = url
        self.parts = []
        self.links = []
        self.skip = []
        self.anchor = None

    def handle_starttag(self, tag, attrs):
        if tag in self.SKIP:
            self.skip.append(tag)
        if self.skip:
            return
        if tag in self.BLOCK:
            self.parts.append("\n")
        if tag == "a":
            self.anchor = (dict(attrs).get("href"), [])

    def handle_data(self, data):
        if self.skip:
            return
        self.parts.append(data)
        if self.anchor is not None:
            self.anchor[1].append(data)

    def handle_endtag(self, tag):
        if self.skip:
            if tag == self.skip[-1]:
                self.skip.pop()
            return
        if tag in self.BLOCK:
            self.parts.append("\n")
        if tag == "a" and self.anchor is not None:
            href, chunks = self.anchor
            self.anchor = None
            label = clean_text(" ".join(chunks))
            if href and label and len(self.links) < 8:
                try:
                    target = public_url(urljoin(self.url, href))
                except ValueError:
                    return
                if target not in {url for _, url in self.links}:
                    self.links.append((label[:18], target))


def clean_text(text: str) -> str:
    text = " ".join(text.split())
    text = "".join(char for char in text if ord(char) >= 32 and char not in "~\x7f")
    return text.encode("gb2312", "replace").decode("gb2312")


async def fetch_page(url: str):
    async with asyncio.timeout(10):
        async with ClientSession(connector=TCPConnector(resolver=PublicResolver()),
                                 timeout=ClientTimeout(total=6), auto_decompress=False,
                                 headers={"Accept-Encoding": "identity", "User-Agent": "IHW-Text-Browser/1.0"}) as client:
            for _ in range(MAX_REDIRECTS + 1):
                url = public_url(url)
                async with client.get(url, allow_redirects=False) as response:
                    if response.status in (301, 302, 303, 307, 308):
                        url = urljoin(url, response.headers.get("Location", ""))
                        continue
                    if response.status != 200 or response.content_type not in ("text/html", "text/plain", "application/xhtml+xml"):
                        raise ValueError("网页未返回可读的文本内容")
                    encoding = response.headers.get("Content-Encoding", "identity")
                    if encoding.lower() != "identity":
                        raise ValueError("该网页的压缩格式暂不支持")
                    data = bytearray()
                    async for chunk in response.content.iter_chunked(16384):
                        data.extend(chunk)
                        if len(data) > MAX_BODY:
                            raise ValueError("网页超过转码大小限制")
                    try:
                        text = data.decode(response.charset or "utf-8", "replace")
                    except LookupError:
                        text = data.decode("utf-8", "replace")
                    page = TextPage(url)
                    if response.content_type == "text/plain":
                        page.parts.append(text)
                    else:
                        page.feed(text)
                        page.close()
                    lines = []
                    for part in "".join(page.parts).splitlines():
                        lines.extend(textwrap.wrap(clean_text(part), width=15))
                        if len(lines) >= 60:
                            break
                    return url, lines[:60], page.links
            raise ValueError("网页跳转次数过多")
