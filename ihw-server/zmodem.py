"""Bounded ZMODEM download sender for the original Yuxing receiver."""

from binascii import crc_hqx


ZPAD = b"*"
ZDLE = 0x18
XON = b"\x11"
END = b"~\x08"


ESCAPED_BYTES = frozenset((0x10, 0x11, 0x13, ZDLE, 0x90, 0x91, 0x93))


def escape(data):
    return b"".join(bytes((ZDLE, byte ^ 0x40)) if byte in ESCAPED_BYTES
                    else bytes((byte,)) for byte in data)


def with_crc(data):
    return data + crc_hqx(data, 0).to_bytes(2, "big")


def header(kind, position=0, *, binary=False):
    data = with_crc(bytes((kind,)) + position.to_bytes(4, "little"))
    prefix = ZPAD + bytes((ZDLE,))
    if binary:
        return prefix + b"A" + escape(data)
    return ZPAD + prefix + b"B" + data.hex().encode("ascii") + b"\r\n"


def subpacket(data, terminator):
    check = crc_hqx(data + bytes((terminator,)), 0).to_bytes(2, "big")
    return escape(data) + bytes((ZDLE, terminator)) + escape(check)


def disk_parts(image):
    """Encode contiguous ranges as Yuxing sector tables with shared data blocks."""
    if len(image) != 1474560:
        raise ValueError('Expected 1.44 MB disk')
    start = 0
    while start < 2880:
        table = bytearray(512)
        table[:12] = '裕兴磁盘映像'.encode('gb2312')
        data = bytearray()
        offsets = {}
        lba = start
        entries = []
        # Keep each run inside a 16 KiB bank. Reserve 8 KiB for the table.
        while lba < 2880 and len(entries) < 509:
            count = min(16, 2880 - lba)
            block = image[lba*512:(lba+count)*512]
            if block not in offsets:
                if len(data) + len(block) > 440 * 1024:
                    break
                offsets[block] = 8192 + len(data)
                data.extend(block)
            entries.append((count, lba, offsets[block]))
            lba += count
        table.extend(bytes(8192 - len(table)))
        for i, (count, sector, offset) in enumerate(entries):
            pos = 32 + i * 16
            table[pos:pos+6] = bytes([count]) + sector.to_bytes(2, 'little') + offset.to_bytes(3, 'little')
        yield start, lba, bytes(table + data)
        start = lba


class Download:
    """One file with bounded, acknowledged data subpackets. No remote filesystem paths."""

    def __init__(self, filename, content):
        self.filename = filename
        self.content = content
        self.sent = 0
        self.phase = "sync"
        self.finished = False
        self.buffer = bytearray()

    def eof_header(self):
        # The guest reads a fixed ten-byte binary EOF and uses its saved byte
        # count to write the disk. Use zero if the real position needs escaping.
        wire = header(11, len(self.content), binary=True)
        return wire if len(wire) == 10 else header(11, binary=True)

    def next_block(self):
        block = self.content[self.sent:self.sent+512]
        self.sent += len(block)
        if self.sent < len(self.content):
            self.phase = 'block_ack'
            return subpacket(block, 0x6a)
        self.phase = 'complete'
        return subpacket(block, 0x68) + self.eof_header()

    def receive(self, byte):
        if len(byte) != 1:
            raise ValueError("Expected one serial byte")
        if self.phase == "sync":
            if byte != b"Z":
                raise ValueError("Expected Yuxing transfer sync")
            self.phase = "start"
            return b"Z"
        if self.phase == "start":
            if byte != b"\r":
                raise ValueError("Expected Yuxing transfer sync terminator")
            if self.content is None:
                self.finished = True
                return b"rz\r" + header(7) + XON + END
            self.phase = "receiver"
            return b"rz\r" + header(0) + XON

        self.buffer.extend(byte)
        short = self.phase in ('finish', 'block_ack')
        frame_size = 20 if short else 21
        if len(self.buffer) < frame_size:
            return b""
        wire = bytes(self.buffer)
        self.buffer.clear()
        tail = b"\r\n" if short else b"\r\n" + XON
        if not wire.startswith(b"**\x18B") or not wire.endswith(tail):
            raise ValueError("Invalid ZMODEM header")
        raw = bytes.fromhex(wire[4:18].decode("ascii"))
        if len(raw) != 7 or with_crc(raw[:5]) != raw:
            raise ValueError("Invalid ZMODEM checksum")
        kind = raw[0]
        position = int.from_bytes(raw[1:5], "little")
        if self.phase == "receiver" and kind == 1:
            self.phase = "position"
            # This receiver can misalign the following header after an escaped
            # ZFILE metadata checksum. Pick an optional serial field that avoids it.
            for serial in range(256):
                info = self.filename + b"\0" + f"{len(self.content)} 0 0 {serial:x} 1 0\0".encode("ascii")
                if not any(byte in ESCAPED_BYTES for byte in with_crc(info + b"k")[-2:]):
                    return header(4, binary=True) + subpacket(info, 0x6B) + XON
            raise ValueError("Could not construct compatible file metadata")
        if self.phase == "position" and kind == 9 and position == 0:
            return header(10, binary=True) + self.next_block()
        if self.phase == 'block_ack' and kind == 3 and position == self.sent:
            return self.next_block()
        if self.phase == 'complete' and kind == 1:
            self.phase = 'finish'
            return header(8) + b'OO'
        if self.phase == 'finish' and kind == 8:
            self.finished = True
            self.phase = 'finished'
            return b''
        raise ValueError(f'Unexpected ZMODEM state {self.phase}, kind {kind}, offset {position}')


