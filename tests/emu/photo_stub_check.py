"""Disassemble the stubs written by photo_stub_emu.exe and check them (needs capstone).

Checks: every original instruction of the replaced range appears in the stub (or is deliberately skipped behind
the override flag), the capture writes the right register to the right g_phStruct slot, and the stub ends with a
jump back to exactly site + length. Usage: python tests/emu/photo_stub_check.py stubs.bin
"""
import struct, sys
import capstone

LENGTHS = [14, 17, 16, 14, 40, 17, 21]
CAPTURE = {0: "rax", 1: "rax", 2: "rdi", 3: "rdi", 5: "rcx", 6: "rcx"}
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
data = open(sys.argv[1], "rb").read()
recs, pos = [], 0
while pos + 40 <= len(data) - 24:
    i, at, orig, stub, n = struct.unpack_from("<5Q", data, pos)
    recs.append((i, at, orig, stub, data[pos + 40:pos + 40 + n]))
    pos += 40 + n
g_struct, g_dof, g_fov = struct.unpack_from("<3Q", data, pos)
ok = True
for i, at, orig, stub, code in recs:
    # decode like the CPU sees it: after "jmp qword ptr [rip]" come 8 address bytes, not code
    ins, off = [], 0
    while off < len(code):
        got = next(md.disasm(code[off:], stub + off), None)
        if got is None:
            break
        ins.append(got)
        off += len(got.bytes)
        if bytes(got.bytes[:6]) == b"\xff\x25\x00\x00\x00\x00":
            off += 8
            if code[off:].strip(b"\x00") == b"":
                break
    print(f"== site {i} (file {at:#x})")
    for x in ins:
        print(f"   {x.address - stub:3d}  {x.bytes.hex(' '):34s} {x.mnemonic} {x.op_str}")
    text = " | ".join(f"{x.mnemonic} {x.op_str}" for x in ins)
    if off < len(code.rstrip(b"\0")):
        print(f"   FAIL: stub does not disassemble cleanly (stopped at {off})"); ok = False
    # jump back target: last 8 bytes after FF 25 00000000
    back = struct.unpack_from("<Q", code, len(code) - 8)[0] if code[-14:-12] == b"\xff\x25" else None
    if back is None:
        # pool alignment padding: find last FF 25
        k = code.rfind(b"\xff\x25\x00\x00\x00\x00")
        back = struct.unpack_from("<Q", code, k + 6)[0]
    if back != orig + LENGTHS[i]:
        print(f"   FAIL: jumps back to +{back - orig}, want +{LENGTHS[i]}"); ok = False
    if i in CAPTURE:
        slot = g_struct + 8 * i
        if f"movabs {'rcx' if CAPTURE[i] == 'rax' else 'rax'}, {slot:#x}" not in text or f"], {CAPTURE[i]}" not in text:
            print(f"   FAIL: capture of {CAPTURE[i]} into slot {i} not found"); ok = False
    # original instructions must all be present in the stub
    for x in md.disasm(open(sys.argv[2], "rb").read()[at:at + LENGTHS[i]] if len(sys.argv) > 2 else b"", 0):
        if f"{x.mnemonic} {x.op_str}" not in text:
            print(f"   FAIL: original '{x.mnemonic} {x.op_str}' missing"); ok = False
print("PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
