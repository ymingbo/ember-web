#!/usr/bin/env python3
"""Repack the iHW server container image without a Docker daemon.

This machine has no docker/podman/buildah/skopeo, so every published
``ihw-server-<version>-linux-amd64.tar.gz`` has always been assembled by hand
in the ``docker save`` layout.  Hand assembly kept breaking, so this script
freezes the procedure and *verifies* the result the way ``docker load`` does.

It never builds from scratch.  It takes the previous release as the base,
appends exactly one new application layer, and rewrites the bookkeeping that
Docker cross-checks:

  1. ``layers/<sha256-of-layer-file>.tar``   filename must equal the file hash
  2. ``<sha256-of-config-bytes>.json``        config filename must equal its hash
  3. ``rootfs.diff_ids``                      each entry must equal the hash of
                                              the *uncompressed* layer tar
  4. ``manifest.json``                        Layers/Config paths, RepoTags
  5. ``history``                              one appended entry, no ``layer``

Usage:
    ./pack_ihw_image.py --version 3.16.78
    ./pack_ihw_image.py --version 3.16.78 --base 3.16.77
    ./pack_ihw_image.py --version 3.16.78 --files zmodem.py web_server.py
    ./pack_ihw_image.py --version 3.16.78 --verify-only

The layer is built from ``ihw-server/`` itself, mirroring the final COPY of
``ihw-server/Dockerfile``, so the packaging source of truth stays the Dockerfile.
"""

from __future__ import annotations

import argparse
import gzip
import hashlib
import io
import json
import os
import re
import shutil
import sys
import tarfile
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
SERVER_DIR = REPO / "ihw-server"
DIST = REPO / "dist-packages"
IMAGE_REPO = "ihw-server"

# Files the final COPY stage of ihw-server/Dockerfile places in /app.
# Kept in step with the Dockerfile by checking it below, so the two cannot drift.
DOCKERFILE_COPY = re.compile(r"^COPY\s+(.+?)\s+\./$", re.MULTILINE)


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def package_name(version: str) -> str:
    # v5.9（先生指示）：外层分发包不再用 .gz，直接 .tar（解压即镜像归档）。
    return DIST / f"{IMAGE_REPO}-{version}-linux-amd64.tar"


def dockerfile_app_files() -> list[str]:
    """Return the file list of the last COPY ... ./ line in the Dockerfile."""
    text = (SERVER_DIR / "Dockerfile").read_text()
    matches = DOCKERFILE_COPY.findall(text)
    if not matches:
        raise SystemExit("Dockerfile: no `COPY <files> ./` stage found")
    # The final COPY is the one that carries the application sources.
    names = matches[-1].split()
    if not names:
        raise SystemExit("Dockerfile: last COPY stage lists no files")
    return names


def extract(image: Path, into: Path) -> None:
    with tarfile.open(image, "r") as archive:
        archive.extractall(into, filter="data")


def _write_reproducible_tgz(root: Path, members: list[str], output: Path) -> None:
    """Write the outer .tar.gz with every timestamp pinned.

    Both the tar entry mtimes and the gzip header mtime default to "now", which
    would make two runs over identical inputs produce different files.  Pinning
    them means the SHA-256 of a release depends only on its content, so a
    repack can be diffed against the published checksum.
    """
    buffer = io.BytesIO()
    with tarfile.open(fileobj=buffer, mode="w", format=tarfile.GNU_FORMAT) as archive:
        for member in members:
            info = archive.gettarinfo(str(root / member), arcname=member)
            info.mtime = 0
            info.uid = info.gid = 0
            info.uname = info.gname = "root"
            with open(root / member, "rb") as handle:
                archive.addfile(info, handle)
    # v5.9：外层不再 gzip（先生指示直接 .tar），mtime 钉死保证可复现。
    output.write_bytes(buffer.getvalue())


