#!/usr/bin/env python3
# ------------------------------------------------------------------------
# 名称：package-dist.py
# 说明：把 web/dist 打成分发用的 zip 包。
# 用法：python3 scripts/package-dist.py [输出目录]
#
#   默认输出到项目根的 dist-packages/ 目录，文件名带版本号。
#   版本号从 web/src/App.tsx 的 RELEASE_VERSION 读，不手写，避免包名和界面显示的版本对不上。
#
#   两种模式：
#     默认        不含 ROM 二进制，供覆盖更新（用户已有 roms/）
#     --full      含 ROM 二进制，供首次部署
#
#   打包前必须已经跑过 scripts/build-all.sh 或 web 下的 npm run build，
#   否则 web/dist 不存在会直接报错退出。
# ------------------------------------------------------------------------

import os
import re
import sys
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent          # ember-web/
DIST = ROOT / "web" / "dist"
APP_TSX = ROOT / "web" / "src" / "App.tsx"

# ROM / 磁盘镜像：--full 模式才带上
ROM_SUFFIXES = {".rom", ".nes", ".bin", ".fds", ".unf", ".unif"}


def read_release_version() -> str:
    """从 App.tsx 里读 RELEASE_VERSION，读不到就报错，不猜版本号。"""
    text = APP_TSX.read_text(encoding="utf-8")
    m = re.search(r"RELEASE_VERSION(?:\s*:\s*string)?\s*=\s*'([^']+)'", text)
    if not m:
        sys.exit(f"错误：在 {APP_TSX} 里找不到 RELEASE_VERSION，无法确定版本号。")
    return m.group(1)


def collect_files(include_roms: bool):
    """返回 (相对路径列表, 被跳过的 ROM 文件数)。"""
    kept, rom_skipped = [], 0
    for path in sorted(DIST.rglob("*")):
        if not path.is_file():
            continue
        rel = path.relative_to(DIST)
        # sourcemap 不随包分发
        if path.suffix == ".map":
            continue
        # 临时测试副本（__ 前缀）不打包
        if path.name.startswith("__"):
            continue
        if path.suffix.lower() in ROM_SUFFIXES and not include_roms:
            rom_skipped += 1
            continue
        kept.append(rel)
    return kept, rom_skipped


def main() -> None:
    if not DIST.is_dir():
        sys.exit(f"错误：找不到 {DIST}。请先构建前端（npm run build 或 scripts/build-all.sh）。")

    if not (DIST / "使用说明.txt").is_file():
        sys.exit(
            f"错误：{DIST / '使用说明.txt'} 不存在。\n"
            "该文件由 web/public/使用说明.txt 在构建时复制过来，"
            "请确认它还在，然后重新构建前端。"
        )

    include_roms = "--full" in sys.argv
    out_dir = ROOT.parent / "dist-packages"
    for arg in sys.argv[1:]:
        if not arg.startswith("--"):
            out_dir = Path(arg)
    out_dir.mkdir(parents=True, exist_ok=True)

    version = read_release_version()
    suffix = "full" if include_roms else "dist"
    out = out_dir / f"ember-web-{version}-{suffix}.zip"
    if out.exists():
        out.unlink()

    files, rom_skipped = collect_files(include_roms)

    # 包内统一套一层 ember-web/ 目录：解压后是一个干净的文件夹，
    # 不会把一堆文件散落到用户当前目录里。
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as zf:
        for rel in files:
            zf.write(DIST / rel, Path("ember-web") / rel)

    size = out.stat().st_size
    print(f"版本：{version}（{'完整部署版，含 ROM' if include_roms else '覆盖更新版，不含 ROM'}）")
    print(f"打包：{len(files)} 个文件")
    if rom_skipped:
        print(f"       跳过 {rom_skipped} 个 ROM 二进制（覆盖更新用 --full 才包含）")
    print(f"输出：{out}")
    print(f"大小：{size / 1024 / 1024:.2f} MB")

    import hashlib

    digest = hashlib.sha256(out.read_bytes()).hexdigest()
    print(f"SHA-256：{digest}")


if __name__ == "__main__":
    main()
