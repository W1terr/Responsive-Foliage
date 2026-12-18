"""Writes a Skyrim SE (hk_2010.2.0-r1, 64 bit) animation packfile laid out like the game's own files:
hkRootLevelContainer -> hkaAnimationContainer (one hkaSplineCompressedAnimation + hkaAnimationBinding) and an empty
hkMemoryResourceContainer. Header, class names and types section are copied from a vanilla animation (template).

Tracks are stored as degree 1 B-splines through every frame (exact at the frames), positions as 16 bit ranges or
static floats, rotations as THREECOMP48. Scale is left at 1. One block (up to 256 frames)."""
import math
import struct

import numpy as np

QUANT = 1 | (2 << 2) | (1 << 6)  # positions 16 bit, rotations THREECOMP48, scale 16 bit
FRAC48 = 0.000043161
MASK48 = 0x7FFF


def align(buf: bytearray, n: int, fill=b"\0"):
    while len(buf) % n:
        buf += fill


def quat48(q):
    """xyzw unit quaternion -> 6 bytes (Havok THREECOMP48)"""
    q = np.asarray(q, float)
    q = q / np.linalg.norm(q)
    s = int(np.argmax(np.abs(q)))
    invert = 1 if q[s] < 0 else 0
    others = [q[i] for i in range(4) if i != s]
    ints = [min(max(int(round(v / FRAC48)) + (MASK48 >> 1), 0), MASK48 - 1) for v in others]
    x = ints[0] | ((s & 1) << 15)
    y = ints[1] | (((s >> 1) & 1) << 15)
    z = ints[2] | (invert << 15)
    return struct.pack("<3H", x, y, z)


def knots(frames):
    return bytes([0] + list(range(frames)) + [frames - 1])


def encode_block(tracks, frames):
    """tracks: list of (positions (F,3), quaternions xyzw (F,4)); returns the block bytes (masks + data)"""
    masks = bytearray()
    body = bytearray()
    mask_size = 4 * len(tracks)
    base = (mask_size + 3) // 4 * 4  # data starts after the masks, 4 aligned

    def pad(n):
        while (base + len(body)) % n:
            body.append(0)

    for positions, quats in tracks:
        positions = np.asarray(positions, float)
        quats = np.asarray(quats, float).copy()
        # positions
        varying = [np.ptp(positions[:, i]) > 1e-4 for i in range(3)]
        ptype = 0
        for i in range(3):
            ptype |= (0x10 << i) if varying[i] else (0x01 << i)
        if any(varying):
            body += struct.pack("<HB", frames - 1, 1) + knots(frames)
            pad(4)
            ranges = []
            for i in range(3):
                if varying[i]:
                    lo, hi = float(positions[:, i].min()), float(positions[:, i].max())
                    body += struct.pack("<2f", lo, hi)
                    ranges.append((i, lo, hi))
                else:
                    body += struct.pack("<f", float(positions[0, i]))
            pad(2)
            for k in range(frames):
                for i, lo, hi in ranges:
                    body += struct.pack("<H", int(round((positions[k, i] - lo) / (hi - lo) * 65535.0)))
        else:
            body += struct.pack("<3f", *(float(v) for v in positions[0]))
        pad(4)
        # rotations: neighbours on the same side of the sphere
        for k in range(1, frames):
            if np.dot(quats[k], quats[k - 1]) < 0.0:
                quats[k] = -quats[k]
        spread = max(1.0 - abs(float(np.dot(quats[k], quats[0]))) for k in range(frames))
        if spread > 1e-9:
            rtype = 0xF0
            body += struct.pack("<HB", frames - 1, 1) + knots(frames)
            pad(2)
            for k in range(frames):
                body += quat48(quats[k])
        else:
            rtype = 0x0F
            pad(2)
            body += quat48(quats[0])
        pad(4)
        masks += bytes([QUANT, ptype, rtype, 0])
    block = bytearray(masks)
    align(block, 4)
    block += body
    return bytes(block), mask_size


class Writer:
    """data section builder: objects, arrays and strings with local / global / virtual fixups"""

    def __init__(self):
        self.data = bytearray()
        self.local = []    # (src, dst)
        self.globl = []    # (src, dst)
        self.virtual = []  # (object offset, class name)

    def obj(self, size, cls):
        align(self.data, 16)
        at = len(self.data)
        self.data += b"\0" * size
        self.virtual.append((at, cls))
        return at

    def put(self, at, fmt, *values):
        struct.pack_into(fmt, self.data, at, *values)

    def string(self, src, text):
        """a char* member at src pointing to text placed here"""
        at = len(self.data)
        self.data += text.encode() + b"\0"
        align(self.data, 16)
        self.local.append((src, at))

    def array(self, src, payload, count):
        """an hkArray member at src: data placed here (16 aligned), size and capacity set"""
        self.put(src + 8, "<iI", count, 0x80000000 | count)
        if count == 0:
            return None
        align(self.data, 16)
        at = len(self.data)
        self.data += payload
        self.local.append((src, at))
        return at

    def empty_array(self, src):
        self.put(src + 8, "<iI", 0, 0x80000000)


