#!/usr/bin/env python3
"""批量上架裕兴软件镜像到瀛海威时空复活站软件库。

走正式管理接口 POST /api/admin/software（与网页管理台上传完全同一条路径），
不直接操作数据库；服务端自动做 SHA-256 去重，重复上传会返回 409，本脚本
按“已上架即跳过”处理，所以可以反复运行（幂等）。

用法：
    python3 batch_upload_software.py --base https://复活站地址 --token <IHW_ADMIN_TOKEN> --dir 镜像目录
    python3 batch_upload_software.py --base http://127.0.0.1:8765 --token xxx --dir /data/images --unpublished

镜像目录结构（即 yuxing-images-catalog 包的结构）：
    系统/ 办公/ 学习/ 工具/ 游戏/ ...
脚本按“分类目录/文件名”在下方内置清单里查元数据（标题/机型），目录名不在
清单里的文件跳过并提示。

前置条件：
  - 服务端 ≥3.16.75（软件库功能）；
  - IHW_ADMIN_TOKEN 已在服务端配置（未配置时管理接口不可用）；
  - 镜像必须是恰好 1474560 字节的 .img/.ima（服务端硬性要求，不转换格式）。
"""

import argparse
import sys
from pathlib import Path
from urllib.parse import urlsplit
from urllib.request import Request, urlopen

import uuid

BOUNDARY = "----BatchUpload" + uuid.uuid4().hex

# 内置清单：目录名 -> (文件名, 标题, 机型, 备注)
# 标题上限 20 个 GB2312 字节（10 个汉字），与服务端校验一致。
CATALOG = {
    "系统": [
        ("YuXing.img", "裕兴中文上网软件", "裕兴F型",
         "上网软件主盘，实际适用 98 型与 F 型（服务端机型字段为单选）；是否上架先生定夺，可上架后下架"),
    ],
    "学习": [
        ("wps.img", "WPS 文字处理", "裕兴通用", ""),
        ("internet.ima", "跟我学 Internet", "裕兴通用", ""),
        ("win95-98.img", "跟我学 Windows 95", "裕兴98型", "98 型专用"),
        ("english-pictures.img", "看图学英语", "裕兴通用", ""),
        ("wubi.img", "五笔教程", "裕兴通用", "曾从内置列表移除，先生定夺是否上架"),
    ],
    "办公": [
        ("wps97ii-fonts.ima", "裕兴 WPS97 II 字库盘", "裕兴通用", ""),
        ("spreadsheet.ima", "裕兴电子表格", "裕兴通用", ""),
    ],
    "工具": [
        ("home-subtitler-d.ima", "家庭字幕机", "裕兴D型", "D 型专用"),
        ("assembler.ima", "裕兴汇编语言", "裕兴通用", ""),
    ],
    "游戏": [
        ("freecell-d.ima", "空心接龙", "裕兴D型", "D 型专用"),
    ],
    "不兼容-无法直接上传": [],  # dos-bc.img 737280 字节，服务端只收 1474560，不上传
}

DESCRIPTION_SUFFIX = "（批量上架）"


def api(base: str, path: str, token: str, payload: bytes | None = None,
        content_type: str | None = None, method: str = "GET") -> tuple[int, bytes]:
    request = Request(base.rstrip("/") + path, data=payload, method=method)
    request.add_header("Authorization", "Bearer " + token)
    if content_type:
        request.add_header("Content-Type", content_type)
    try:
        with urlopen(request, timeout=60) as response:
            return response.status, response.read()
    except Exception as error:  # noqa: BLE001 — 统一取状态码与正文
        status = getattr(error, "code", 0)
        body = error.read() if hasattr(error, "read") else str(error).encode()
        return status, body


