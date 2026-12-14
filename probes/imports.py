import pefile

pe = pefile.PE(r"Module.dll")
print("=== imported DLLs ===")
for e in pe.DIRECTORY_ENTRY_IMPORT:
    print(f"{e.dll.decode():40s} {len(e.imports)} imports")

print("=== socket-ish imports ===")
for e in pe.DIRECTORY_ENTRY_IMPORT:
    for i in e.imports:
        n = (i.name or b"").decode(errors="replace")
        if any(k in n.lower() for k in ("socket", "bind", "listen", "accept", "recv", "send", "wsastart", "htons")):
            print(f"  {e.dll.decode()}!{n}")

data = open(r"Module.dll", "rb").read()
for needle in (b"6969", b"127.0.0.1", b"\\\\.\\pipe", b"NamedPipe", b"pipe"):
    print(f"{needle!r} first at {data.find(needle)}")

print("=== dll names referenced in IAT ===")
names = sorted({e.dll.decode(errors="replace") for e in pe.DIRECTORY_ENTRY_IMPORT})
print(", ".join(names))
