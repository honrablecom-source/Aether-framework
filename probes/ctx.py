import pefile

path = r"Module.dll"
data = open(path, "rb").read()
pe = pefile.PE(path)
image_base = pe.OPTIONAL_HEADER.ImageBase


def off_to_rva(off):
    return pe.get_rva_from_offset(off)


def show(off, span=120):
    start = max(0, off - span)
    end = min(len(data), off + span)
    chunk = data[start:end]
    out = []
    cur = []
    for b in chunk:
        if 32 <= b < 127:
            cur.append(chr(b))
        else:
            if len(cur) >= 3:
                out.append("".join(cur))
            cur = []
    if len(cur) >= 3:
        out.append("".join(cur))
    print(f"offset {off} rva {off_to_rva(off):#x} strings nearby:")
    for s in out:
        print("   ", s)


for needle in (b"6969", b"127.0.0.1"):
    idx = data.find(needle)
    while idx >= 0:
        show(idx)
        idx = data.find(needle, idx + 1)
        if idx > 0 and idx - data.find(needle) > 2_000_000:
            break