class Upload:
    """Receive the original sender's bounded one-file, one-block transfer."""

    def __init__(self, max_bytes):
        self.limit = max_bytes
        self.phase = "sync"
        self.buffer = bytearray()
        self.finished = False
        self.filename = ""
        self.content = b""
        self.size = 0

    def binary_header(self, kind):
        raw = bytes(self.buffer[:10])
        if len(raw) < 10:
            return None
        if raw[:4] != b"*\x18A" + bytes((kind,)) or with_crc(raw[3:8]) != raw[3:]:
            raise ValueError("Invalid upload binary header")
        del self.buffer[:10]
        return int.from_bytes(raw[4:8], "little")

    def payload(self, terminator):
        data = bytearray()
        check = bytearray()
        ended = False
        offset = 0
        while offset < len(self.buffer):
            byte = self.buffer[offset]
            offset += 1
            if byte == ZDLE:
                if offset == len(self.buffer):
                    return None
                code = self.buffer[offset]
                offset += 1
                if not ended and code == terminator:
                    ended = True
                    continue
                byte = 0x7F if code == 0x6C else 0xFF if code == 0x6D else code ^ 0x40
            (check if ended else data).append(byte)
            if len(check) == 2:
                if check != with_crc(data + bytes((terminator,)))[-2:]:
                    raise ValueError("Invalid upload subpacket checksum")
                del self.buffer[:offset]
                return bytes(data)
        return None

    def receive(self, byte):
        if len(byte) != 1:
            raise ValueError("Expected one serial byte")
        if self.phase == "sync" and byte == b"Z":
            self.phase = "start"
            return b"Z"
        if self.phase == "start" and byte == b"\r":
            self.phase = "file_header"
            return header(1) + XON
        self.buffer.extend(byte)
        if len(self.buffer) > 2 * self.limit + 512:
            raise ValueError("Upload exceeds buffer limit")
        if self.phase == "file_header" and self.binary_header(4) is not None:
            self.phase = "metadata"
        elif self.phase == "metadata":
            meta = self.payload(0x6B)
            if meta is not None:
                filename, _, fields = meta.partition(b"\0")
                self.filename = filename.decode("ascii").upper()
                length = fields.split(b" ", 1)[0]
                if not length.isdigit() or not 1 <= len(length) <= 4 or not 1 <= int(length) <= self.limit:
                    raise ValueError("Upload exceeds allowed size")
                self.size = int(length)
                self.phase = "metadata_xon"
        elif self.phase == "metadata_xon":
            if self.buffer != XON:
                raise ValueError("Expected metadata XON")
            self.buffer.clear()
            self.phase = "data_header"
            return header(9) + XON
        elif self.phase == "data_header":
            position = self.binary_header(10)
            if position is not None:
                if position != 0:
                    raise ValueError("Unexpected upload offset")
                self.phase = "data"
        elif self.phase == "data":
            data = self.payload(0x68)
            if data is not None:
                if len(data) != self.size:
                    raise ValueError("Upload size does not match metadata")
                self.content = data
                self.phase = "eof_start"
        elif self.phase == "eof_start":
            if self.buffer != ZPAD:
                raise ValueError("Expected EOF header")
            self.phase = "eof"
            return header(3, self.size) + XON
        elif self.phase == "eof" and len(self.buffer) == 13:
            if self.buffer[10:] != b"\r\n" + XON or self.binary_header(11) != self.size:
                raise ValueError("Invalid upload EOF")
            self.buffer.clear()
            self.phase = "finish"
            return header(1) + XON
        elif self.phase == "finish" and len(self.buffer) == 21:
            if bytes(self.buffer).lower() != (header(8) + XON).lower():
                raise ValueError("Invalid upload ZFIN")
            self.buffer.clear()
            self.phase = "final"
            return header(8)
        elif self.phase == "final" and len(self.buffer) == 2:
            if self.buffer != b"OO":
                raise ValueError("Invalid upload finish")
            self.finished = True
            return END
        return b""
