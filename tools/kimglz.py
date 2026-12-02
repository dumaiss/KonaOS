#!/usr/bin/env python3
"""KIMG LZ: a KIMG payload in independent 4 KiB blocks (libgfx
gfx_upload_lz decodes one block into a buffer and streams it).

File: a header of (n + 1) little-endian u16 offsets from the file start,
offset[i] the start of block i and offset[n] the file's length, so
offset[0] / 2 - 1 is the block count; then the blocks.  Block i decodes
to the payload's bytes [4096 i, 4096 (i + 1)) (the last block is the
rest).

Block: byte-aligned LZ, tokens until the end marker.  A token byte has
the literal count in bits 7-4 and the match length minus 4 in bits 3-0;
a nibble of 15 continues with bytes added to it, each 255 continuing.
Then the literal bytes, then a 16-bit little-endian offset: 0 ends the
block, else the match copies (length) bytes from (offset) bytes back in
the block's own output (a match may overlap its destination) and its
length continuation bytes follow the offset.

Usage:
    kimglz.py encode IMAGE.img OUTPUT.lz
    kimglz.py decode INPUT.lz PAYLOAD.bin
"""

import argparse
import struct
import sys

BLOCK = 4096
MIN_MATCH = 4
USE_MATCH = 5   # a shorter match saves a byte at most and costs a token's decode
KIMG_HEADER = 16


def _count(out, value):
    while value >= 255:
        out.append(255)
        value -= 255
    out.append(value)


def _token(out, literals, length, offset):
    lit = len(literals)
    match = length - MIN_MATCH if offset else 0
    out.append((min(lit, 15) << 4) | min(match, 15))
    if lit >= 15:
        _count(out, lit - 15)
    out += literals
    out += struct.pack("<H", offset)
    if offset and match >= 15:
        _count(out, match - 15)


def _longest(data, pos, chains, limit=64):
    """The longest earlier match at pos (length, offset), searching the
    `limit` most recent positions with the same 4 bytes."""
    best, offset = 0, 0
    end = len(data)
    for start in reversed(chains.get(data[pos:pos + MIN_MATCH], ())[-limit:]):
        n = MIN_MATCH
        while pos + n < end and data[start + n] == data[pos + n]:
            n += 1
        if n > best:
            best, offset = n, pos - start
            if pos + n == end:
                break
    return best, offset


def encode_block(data):
    """One block: greedy matching with a one-byte lazy look-ahead."""
    out = bytearray()
    chains = {}
    literals = bytearray()
    pos = 0

    def insert(p):
        if p + MIN_MATCH <= len(data):
            chains.setdefault(data[p:p + MIN_MATCH], []).append(p)

    while pos < len(data):
        length, offset = _longest(data, pos, chains)
        if length >= MIN_MATCH and pos + 1 < len(data):
            insert(pos)
            later, later_offset = _longest(data, pos + 1, chains)
            if later > length + 1 and later >= USE_MATCH:
                literals.append(data[pos])
                pos += 1
                length, offset = later, later_offset
            else:
                chains[data[pos:pos + MIN_MATCH]].pop()
        if length >= USE_MATCH:
            _token(out, literals, length, offset)
            literals = bytearray()
            for p in range(pos, pos + length):
                insert(p)
            pos += length
        else:
            insert(pos)
            literals.append(data[pos])
            pos += 1
    _token(out, literals, 0, 0)
    return bytes(out)


def decode_block(block):
    out = bytearray()
    pos = 0
    while True:
        token = block[pos]
        pos += 1
        lit = token >> 4
        if lit == 15:
            while True:
                lit += block[pos]
                pos += 1
                if block[pos - 1] != 255:
                    break
        out += block[pos:pos + lit]
        pos += lit
        offset = block[pos] | (block[pos + 1] << 8)
        pos += 2
        if not offset:
            if pos != len(block):
                raise ValueError("LZ block: bytes after the end marker")
            return bytes(out)
        length = (token & 15) + MIN_MATCH
        if token & 15 == 15:
            while True:
                length += block[pos]
                pos += 1
                if block[pos - 1] != 255:
                    break
        if offset > len(out):
            raise ValueError("LZ block: offset before the block")
        for _ in range(length):
            out.append(out[-offset])


def encode(payload):
    blocks = [encode_block(payload[i:i + BLOCK])
              for i in range(0, len(payload), BLOCK)]
    if not blocks or len(blocks) > 255:
        raise ValueError("LZ payload: 1 to 255 blocks")
    at = 2 * (len(blocks) + 1)
    offsets = []
    for block in blocks:
        offsets.append(at)
        at += len(block)
    offsets.append(at)
    if at > 0xFFFF:
        raise ValueError("LZ file over 64 KiB")
    return struct.pack("<%dH" % len(offsets), *offsets) + b"".join(blocks)


def blocks(data):
    """The file's blocks as byte strings."""
    first = struct.unpack_from("<H", data)[0]
    n = first // 2 - 1
    offsets = struct.unpack_from("<%dH" % (n + 1), data)
    if first % 2 or n < 1 or offsets[-1] != len(data) or \
            list(offsets) != sorted(offsets):
        raise ValueError("LZ file: bad block offsets")
    return [data[offsets[i]:offsets[i + 1]] for i in range(n)]


def decode(data):
    return b"".join(decode_block(b) for b in blocks(data))


def kimg_payload(image):
    """The payload of a KIMG file (after its header and palette)."""
    if image[:4] != b"KIMG":
        raise ValueError("not a KIMG file")
    palette = image[7]
    return image[KIMG_HEADER + 3 * palette:]


def main(argv):
    parser = argparse.ArgumentParser(prog="kimglz.py", description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("encode", "decode"):
        p = sub.add_parser(name)
        p.add_argument("source")
        p.add_argument("output")
    args = parser.parse_args(argv)
    with open(args.source, "rb") as handle:
        data = handle.read()
    if args.command == "encode":
        payload = kimg_payload(data)
        result = encode(payload)
        if decode(result) != payload:
            raise SystemExit("kimglz: round trip differs")
    else:
        result = decode(data)
    with open(args.output, "wb") as handle:
        handle.write(result)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
