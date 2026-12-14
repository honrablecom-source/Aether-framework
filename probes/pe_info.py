import struct
import sys

path = sys.argv[1] if len(sys.argv) > 1 else r"Module.dll"
data = open(path, "rb").read()

pe = struct.unpack_from("<I", data, 0x3C)[0]
assert data[pe:pe+4] == b"PE\0\0"
machine, nsec = struct.unpack_from("<HH", data, pe + 4)
opt = pe + 24
magic = struct.unpack_from("<H", data, opt)[0]
image_base = struct.unpack_from("<Q", data, opt + 24)[0]
size_image = struct.unpack_from("<I", data, opt + 56)[0]
num_dirs = struct.unpack_from("<I", data, opt + 108)[0]
dirs = opt + 112
sec_table = opt + struct.unpack_from("<H", data, pe + 20)[0]
sections = []
for i in range(nsec):
    off = sec_table + i * 40
    name = data[off:off+8].rstrip(b"\0").decode("latin1")
    vsize, vaddr, rawsize, rawptr = struct.unpack_from("<IIII", data, off + 8)
    sections.append((name, vaddr, vsize, rawptr, rawsize))
    print(f"section {name:10s} rva=0x{vaddr:08X} vsize=0x{vsize:X} raw=0x{rawptr:X} rawsize=0x{rawsize:X}")

def rva_to_off(rva):
    for name, vaddr, vsize, rawptr, rawsize in sections:
        if vaddr <= rva < vaddr + max(vsize, rawsize):
            return rva - vaddr + rawptr
    return rva

def dir(i):
    return struct.unpack_from("<II", data, dirs + i * 8)

print(f"image_base=0x{image_base:X} size_image=0x{size_image:X} dirs={num_dirs}")
tls_rva, tls_size = dir(9)
print(f"TLS dir rva=0x{tls_rva:X} size=0x{tls_size:X}")
if tls_rva:
    o = rva_to_off(tls_rva)
    start, end, index, callbacks, zero_fill, chars = struct.unpack_from("<QQQQII", data, o)
    print(f"  StartAddressOfRawData=0x{start:X} (rva 0x{start-image_base:X})")
    print(f"  EndAddressOfRawData  =0x{end:X} (rva 0x{end-image_base:X})")
    print(f"  AddressOfIndex       =0x{index:X} (rva 0x{index-image_base:X})")
    print(f"  AddressOfCallBacks   =0x{callbacks:X} (rva 0x{callbacks-image_base:X})")
    print(f"  SizeOfZeroFill       =0x{zero_fill:X} Characteristics=0x{chars:X}")
    if callbacks and image_base <= callbacks < image_base + size_image:
        co = rva_to_off(callbacks - image_base)
        i = 0
        while True:
            cb = struct.unpack_from("<Q", data, co + i * 8)[0]
            if cb == 0:
                break
            print(f"    callback[{i}] VA=0x{cb:X} rva=0x{cb-image_base:X}")
            i += 1

for idx, label in ((0, "EXPORT"), (1, "IMPORT"), (13, "DELAY")):
    rva, size = dir(idx)
    print(f"{label} dir rva=0x{rva:X} size=0x{size:X}")
