#!/usr/bin/env python3
"""Reads a PS Vita crash dump (ux0:data/psp2core-*.psp2dmp) and prints, for every thread, where
it was, plus the code addresses found on the crashed thread's stack.

    python3 parse_core.py psp2core-....psp2dmp [eboot module name]

Addresses inside the app are printed as offsets into its first segment; feed them to

    arm-vita-eabi-addr2line -f -e <build dir>/vita_steamlink <0x81000000 + offset>

The record layouts follow xyzz/vita-parse-core. Standard library only.
"""
import gzip
import struct
import sys

STOP_REASONS = {0: "none", 0x30002: "undefined instruction", 0x30003: "prefetch abort",
                0x30004: "data abort", 0x60080: "division by zero"}


def u16(data, off):
    return struct.unpack_from("<H", data, off)[0]


def u32(data, off):
    return struct.unpack_from("<I", data, off)[0]


def c_str(data, off):
    end = data.index(b"\0", off)
    return data[off:end].decode("latin-1")


def main():
    raw = open(sys.argv[1], "rb").read()
    core = gzip.decompress(raw) if raw[:2] == b"\x1f\x8b" else raw
    assert core[:4] == b"\x7fELF"
    phoff, phentsize, phnum = u32(core, 0x1c), u16(core, 0x2a), u16(core, 0x2c)

    notes, loads = {}, []
    for i in range(phnum):
        p_type, p_offset, p_vaddr, _, p_filesz = struct.unpack_from("<IIIII", core, phoff + i * phentsize)
        if p_type == 4:  # PT_NOTE
            pos, end = p_offset, p_offset + p_filesz
            while pos + 12 <= min(end, len(core)):
                namesz, descsz, _ = struct.unpack_from("<III", core, pos)
                if namesz > 64 or pos + 12 + namesz + descsz > len(core):
                    # Not another note (the dump writer leaves no terminator)
                    break
                pos += 12
                name = core[pos:pos + namesz].rstrip(b"\0").decode("latin-1")
                pos += (namesz + 3) & ~3
                notes[name] = core[pos:pos + descsz]
                pos += (descsz + 3) & ~3
        elif p_type == 1:  # PT_LOAD
            loads.append((p_vaddr, core[p_offset:p_offset + p_filesz]))

    modules = []
    print("notes: " + ", ".join("%s (%d bytes)" % (k, len(v)) for k, v in notes.items()))
    data = notes["MODULE_INFO"]
    off = 8
    for _ in range(u32(data, 4)):
        name, segs = c_str(data, off + 0x24), u32(data, off + 0x4c)
        off += 0x50
        segments = []
        for s in range(segs):
            segments.append((u32(data, off + 8), u32(data, off + 12)))
            off += 0x14
        off += 0x10
        modules.append((name, segments))

    def locate(addr):
        for name, segments in modules:
            for index, (start, size) in enumerate(segments):
                if start <= addr < start + size:
                    return "%s@%d+0x%x" % (name, index + 1, addr - start)
        return None

    def read(addr, size):
        for vaddr, blob in loads:
            if vaddr <= addr and addr + size <= vaddr + len(blob):
                return blob[addr - vaddr:addr - vaddr + size]
        return None

    regs = {}
    data = notes["THREAD_REG_INFO"]
    off = 8
    for _ in range(u32(data, 4)):
        size = u32(data, off)
        regs[u32(data, off + 4)] = [u32(data, off + 8 + 4 * r) for r in range(16)]
        off += size

    data = notes["THREAD_INFO"]
    off = 8
    for _ in range(u32(data, 4)):
        size = u32(data, off)
        uid, name = u32(data, off + 4), c_str(data, off + 8)
        stop, pc = u32(data, off + 0x74), u32(data, off + 0x9c)
        gpr = regs.get(uid, [0] * 16)
        crashed = stop != 0
        print("%s thread %-22s stop=0x%x (%s)" % ("***" if crashed else "   ", name, stop,
                                                 STOP_REASONS.get(stop, "?")))
        print("      PC 0x%08x %s" % (pc, locate(pc) or ""))
        print("      LR 0x%08x %s" % (gpr[14], locate(gpr[14]) or ""))
        if crashed:
            print("      " + " ".join("r%d=%08x" % (r, gpr[r]) for r in range(8)))
            print("      " + " ".join("r%d=%08x" % (r, gpr[r]) for r in range(8, 13)) + " sp=%08x" % gpr[13])
            stack = read(gpr[13], 4 * 160) or b""
            print("      code addresses on the stack:")
            for i in range(0, len(stack) - 3, 4):
                where = locate(u32(stack, i))
                if where and "@1+" in where:
                    print("        sp+0x%03x: 0x%08x %s" % (i, u32(stack, i), where))
        off += size


if __name__ == "__main__":
    main()
