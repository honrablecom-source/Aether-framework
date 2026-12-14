import pefile
import struct

path = r"Module.dll"
pe = pefile.PE(path)
data = open(path, "rb").read()


def find4(val):
    needle = struct.pack("<I", val)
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
    offs = find4(rva)
    print(f"rva 0x{rva:X} 4-byte refs: {len(offs)} -> {[hex(o) for o in offs[:10]]}")

# dump the whole neighbourhood as text to understand the blob
buf = data[4549500:4549900]
runs = []
cur = []
for b in buf:
    if 32 <= b < 127:
        cur.append(chr(b))
    else:
        if len(cur) >= 3:
            runs.append("".join(cur))
        cur = []
if len(cur) >= 3:
    runs.append("".join(cur))
print("=== blob text ===")
for r in runs:
    print("   ", r)
