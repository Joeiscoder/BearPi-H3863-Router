"""Stand-alone test; no SDK build, network, serial, or external packages.

Use TEST_CC to select an RV32IM cross GCC; defaults to local HiSpark.
The tiny interpreter handles only instructions needed by this test ELF.
"""
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
SRC = HERE.parents[1] / "overlay/open_source/lwip/lwip_v2.1.3/src"
CC = os.getenv("TEST_CC", "riscv32-linux-musl-gcc")
MASK = 0xffffffff


def signed(v, width=32):
    return (v ^ (1 << (width-1))) - (1 << (width-1))


def run(elf):
    if elf[:6] != b"\x7fELF\x01\x01" or int.from_bytes(elf[18:20], "little") != 243:
        raise ValueError("expected little-endian ELF32 RISC-V")
    pc, ph = struct.unpack_from("<II", elf, 24)
    size, count = struct.unpack_from("<HH", elf, 42)
    mem = bytearray(2**20)
    for i in range(count):
        kind, off, addr, _, n, alloc = struct.unpack_from("<6I", elf, ph + i*size)
        if kind == 1:
            if addr + alloc > len(mem):
                raise ValueError("ELF segment outside simulated memory")
            mem[addr:addr+n] = elf[off:off+n]
    regs = [0]*32
    regs[2] = len(mem) - 16
    for step in range(40_000_000):
        if pc == 0:
            return signed(regs[10]), step
        word, = struct.unpack_from("<I", mem, pc)
        op, rd, f, hi = word & 127, (word >> 7) & 31, (word >> 12) & 7, word >> 25
        a, b = regs[(word >> 15) & 31], regs[(word >> 20) & 31]
        imm = signed(word >> 20, 12)
        nxt, val = pc+4, None
        if op == 0x37:
            val = word & ~4095
        elif op == 0x17:
            val = pc + (word & ~4095)
        elif op == 0x6f:
            j = ((word >> 31) << 20) | (word & 0xff000) | ((word >> 9) & 0x800) | ((word >> 20) & 0x7fe)
            val, nxt = nxt, pc + signed(j, 21)
        elif op == 0x67:
            val, nxt = nxt, (a+imm) & ~1
        elif op == 0x63:
            take = {0:a==b, 1:a!=b, 4:signed(a)<signed(b), 5:signed(a)>=signed(b), 6:a<b, 7:a>=b}
            if take[f]:
                j = ((hi & 64) << 6) | ((rd & 1) << 11) | ((hi & 63) << 5) | (rd & 30)
                nxt = pc + signed(j, 13)
        elif op == 0x03:
            val, = struct.unpack_from("<"+{0:"b",1:"h",2:"i",4:"B",5:"H"}[f], mem, (a+imm)&MASK)
        elif op == 0x23:
            addr = (a + signed((hi<<5) | rd, 12)) & MASK
            struct.pack_into("<"+("B","H","I")[f], mem, addr, b & ((1 << (8 << f))-1))
        elif op == 0x33 and hi == 1:
            if f == 0: val = a*b
            elif f == 1: val = (signed(a)*signed(b)) >> 32
            elif f == 3: val = (a*b) >> 32
            elif f == 5: val = a//b
            elif f == 7: val = a%b
        elif op in (0x13, 0x33):
            if op == 0x13:
                b = imm & MASK
            if f == 0: val = a-b if op==0x33 and hi==32 else a+b
            elif f == 1: val = a << (b&31)
            elif f == 2: val = signed(a)<signed(b)
            elif f == 3: val = a<b
            elif f == 4: val = a^b
            elif f == 5: val = (signed(a) if hi==32 else a) >> (b&31)
            elif f == 6: val = a|b
            elif f == 7: val = a&b
        if val is None:
            if op not in (0x23,0x63):
                raise RuntimeError(f"unhandled instruction 0x{word:08x} at 0x{pc:x}")
        elif rd:
            regs[rd] = int(val) & MASK
        pc = nxt & MASK
    raise TimeoutError("instruction limit")


def main():
    source = (HERE/"test_traffic.c").read_text(encoding="utf8")
    for tag, path in [("STATUS","include/lwip/bearpi_status.h"),("NAPT","core/ipv4/bearpi_napt.inc")]:
        data = (SRC/path).read_bytes()
        print(path, "sha256", hashlib.sha256(data).hexdigest(), flush=True)
        data = re.sub(r'^#include "lwip/.*$', "", data.decode(), flags=re.M)
        source = source.replace(f"/* INSERT_{tag} */", data)
    with tempfile.TemporaryDirectory(dir=HERE) as tmp:
        env = dict(os.environ, TMP=tmp, TEMP=tmp, TMPDIR=tmp)
        args = [CC, "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror", "-march=rv32im", "-mabi=ilp32",
                "-nostdlib", "-static", "-fno-pic", "-fno-stack-protector", "-ffreestanding",
                "-msmall-data-limit=0", "-Wl,-Ttext=0x1000,-e,unit_tests,--build-id=none,--no-relax",
                "-x", "c", "-", "-o", "test.elf"]
        print(subprocess.list2cmdline(args), flush=True)
        subprocess.run(args, cwd=tmp, input=source.encode(), env=env, check=True)
        passed, steps = run((Path(tmp)/"test.elf").read_bytes())
    suite = source.split('#line 1 "accounting_tests"')[1].splitlines()
    if passed < 0:
        raise SystemExit(f"FAIL line {-passed}: {suite[-passed]}")
    expected = sum(l.strip().startswith("CHECK(") for l in suite)
    if passed != expected or passed == 0:
        raise SystemExit(f"FAIL {passed} checks, expected {expected}")
    print(f"PASS {passed}/{expected} checks, {steps} RV32IM instructions")


if __name__ == "__main__":
    main()
