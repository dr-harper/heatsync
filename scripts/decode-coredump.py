#!/usr/bin/env python3
"""
Register-level coredump decoder — complement to scripts/decode-coredump.sh.

The shell script uses esp-coredump (with the no-python gdb workaround) for
FreeRTOS task awareness — task names, TCB addresses, panic reason, register
state of the panicking CPU. It cannot show per-task PCs because the no-python
gdb can't run IDF's FreeRTOS task-awareness scripts; per-task entries come
out as "?? ()".

This script fills that gap by parsing the ELF coredump's NT_PRSTATUS notes
directly with pyelftools and resolving each task's current PC + first
return address via xtensa-esp32s3-elf-addr2line. Result: you can see which
task was in which IDF function at panic time, without needing a working gdb.

Task NAMES are not extracted here (the NT_PRPSINFO note is sparse in IDF's
coredump format) — cross-reference the task ordering against the shell
script's THREAD list to identify which decoded PC belongs to which task.

Usage:
    scripts/decode-coredump.py <coredump.elf> <firmware.elf>
"""
import struct
import subprocess
import sys

from elftools.elf.elffile import ELFFile

ADDR2LINE = (
    "/Users/michael/Library/Arduino15/packages/esp32/tools/"
    "esp-x32/2601/bin/xtensa-esp32s3-elf-addr2line"
)


def normalise_pc(addr: int) -> int:
    """xtensa uses bit 31 of return addresses as a CALL0/CALLX marker.
    Clear it to get the real instruction address."""
    return addr & 0x3FFFFFFF | 0x40000000 if (addr & 0x80000000) else addr


def resolve(elf_path: str, addr: int) -> str:
    addr = normalise_pc(addr)
    if not (0x40000000 <= addr <= 0x4FFFFFFF or 0x3F000000 <= addr <= 0x3FFFFFFF):
        return f"(non-code 0x{addr:08x})"
    out = subprocess.run(
        [ADDR2LINE, "-pfiaC", "-e", elf_path, f"0x{addr:08x}"],
        capture_output=True, text=True, check=False,
    ).stdout.strip()
    return out or f"(no debug info for 0x{addr:08x})"


def extract_task_name(desc: bytes) -> str:
    """Pull the task name from an NT_PRPSINFO note. ESP-IDF's PRPSINFO is
    sparsely populated — only pr_fname (~16 bytes) is set. Find the last
    long printable run as a heuristic."""
    runs = []
    cur = []
    for b in desc:
        if 32 <= b < 127:
            cur.append(b)
        else:
            if len(cur) >= 4:
                runs.append(bytes(cur).decode())
            cur = []
    if len(cur) >= 4:
        runs.append(bytes(cur).decode())
    return runs[-1] if runs else "(unknown)"


def parse_prstatus(desc: bytes) -> dict:
    """Extract PC + AR window from an xtensa NT_PRSTATUS note.
    IDF xtensa pr_reg layout (esp-coredump source — corefile/xtensa.py):
      bytes 0x00..0x47   generic prstatus (pid, signal, times…)
      bytes 0x48..       pr_reg: pc, ps, lbeg, lend, lcount, sar,
                                  windowbase, windowstart, reserved[56],
                                  threadptr, br, scompare1, acclo, acchi,
                                  m0..m3, f64r_lo, f64r_hi, f64s, fcr, fsr,
                                  a[64]   ← AR registers at the END
    """
    if len(desc) < 0x48 + 4:
        return {}
    pc = struct.unpack_from("<I", desc, 0x48)[0]
    ps = struct.unpack_from("<I", desc, 0x4C)[0]
    # AR0..AR15 live at the very end of pr_reg.
    # Offset = 0x48 + (8 + 56 + 13) regs * 4 = 0x48 + 77*4 = 0x17C
    # (8 specials, 56 reserved, 13 ext specials, then a[0..63])
    ar0 = ar1 = 0
    if len(desc) >= 0x17C + 8:
        ar0 = struct.unpack_from("<I", desc, 0x17C)[0]
        ar1 = struct.unpack_from("<I", desc, 0x17C + 4)[0]
    return {"pc": pc, "ps": ps, "ar0_ret": ar0, "ar1_sp": ar1}


def decode_coredump(core_path: str, fw_elf: str) -> None:
    with open(core_path, "rb") as f:
        elf = ELFFile(f)
        tasks = []
        last_name = None
        for seg in elf.iter_segments():
            if seg["p_type"] != "PT_NOTE":
                continue
            for note in seg.iter_notes():
                nt = note["n_type"]
                desc = bytes(note["n_desc"])
                if nt == "NT_PRPSINFO":
                    last_name = extract_task_name(desc)
                elif nt == "NT_PRSTATUS":
                    info = parse_prstatus(desc)
                    info["name"] = last_name or "(unknown)"
                    last_name = None
                    tasks.append(info)
        print_tasks(tasks, fw_elf)


def print_tasks(tasks: list, fw_elf: str) -> None:
    print(f"\n=== {len(tasks)} tasks in core ===\n")
    for idx, t in enumerate(tasks):
        name = t.get("name", "?")
        pc = t.get("pc", 0)
        a0 = t.get("ar0_ret", 0)
        sp = t.get("ar1_sp", 0)
        ps = t.get("ps", 0)
        print(f"[{idx:2d}] task={name!r:<22}  "
              f"PC=0x{pc:08x}  retAddr=0x{a0:08x}  sp=0x{sp:08x}  ps=0x{ps:08x}")
        if pc:
            print(f"     PC      → {resolve(fw_elf, pc)}")
        if a0 and normalise_pc(a0) != normalise_pc(pc):
            print(f"     retAddr → {resolve(fw_elf, a0)}")
        print()


if __name__ == "__main__":
    if len(sys.argv) != 3:
        print(f"Usage: {sys.argv[0]} <coredump.elf> <firmware.elf>",
              file=sys.stderr)
        sys.exit(2)
    decode_coredump(sys.argv[1], sys.argv[2])
