#!/usr/bin/env python3
"""Makes a stand-in for the game from a decrypted game.exe: the same file, but it runs driver.dll instead of the game.

Usage: make_host.py <decrypted game.exe> <output>. The output has the game's code in it, so don't share it.
"""
import struct
import sys

data = bytearray(open(sys.argv[1], "rb").read())
pe = struct.unpack_from("<I", data, 0x3C)[0]
count, = struct.unpack_from("<H", data, pe + 6)
optional_size, = struct.unpack_from("<H", data, pe + 20)
optional = pe + 24
base, = struct.unpack_from("<I", data, optional + 28)
imports, = struct.unpack_from("<I", data, optional + 104)
sections = [struct.unpack_from("<8sIIII", data, optional + optional_size + 40 * i) for i in range(count)]


def offset(rva):
    for _, size, address, raw_size, raw in sections:
        if address <= rva < address + raw_size:
            return rva - address + raw
    raise ValueError(hex(rva))


def import_slot(wanted):
    descriptor = offset(imports)
    while True:
        names, _, _, _, slots = struct.unpack_from("<5I", data, descriptor)
        if not slots:
            raise ValueError(wanted)
        i = 0
        while entry := struct.unpack_from("<I", data, offset(names or slots) + 4 * i)[0]:
            if not entry >> 31 and data[offset(entry) + 2:].split(b"\0", 1)[0] == wanted:
                return slots + 4 * i
            i += 1
        descriptor += 20


# In the section that SteamStub left behind. Position-independent: ebx = where game.exe is loaded.
name, size, start, raw_size, raw = sections[-1]
text = b"driver.dll\0Run\0"
code = b"\xE8\0\0\0\0\x5B" + b"\x81\xEB" + struct.pack("<I", start + len(text) + 5)
code += b"\x6A\0\x6A\0\x8D\x83" + struct.pack("<I", start) + b"\x50\xFF\x93" + struct.pack("<I", import_slot(b"LoadLibraryExA"))
code += b"\x8D\x8B" + struct.pack("<I", start + 11) + b"\x51\x50\xFF\x93" + struct.pack("<I", import_slot(b"GetProcAddress"))
code += b"\xFF\xD0\x50\xFF\x93" + struct.pack("<I", import_slot(b"ExitProcess"))
data[raw:raw + len(text) + len(code)] = text + code
struct.pack_into("<I", data, optional + optional_size + 40 * (count - 1) + 36, 0xE0000020)
struct.pack_into("<I", data, optional + 16, start + len(text))
open(sys.argv[2], "wb").write(data)