def fixup_table(rows, fmt):
    out = bytearray()
    for r in rows:
        out += struct.pack(fmt, *r)
    align(out, 16, b"\xff")
    return bytes(out)


def write(path, template, duration, frames, tracks, annotations, skeleton_name="NPC Root [Root]"):
    """tracks: one (positions, quaternions) per skeleton bone in skeleton order; annotations: [(seconds, text)]"""
    tpl = open(template, "rb").read()
    head = bytearray(tpl[:0x40 + 3 * 0x30])
    classes_start = struct.unpack_from("<i", tpl, 0x40 + 0x14)[0]
    classes_len = struct.unpack_from("<i", tpl, 0x40 + 0x14 + 4 * 6)[0]
    classnames = tpl[classes_start:classes_start + classes_len]

    def class_offset(name):
        i = classnames.index(b"\t" + name.encode() + b"\0")
        return i + 1

    block, mask_size = encode_block(tracks, frames)
    block = bytearray(block)
    align(block, 16)
    frame_duration = duration / (frames - 1)
    block_duration = 255 * frame_duration

    w = Writer()
    # root level container: two named variants
    root = w.obj(0x10, "hkRootLevelContainer")
    variants = w.array(root, b"\0" * 0x30, 2)
    w.string(variants + 0x00, "Merged Animation Container")
    w.string(variants + 0x08, "hkaAnimationContainer")
    w.string(variants + 0x18, "Resource Data")
    w.string(variants + 0x20, "hkMemoryResourceContainer")
    # animation container: one animation, one binding
    container = w.obj(0x60, "hkaAnimationContainer")
    w.empty_array(container + 0x10)
    anim_list = w.array(container + 0x20, b"\0" * 8, 1)
    binding_list = w.array(container + 0x30, b"\0" * 8, 1)
    w.empty_array(container + 0x40)
    w.empty_array(container + 0x50)
    # the animation
    anim = w.obj(0xB0, "hkaSplineCompressedAnimation")
    w.put(anim + 0x10, "<ifii", 5, duration, len(tracks), 0)
    w.put(anim + 0x38, "<4i3f", frames, 1, 256, mask_size, block_duration, 1.0 / block_duration, frame_duration)
    tracks_at = w.array(anim + 0x28, b"\0" * (0x18 * len(tracks)), len(tracks))
    for i in range(len(tracks)):
        entry = tracks_at + 0x18 * i
        w.string(entry, "")
        notes = annotations if i == 0 else []
        if notes:
            notes_at = w.array(entry + 0x08, b"".join(struct.pack("<f4x8x", t) for t, _ in notes), len(notes))
            for k, (_, text) in enumerate(notes):
                w.string(notes_at + 0x10 * k + 8, text)
        else:
            w.empty_array(entry + 0x08)
    w.array(anim + 0x58, struct.pack("<I", 0), 1)            # blockOffsets
    w.array(anim + 0x68, struct.pack("<I", len(block)), 1)   # floatBlockOffsets
    w.empty_array(anim + 0x78)                               # transformOffsets
    w.empty_array(anim + 0x88)                               # floatOffsets
    w.array(anim + 0x98, bytes(block), len(block))           # data
    # binding: identity track -> bone mapping
    binding = w.obj(0x50, "hkaAnimationBinding")
    w.string(binding + 0x10, skeleton_name)
    w.empty_array(binding + 0x20)
    w.empty_array(binding + 0x30)
    # resource data (empty, as in the game's files)
    resources = w.obj(0x40, "hkMemoryResourceContainer")
    w.string(resources + 0x10, "")
    w.empty_array(resources + 0x20)
    w.empty_array(resources + 0x30)
    align(w.data, 16)

    w.globl = [(variants + 0x10, container), (variants + 0x28, resources), (anim_list, anim), (binding_list, binding), (binding + 0x18, anim)]

    local = fixup_table(sorted(w.local) + [], "<2i")
    # the game's files end the local fixups with at least one (-1, -1) pair
    if len(local) == 8 * len(w.local):
        local += b"\xff" * 16
    globl = fixup_table([(s, 2, d) for s, d in w.globl], "<3i")
    virt = fixup_table([(o, 0, class_offset(c)) for o, c in w.virtual], "<3i")

    data_start = struct.unpack_from("<i", tpl, 0x40 + 2 * 0x30 + 0x14)[0]
    local_at = len(w.data)
    global_at = local_at + len(local)
    virtual_at = global_at + len(globl)
    end = virtual_at + len(virt)
    struct.pack_into("<7i", head, 0x40 + 2 * 0x30 + 0x14, data_start, local_at, global_at, virtual_at, end, end, end)

    out = bytes(head) + tpl[len(head):data_start] + bytes(w.data) + local + globl + virt
    with open(path, "wb") as f:
        f.write(out)
    return len(out)
