"""Prepare the container's data mount and start the service as an unprivileged user."""

import os
from pathlib import Path
import stat
import sys
import tempfile

from server import DOCUMENTS

SERVICE_UID = 10001
SERVICE_GID = 10001
DATA_MOUNT = Path('/data')
DATA_FILES = (
    *(f'{database}{suffix}' for database in ('accounts.sqlite3', 'forum.sqlite3', 'board.sqlite3')
      for suffix in ('', '-journal', '-wal', '-shm')),
    *(f'{key}.gb2312' for key in DOCUMENTS),
)


def prepare_permissions(fd: int, metadata: os.stat_result, owner_mode: int, path: Path):
    changed = (metadata.st_uid, metadata.st_gid) != (SERVICE_UID, SERVICE_GID)
    if changed:
        os.fchown(fd, SERVICE_UID, SERVICE_GID)
    mode = stat.S_IMODE(metadata.st_mode) & 0o777
    if mode | owner_mode != stat.S_IMODE(metadata.st_mode):
        os.fchmod(fd, mode | owner_mode)
        changed = True
    if changed:
        print(f'iHW: prepared permissions for {path} (UID {SERVICE_UID}, GID {SERVICE_GID})',
              file=sys.stderr)


def prepare_data_mount():
    directory = os.open(DATA_MOUNT, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        for name in DATA_FILES:
            try:
                fd = os.open(name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK, dir_fd=directory)
            except FileNotFoundError:
                continue
            try:
                metadata = os.fstat(fd)
                if not stat.S_ISREG(metadata.st_mode) or metadata.st_nlink != 1:
                    raise OSError(f'{DATA_MOUNT / name} must be a regular file with one link')
                prepare_permissions(fd, metadata, 0o600, DATA_MOUNT / name)
            finally:
                os.close(fd)
        prepare_permissions(directory, os.fstat(directory), 0o700, DATA_MOUNT)
    finally:
        os.close(directory)


def main():
    data_dir = os.environ.get('IHW_DATA_DIR')
    try:
        if os.getuid() == 0:
            if data_dir == str(DATA_MOUNT):
                prepare_data_mount()
            os.setgroups([])
            os.setgid(SERVICE_GID)
            os.setuid(SERVICE_UID)
        if data_dir:
            with tempfile.TemporaryFile(dir=data_dir):
                pass
    except OSError as error:
        print(f'iHW: cannot prepare data directory {data_dir!r}: {error}. '
              f'Check that the mount is read/write and accessible to '
              f'UID {os.getuid() or SERVICE_UID}, GID {os.getgid() if os.getuid() else SERVICE_GID}.',
              file=sys.stderr)
        return 1

    os.execv(sys.executable, [sys.executable, str(Path(__file__).with_name('web_server.py')), *sys.argv[1:]])


if __name__ == '__main__':
    sys.exit(main())
