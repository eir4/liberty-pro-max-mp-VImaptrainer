#!/usr/bin/env python3
"""Jump tables of a 32-bit PE, as the lifter's jumptables.tsv.

A module lifted without symbols has no table list, so a switch (or the C
runtime's memcpy tail) ends in "indirect branch to unlifted address". This
finds every `jmp dword ptr [index*4 + table]`, reads the table, and writes
one row per jump: the jump's address, then its targets.

  pe_jumptables.py FILE.dll [--out jumptables.tsv]

The length of a table comes from the bounds check in front of the jump
(`cmp reg, N` then ja/jae); without one, the table runs while its entries
point into code.
"""
import argparse, struct, sys

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("file")
    ap.add_argument("--out")
    a = ap.parse_args()
    raw = open(a.file, "rb").read()
    if raw[:2] != b"MZ":
        sys.exit("not a PE file: " + a.file)
    pe_off = struct.unpack_from("<I", raw, 0x3C)[0]
    if raw[pe_off:pe_off + 4] != b"PE\0\0":
        sys.exit("not a PE file: " + a.file)
    nsec, = struct.unpack_from("<H", raw, pe_off + 6)
    opt_size, = struct.unpack_from("<H", raw, pe_off + 20)
    opt = pe_off + 24
    if struct.unpack_from("<H", raw, opt)[0] != 0x10B:
        sys.exit("only 32-bit PE files")
    base, = struct.unpack_from("<I", raw, opt + 28)
    size_of_image, = struct.unpack_from("<I", raw, opt + 56)
    # The image as mapped: each section at its virtual address.
    img = bytearray(size_of_image)
    code = []
    for k in range(nsec):
        o = opt + opt_size + 40 * k
        vsize, va, rsize, rptr = struct.unpack_from("<IIII", raw, o + 8)
        flags, = struct.unpack_from("<I", raw, o + 36)
        n = min(rsize, vsize) if vsize else rsize
        img[va:va + n] = raw[rptr:rptr + n]
        if flags & 0x20000000:
            code.append((va, va + max(vsize, rsize)))
    img = bytes(img)
    size = len(img)

    def is_code(va):
        r = va - base
        return any(lo <= r < hi for lo, hi in code)

    def dword(r):
        return struct.unpack_from("<I", img, r)[0] if 0 <= r + 4 <= size else None

    rows = {}
    for lo, hi in code:
        i = lo
        while i < min(hi, size - 7):
            # ff 24 <sib: scale 4, base none (disp32)> imm32
            if img[i] == 0xFF and img[i + 1] == 0x24 and (img[i + 2] & 0xC7) == 0x85 \
                    and (img[i + 2] >> 3 & 7) != 4:
                table = dword(i + 3)
                jmp_va = base + i
                if table is not None and base <= table < base + size:
                    n = None
                    # the bounds check just before: cmp reg, N ; ja/jae default
                    win = bytes(img[max(lo, i - 48):i])
                    for k in range(len(win) - 2, -1, -1):
                        if win[k] == 0x83 and 0xF8 <= win[k + 1] <= 0xFF and k + 2 < len(win):
                            n = win[k + 2] + 1
                            break
                        if win[k] == 0x81 and 0xF8 <= win[k + 1] <= 0xFF and k + 6 <= len(win):
                            n = struct.unpack_from("<I", win, k + 2)[0] + 1
                            break
                    if n is not None and not (0 < n <= 1024):
                        n = None
                    targets = []
                    r = table - base
                    limit = n if n else 256
                    while len(targets) < limit:
                        t = dword(r + 4 * len(targets))
                        if t is None or not is_code(t):
                            break
                        targets.append(t)
                    # One entry per distinct target: the lifter writes a case
                    # for each, and a repeated value is a compile error.
                    targets = list(dict.fromkeys(targets))
                    if targets:
                        rows[jmp_va] = targets
                i += 7
            else:
                i += 1
    out = open(a.out, "w") if a.out else sys.stdout
    out.write("jmp\ttargets\n")
    for va in sorted(rows):
        out.write("%08X\t%s\n" % (va, ",".join("%08X" % t for t in rows[va])))
    print("pe_jumptables: %d jump tables" % len(rows), file=sys.stderr)

main()