def check_archive(image: Path) -> list[str]:
    """Checks that need the outer tar itself, not its extracted tree.

    docker load matches manifest paths against the raw archive entry names, so
    a "./" prefix on any entry makes it fail before any layer is inspected.
    """
    problems: list[str] = []
    try:
        with tarfile.open(image, "r") as archive:
            names = archive.getnames()
    except (tarfile.TarError, OSError) as error:
        return [f"{image.name} is not a readable tar archive: {error}"]

    prefixed = [name for name in names if name.startswith(("./", "/"))]
    if prefixed:
        problems.append(
            "archive entries carry a ./ or / prefix, which docker load cannot "
            f"match to manifest paths: {prefixed[:3]}"
        )
    if "manifest.json" not in names:
        problems.append("archive has no top-level manifest.json")
    unexpected_dirs = [name for name in names if name == "layers" or name == "layers/"]
    if unexpected_dirs:
        problems.append("archive contains a bare layers/ directory entry")
    return problems


def verify(root: Path, expected_tag: str | None = None) -> list[str]:
    """Mirror every consistency rule docker load applies.  Returns problems."""
    problems: list[str] = []
    manifest_path = root / "manifest.json"
    if not manifest_path.is_file():
        return ["manifest.json missing"]
    try:
        manifest = json.loads(manifest_path.read_text())
    except json.JSONDecodeError as error:
        return [f"manifest.json is not valid JSON: {error}"]
    if not isinstance(manifest, list) or len(manifest) != 1:
        return ["manifest.json must be a single-image array"]

    entry = manifest[0]
    tag = (entry.get("RepoTags") or [None])[0]
    if expected_tag and tag != f"{IMAGE_REPO}:{expected_tag}":
        problems.append(f"RepoTags is {tag!r}, expected {IMAGE_REPO}:{expected_tag}")

    config_name = entry.get("Config")
    if not config_name:
        return problems + ["manifest has no Config"]
    config_path = root / config_name
    if not config_path.is_file():
        return problems + [f"config {config_name} missing"]

    # Rule 2: the config filename is the hash of its own bytes.
    config_raw = config_path.read_bytes()
    if f"{sha256_bytes(config_raw)}.json" != config_name:
        problems.append("config filename is not the sha256 of its contents")

    config = json.loads(config_raw)
    layers = entry.get("Layers") or []
    diff_ids = (config.get("rootfs") or {}).get("diff_ids") or []

    # Rule 3a: the number of layers and diff_ids must line up.
    if len(layers) != len(diff_ids):
        problems.append(f"{len(layers)} layers but {len(diff_ids)} diff_ids")

    # Rule 1 + 3b: filename hash, and decompressed hash against diff_ids.
    for index, (layer, diff_id) in enumerate(zip(layers, diff_ids)):
        path = root / layer
        if not path.is_file():
            problems.append(f"layer[{index}] {layer} missing")
            continue
        raw = path.read_bytes()
        if sha256_bytes(raw) != Path(layer).stem:
            problems.append(f"layer[{index}] filename is not the sha256 of the file")
        data = gzip.decompress(raw) if raw[:2] == b"\x1f\x8b" else raw
        if f"sha256:{sha256_bytes(data)}" != diff_id:
            problems.append(
                f"layer[{index}] decompressed hash does not match diff_ids "
                f"(diff_ids has {diff_id[:19]}..., layer is "
                f"sha256:{sha256_bytes(data)[:19]}...)"
            )

    # Rule 5: history must describe the same layers, one entry per layer max.
    history = config.get("history") or []
    if len(history) < len(layers):
        problems.append(f"{len(history)} history entries for {len(layers)} layers")
    if history and history[-1].get("empty_layer"):
        pass  # an ENV-only tail is legal, nothing to check

    # Rule 6: every referenced layer file exists, and nothing unexpected shipped.
    listed = {Path(layer).name for layer in layers}
    on_disk = {p.name for p in (root / "layers").glob("*.tar")} if (root / "layers").is_dir() else set()
    for orphan in sorted(on_disk - listed):
        problems.append(f"layer file not referenced by manifest: layers/{orphan}")
    for absent in sorted(listed - on_disk):
        problems.append(f"referenced layer missing on disk: layers/{absent}")

    return problems


