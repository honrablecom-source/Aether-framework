import capstone
import pefile
import sys

path = sys.argv[1] if len(sys.argv) > 1 else "Module.dll"
limit = int(sys.argv[2]) if len(sys.argv) > 2 else 160

pe = pefile.PE(path, fast_load=True)
pe.parse_data_directories(directories=[
    pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"],
    pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT"],
])

image_base = pe.OPTIONAL_HEADER.ImageBase
entry_rva = int(sys.argv[3], 16) if len(sys.argv) > 3 else pe.OPTIONAL_HEADER.AddressOfEntryPoint
data = open(path, "rb").read()

iat = {}
for attr in ("DIRECTORY_ENTRY_IMPORT", "DIRECTORY_ENTRY_DELAY_IMPORT"):
    for entry in getattr(pe, attr, []) or []:
        dll = entry.dll.decode(errors="replace")
        for imp in entry.imports:
            if imp.name:
                iat[imp.address] = dll + "!" + imp.name.decode(errors="replace")


def rva_to_off(rva):
    return pe.get_offset_from_rva(rva)


def read_cstr(va):
    try:
        off = rva_to_off(va - image_base)
    except Exception:
        return None
    if off is None or off >= len(data):
        return None
    end = data.find(b"\0", off, off + 200)
    if end < 0:
        return None
    raw = data[off:end]
    if len(raw) < 4:
        return None
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError:
        return None
    if not all(32 <= ord(c) < 127 for c in text):
        return None
    return text


code = data[rva_to_off(entry_rva):rva_to_off(entry_rva) + limit * 8]
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
md.detail = True

print(f"entry rva=0x{entry_rva:X} va=0x{image_base + entry_rva:X}")
count = 0
for insn in md.disasm(code, image_base + entry_rva):
    note = ""
    for op in insn.operands:
        if op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP:
            target = insn.address + insn.size + op.mem.disp
            if target in iat:
                note = f"   ; {iat[target]}"
            else:
                s = read_cstr(target)
                if s:
                    note = f'   ; "{s}"'
    print(f"0x{insn.address:X}  {insn.mnemonic:<8}{insn.op_str}{note}")
    count += 1
    if insn.mnemonic == "ret" and count > 20:
        break