def multipart(fields: dict[str, str], image: bytes, filename: str) -> bytes:
    lines: list[bytes] = []
    for name, value in fields.items():
        lines += [f"--{BOUNDARY}".encode(),
                  f'Content-Disposition: form-data; name="{name}"'.encode(), b"", value.encode("utf-8")]
    lines += [f"--{BOUNDARY}".encode(),
              f'Content-Disposition: form-data; name="file"; filename="{filename}"'.encode(),
              "Content-Type: application/octet-stream".encode(), b"", image,
              f"--{BOUNDARY}--".encode(), b""]
    return b"\r\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--base", required=True, help="复活站地址，如 https://…")
    parser.add_argument("--token", required=True, help="管理员密钥 IHW_ADMIN_TOKEN")
    parser.add_argument("--dir", required=True, help="镜像包解压目录")
    parser.add_argument("--list", dest="listing", help="上传清单 JSON（category/file/title/machine/description）；"
                        "缺省时使用内置的 yuxing-images-catalog 清单")
    parser.add_argument("--unpublished", action="store_true", help="只入库不发布（默认直接发布上架）")
    parser.add_argument("--dry-run", action="store_true", help="只检查清单与文件，不实际上传")
    args = parser.parse_args()

    if urlsplit(args.base).scheme not in ("http", "https"):
        print("× --base 需要 http(s) 地址")
        return 2
    root = Path(args.dir)
    if not root.is_dir():
        print(f"× 目录不存在：{root}")
        return 2

    if args.listing:
        import json
        listing = json.loads(Path(args.listing).read_text(encoding="utf-8"))
        plan = [(item["category"], Path(item["file"]).name, item["title"], item["machine"],
                 item.get("description", ""), root / item["file"], item.get("warn", "")) for item in listing]
    else:
        plan = []
        for category in sorted(CATALOG):
            for filename, title, machine, _note in CATALOG[category]:
                plan.append((category, filename, title, machine, _note, root / category / filename, ""))

    # 先取已上架列表，按文件名（服务端去重键）跳过重复。
    status, body = api(args.base, "/api/admin/software", args.token)
    if status != 200:
        print(f"× 读取软件库列表失败：HTTP {status} {body[:160].decode('utf-8', 'replace')}")
        return 2
    import json
    existing = {item["filename"]: item for item in json.loads(body)["items"]}
    if existing:
        print(f"• 软件库已有 {len(existing)} 项")

    ok = skipped = failed = 0
    for category, filename, title, machine, note, path, warn in plan:
        if warn.startswith("跳过"):
            print(f"• {filename}：{warn}")
            skipped += 1
            continue
        if not path.is_file():
            print(f"⚠ 缺文件，跳过：{category}/{filename}")
            failed += 1
            continue
        image = path.read_bytes()
        if len(image) != 1_474_560:
            print(f"⚠ 非 1.44MB，跳过：{category}/{filename}（{len(image)} 字节）")
            failed += 1
            continue
        if filename in existing:
            print(f"• 已存在，跳过：{filename}（{existing[filename]['title']}）")
            skipped += 1
            continue
        if args.dry_run:
            print(f"√ 待上传：{category}/{filename} → 「{title}」{machine}")
            ok += 1
            continue
        fields = {
            "title": title, "category": category, "machine": machine,
            "description": note or DESCRIPTION_SUFFIX,
            "published": "false" if args.unpublished else "true",
        }
        payload = multipart(fields, image, filename)
        status, body = api(args.base, "/api/admin/software", args.token, payload,
                           f"multipart/form-data; boundary={BOUNDARY}", method="POST")
        if status == 201:
            print(f"√ 上架成功：{filename} → 「{title}」")
            ok += 1
        elif status == 409:
            print(f"• 服务端已存在，跳过：{filename}")
            skipped += 1
        else:
            print(f"× 上传失败：{filename} HTTP {status} {body[:160].decode('utf-8', 'replace')}")
            failed += 1
    if not args.listing and (root / "不兼容-无法直接上传").is_dir():
        print("• 「不兼容-无法直接上传」目录的镜像未处理（服务端只收 1474560 字节标准 1.44MB）")
    print(f"完成：成功 {ok}，跳过 {skipped}，失败 {failed}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