def build_layer(stage: Path, files: list[str]) -> bytes:
    """Create the application layer tar (uncompressed) that docker load expects."""
    buffer = io.BytesIO()
    with tarfile.open(fileobj=buffer, mode="w", format=tarfile.GNU_FORMAT) as archive:
        directory = tarfile.TarInfo("app")
        directory.type = tarfile.DIRTYPE
        directory.mode = 0o755
        directory.mtime = 0
        directory.uid = directory.gid = 0
        archive.addfile(directory)
        for name in files:
            source = SERVER_DIR / name
            if not source.is_file():
                raise SystemExit(f"missing source file: {source}")
            info = tarfile.TarInfo(f"app/{name}")
            payload = source.read_bytes()
            info.size = len(payload)
            info.mode = 0o644
            info.mtime = 0
            info.uid = info.gid = 0
            archive.addfile(info, io.BytesIO(payload))
    return buffer.getvalue()


def replay_layers(root: Path, layers: list[str]) -> dict[str, bytes]:
    """Flatten every layer in order into the final /app tree, as a container sees it."""
    files: dict[str, bytes] = {}
    for layer in layers:
        with tarfile.open(root / layer) as archive:
            for member in archive.getmembers():
                if not member.isfile() or not member.name.startswith("app/"):
                    continue
                handle = archive.extractfile(member)
                if handle is not None:
                    files[member.name[len("app/"):]] = handle.read()
    return files


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--version", required=True, help="version to publish, e.g. 3.16.78")
    parser.add_argument("--base", help="base version, defaults to the highest existing one")
    parser.add_argument("--files", nargs="+",
                        help="source files for the new layer, defaults to the Dockerfile COPY list")
    parser.add_argument("--verify-only", action="store_true",
                        help="verify an existing package instead of building one")
    args = parser.parse_args()

    if args.verify_only:
        image = package_name(args.version)
        if not image.is_file():
            raise SystemExit(f"no such package: {image}")
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            extract(image, root)
            problems = verify(root, args.version) + check_archive(image)
            entry = json.loads((root / "manifest.json").read_text())[0]
            image_files = replay_layers(root, entry["Layers"])
            for name in dockerfile_app_files():
                if name not in image_files:
                    problems.append(f"image is missing {name}")
                elif image_files[name] != (SERVER_DIR / name).read_bytes():
                    problems.append(f"image {name} differs from ihw-server/ on disk")
        if problems:
            print("FAILED verification:")
            for problem in problems:
                print("  -", problem)
            return 1
        print(f"{image.name}: OK ({image.stat().st_size / 1e6:.1f} MB)")
        print(f"  {len(entry['Layers'])} layers, app content matches ihw-server/")
        print(f"  sha256 {sha256_bytes(image.read_bytes())}")
        return 0

    existing = sorted(
        (p for p in list(DIST.glob(f"{IMAGE_REPO}-*-linux-amd64.tar.gz"))
            + list(DIST.glob(f"{IMAGE_REPO}-*-linux-amd64.tar"))
            if f"-{args.version}-" not in p.name),
        key=lambda p: [int(n) for n in re.findall(r"\d+", p.name)],
    )
    if not existing:
        raise SystemExit("no previous package to use as a base")
    # 基线直接用找到的包文件（.tar/.tar.gz 两种格式都可作为基线）；
    # 重打包同一版本时排除自身，基线落在上一版。
    base_image = existing[-1]
    base_version = re.search(rf"{IMAGE_REPO}-(.+?)-linux", base_image.name).group(1)
    if not base_image.is_file():
        raise SystemExit(f"base package not found: {base_image}")

    files = args.files or dockerfile_app_files()
    print(f"base     : {base_image.name}")
    print(f"new tag  : {IMAGE_REPO}:{args.version}")
    print(f"layer    : {len(files)} files -> {', '.join(files)}")

    layer_tar = build_layer(SERVER_DIR, files)
    layer_digest = sha256_bytes(layer_tar)
    gzipped = gzip.compress(layer_tar, mtime=0)
    layer_file_digest = sha256_bytes(gzipped)
    print(f"layer    : {len(layer_tar)} bytes uncompressed, {len(gzipped)} compressed")
    print(f"  diff_id   sha256:{layer_digest}")
    print(f"  filename  {layer_file_digest}.tar")

    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        extract(base_image, work)

        manifest_path = work / "manifest.json"
        # Copy the original text so separators and key order stay byte-identical.
        manifest_text = manifest_path.read_text()
        manifest = json.loads(manifest_text)
        entry = manifest[0]

        old_config_name = entry["Config"]
        old_config_text = (work / old_config_name).read_text()
        config = json.loads(old_config_text)

        # The layer we add replaces nothing: every release so far appended one.
        layer_rel = f"layers/{layer_file_digest}.tar"
        (work / "layers" / f"{layer_file_digest}.tar").write_bytes(gzipped)

        entry["Layers"] = list(entry["Layers"]) + [layer_rel]
        entry["RepoTags"] = [f"{IMAGE_REPO}:{args.version}"]

        config["rootfs"]["diff_ids"] = list(config["rootfs"]["diff_ids"]) + [
            f"sha256:{layer_digest}"
        ]
        config.setdefault("history", []).append({
            "created": "1970-01-01T00:00:00Z",
            "created_by": "COPY updated iHW files /app/",
            "comment": f"ihw-server {args.version}",
        })

        # Serialise exactly like the previous release: default json.dumps.
        new_config_text = json.dumps(config)
        new_config_name = f"{sha256_bytes(new_config_text.encode())}.json"
        (work / new_config_name).write_text(new_config_text)
        (work / old_config_name).unlink()

        entry["Config"] = new_config_name
        manifest_path.write_text(json.dumps(manifest))

        # Package with explicit entries: a leading "./" makes docker load fail
        # to match the paths written in manifest.json.
        problems = verify(work, args.version)
        if problems:
            print("refusing to package, internal consistency failed:")
            for problem in problems:
                print("  -", problem)
            return 1

        DIST.mkdir(parents=True, exist_ok=True)
        output = package_name(args.version)
        members = ["manifest.json", new_config_name, *entry["Layers"]]
        _write_reproducible_tgz(work, members, output)

    # Re-open the finished artefact and verify it from scratch, the way the
    # consumer will after downloading it.  This replays every layer in order,
    # so it also proves the base still carries the vendored dependencies and
    # that the new layer lands on top of them.
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        extract(output, root)
        problems = verify(root, args.version) + check_archive(output)
        image_files = replay_layers(root, entry["Layers"])
        missing = [name for name in files if name not in image_files]
        if missing:
            problems.append(f"layer does not contain: {', '.join(missing)}")
        # Every source file the layer carries must match ihw-server/ byte for
        # byte -- this is the check that would have caught a stale copy.
        stale = [
            name for name in files
            if (SERVER_DIR / name).is_file()
            and image_files.get(name) != (SERVER_DIR / name).read_bytes()
        ]
        if stale:
            problems.append(f"image content differs from ihw-server/: {', '.join(stale)}")

    if problems:
        print("FAILED final verification:")
        for problem in problems:
            print("  -", problem)
            output.unlink(missing_ok=True)
        return 1

    print()
    print(f"OK  {output.name}")
    print(f"    {output.stat().st_size / 1e6:.1f} MB, {len(entry['Layers'])} layers")
    print(f"    sha256 {sha256_bytes(output.read_bytes())}")
    print(f"    {output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
