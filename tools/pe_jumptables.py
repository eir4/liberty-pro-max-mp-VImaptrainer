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
import pefile

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("file")
    ap.add_argument("--out")
    a = ap.parse_args()
    pe = pefile.PE(a.file, fast_load=True)
    base = pe.OPTIONAL_HEADER.ImageBase
    img = pe.get_memory_mapped_image()
    size = len(img)
    code = [(s.VirtualAddress, s.VirtualAddress + max(s.Misc_VirtualSize, s.SizeOfRawData))
            for s in pe.sections if s.Characteristics & 0x20000000]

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
