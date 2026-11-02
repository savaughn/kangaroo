"""Model of the Saturn backup-memory layout, used to check the MCU's walker.

One independent implementation of what firmware/fpga/SAVES.md describes, so the
MCU code is compared with a second reading of the layout, not with itself.
Block size B is 0x200 on the emulated cartridge and 0x40 on the console's
internal memory. All multi-byte values are big endian.

  block 0   'BackUpRam Format' repeated across the block
  block 1   zero (reserved)
  save      first block: u32 0x80000000, name (11) at 4, language at 0x0f,
            comment (10) at 0x10, date u32 at 0x1a, data size u32 at 0x1e,
            then the stream. Every other block of the save: a 4-byte header,
            then the stream. The stream runs through the blocks in chain
            order; first block from 0x22, the rest from 4. The stream is
            u16 block numbers (all blocks of the save except the first), a
            u16 zero, then the data.
  free      a block no save refers to
"""
import struct

SIG = b"BackUpRam Format"
FLAG = 0x80000000


def new_card(B, nblocks):
    c = bytearray(B * nblocks)
    c[:B] = (SIG * (B // 16))
    return c


def capacity(B, n):
    return (B - 0x22) + (n - 1) * (B - 4)


def blocks_needed(B, dsize):
    n = 1
    while capacity(B, n) < 2 * n + dsize:
        n += 1
    return n


def stream_pos(B, chain, p):
    """(block, offset) of stream byte p in a save whose blocks are chain."""
    first = B - 0x22
    if p < first:
        return chain[0], 0x22 + p
    p -= first
    return chain[1 + p // (B - 4)], 4 + p % (B - 4)


def put_save(card, B, name, comment, lang, date, data, blocks=None, free_from=2):
    """Writes a save into the first free blocks (or blocks). Returns the chain."""
    n = blocks_needed(B, len(data))
    nb = len(card) // B
    if blocks is None:
        used = used_blocks(card, B)
        blocks = [b for b in range(free_from, nb) if b not in used][:n]
    chain = list(blocks)
    assert len(chain) == n
    stream = b"".join(struct.pack(">H", b) for b in chain[1:]) + b"\0\0" + bytes(data)
    assert len(stream) <= capacity(B, n)
    h = bytearray(0x22)
    struct.pack_into(">I", h, 0, FLAG)
    h[4:15] = name.encode().ljust(11, b"\0")[:11]
    h[0x0f] = lang
    h[0x10:0x1a] = comment.encode().ljust(10, b"\0")[:10]
    struct.pack_into(">II", h, 0x1a, date, len(data))
    card[chain[0] * B:chain[0] * B + 0x22] = h
    for p, byte in enumerate(stream):
        b, o = stream_pos(B, chain, p)
        card[b * B + o] = byte
    return chain


def walk(card, B):
    """Every save the layout shows: dict first_block -> (name, comment, lang, date, data, chain).
    A save that doesn't parse (bad chain, overlap) is left out."""
    nb = len(card) // B
    out, used = {}, set()
    for b in range(2, nb):
        if struct.unpack_from(">I", card, b * B)[0] != FLAG:
            continue
        chain = [b]
        ok = True
        dsize = struct.unpack_from(">I", card, b * B + 0x1e)[0]
        while True:
            p = 2 * (len(chain) - 1)
            if p >= 2 * nb:
                ok = False
                break
            blk, off = stream_pos(B, chain, p)
            v = card[blk * B + off] << 8 | card[blk * B + off + 1]
            if v == 0:
                break
            if v < 2 or v >= nb or v in chain:
                ok = False
                break
            chain.append(v)
        if not ok or capacity(B, len(chain)) < 2 * len(chain) + dsize:
            continue
        if any(x in used for x in chain):
            continue
        used.update(chain)
        base = 2 * len(chain)
        data = bytes(card[stream_pos(B, chain, base + i)[0] * B + stream_pos(B, chain, base + i)[1]]
                     for i in range(dsize))
        name = bytes(card[b * B + 4:b * B + 15]).split(b"\0")[0].decode("latin-1")
        comment = bytes(card[b * B + 0x10:b * B + 0x1a]).split(b"\0")[0].decode("latin-1")
        out[b] = (name, comment, card[b * B + 0x0f], struct.unpack_from(">I", card, b * B + 0x1a)[0], data, chain)
    return out


def used_blocks(card, B):
    u = {0, 1}
    for s in walk(card, B).values():
        u.update(s[5])
    return u


def bup(name, comment, lang, date, data):
    """A .BUP file: 64-byte header, then the data."""
    h = bytearray(64)
    h[0:4] = b"Vmem"
    h[0x10:0x10 + len(name)] = name.encode()
    h[0x1c:0x1c + len(comment)] = comment.encode()
    h[0x27] = lang
    struct.pack_into(">II", h, 0x28, date, len(data))
    struct.pack_into(">I", h, 0x34, date)
    return bytes(h) + bytes(data)
