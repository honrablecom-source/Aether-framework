import pefile
import struct

path = r"Module.dll"
pe = pefile.PE(path)
image_base = pe.OPTIONAL_HEADER.ImageBase
data = open(path, "rb").read()


def find_va(va):
    needle = struct.pack("<Q", va)
    out = []
    start = 0
    while True:
        idx = data.find(needle, start)
        if idx < 0:
            break
        out.append(idx)
        start = idx + 1
    return out


for rva in (0x458028, 0x458030, 0x458075, 0x45807F):
    va = image_base + rva
    offs = find_va(va)
    print(f"rva 0x{rva:X} va 0x{va:X} ptr-refs: {len(offs)}")
    for off in offs[:8]:
        try:
            print(f"   at file off 0x{off:X} rva 0x{pe.get_rva_from_offset(off):X} section {pe.get_section_by_offset(off).Name}")
        except Exception as exc:
            print(f"   at file off 0x{off:X} ({exc})")
