import capstone
import pefile
import sys

path = r"Module.dll"
lo = int(sys.argv[1], 16)
hi = int(sys.argv[2], 16)

pe = pefile.PE(path, fast_load=True)
image_base = pe.OPTIONAL_HEADER.ImageBase
data = open(path, "rb").read()

text = next(s for s in pe.sections if s.Name.rstrip(b"\0") == b".text")
code = data[text.PointerToRawData:text.PointerToRawData + text.SizeOfRawData]
base = image_base + text.VirtualAddress

md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
md.detail = True

hits = []
for insn in md.disasm(code, base):
    for op in insn.operands:
        if op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP:
            target = insn.address + insn.size + op.mem.disp
            if lo <= target <= hi:
                hits.append((insn.address, target, insn.mnemonic, insn.op_str))

print(f"hits in 0x{lo:X}-0x{hi:X}: {len(hits)}")
for addr, target, mn, opstr in hits[:60]:
    print(f"  ref 0x{addr:X} -> 0x{target:X}   {mn} {opstr}")
