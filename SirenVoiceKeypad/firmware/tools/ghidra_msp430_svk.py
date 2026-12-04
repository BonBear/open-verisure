# Ghidra script: lay out an msp430_sbw_dump.py dump of the GW-SVK MSP430FR2675 for analysis.
# @category OpenVerisure
#
# 1. Import main_08000.bin as "Raw Binary", language TI_MSP430X:LE:32:default, base 0x8000
#    (Options -> Block Name "main"). Do not auto-analyze yet.
# 2. Run this script and pick the dump directory (the one holding manifest.json): it adds the
#    other dumped regions as initialized blocks, RAM and peripherals as uninitialized volatile
#    blocks, labels the JTAG signatures and the reset vector, and disassembles from reset.
# 3. Auto-analyze. Next steps (worksheet section 7): find the CapTIvate calls into rom_lib
#    (0xC0000..0xC3FFF), the eUSCI_B I2C slave handler (address 0x0A) and the opcode table.
#
# Jython 2.7 and PyGhidra compatible: no f-strings. Never commit dumps or Ghidra projects.
# ruff: noqa: UP031
import json
import os

from java.io import ByteArrayInputStream

UNINIT = [("periph", 0x00020, 0x0FE0), ("ram", 0x02000, 0x1800)]   # SLASEO5D table 9-31


def add_initialized(mem, name, start, path):
    with open(path, "rb") as f:
        data = f.read()
    addr = toAddr(start)  # noqa: F821 (GhidraScript builtin)
    if mem.getBlock(addr) is not None:
        print("skip %s: 0x%05X already mapped" % (name, start))
        return
    blk = mem.createInitializedBlock(name, addr, ByteArrayInputStream(data), len(data), monitor, False)  # noqa: F821
    blk.setWrite(False)
    print("added %s 0x%05X len %d" % (name, start, len(data)))


def run():
    d = askDirectory("Dump directory (manifest.json)", "Use").getAbsolutePath()  # noqa: F821
    with open(os.path.join(d, "manifest.json")) as f:
        man = json.load(f)
    mem = currentProgram.getMemory()  # noqa: F821
    for name, e in sorted(man["regions"].items()):
        if name == "main" or not e.get("match") or "file" not in e:
            continue
        add_initialized(mem, name, int(e["start"], 16), os.path.join(d, e["file"]))
    for name, start, size in UNINIT:
        if mem.getBlock(toAddr(start)) is None:  # noqa: F821
            blk = mem.createUninitializedBlock(name, toAddr(start), size, False)  # noqa: F821
            blk.setVolatile(name == "periph")
    createLabel(toAddr(0xFF80), "JTAG_SIGNATURE1", True)  # noqa: F821
    createLabel(toAddr(0xFF82), "JTAG_SIGNATURE2", True)  # noqa: F821
    createLabel(toAddr(0xFFFE), "RESET_VECTOR", True)  # noqa: F821
    reset = getShort(toAddr(0xFFFE)) & 0xFFFF  # noqa: F821
    entry = toAddr(reset)  # noqa: F821
    createLabel(entry, "reset_entry", True)  # noqa: F821
    disassemble(entry)  # noqa: F821
    createFunction(entry, "reset_entry")  # noqa: F821
    print("reset entry 0x%04X" % reset)


run()
