"""A small reader for the 32-bit little-endian ARM ELF files the radios' builds link: sections,
symbols and the loaded bytes, enough for the checks in this package (no pyelftools needed).
SPDX-License-Identifier: MIT
"""
import struct

SHT_SYMTAB = 2
SHT_NOBITS = 8
SHF_ALLOC = 2
STT_FUNC = 2


class Section:
    def __init__(self, name, typ, flags, addr, offset, size):
        self.name, self.type, self.flags = name, typ, flags
        self.addr, self.offset, self.size = addr, offset, size

    @property
    def loaded(self):
        """bytes the image carries (code, constants, data's initial values)"""
        return bool(self.flags & SHF_ALLOC) and self.type != SHT_NOBITS


class Symbol:
    def __init__(self, name, value, size, typ, shndx):
        self.name, self.value, self.size, self.type, self.shndx = name, value, size, typ, shndx


class Elf:
    def __init__(self, path):
        self.path = path
        b = open(path, "rb").read()
        if b[:4] != b"\x7fELF" or b[4] != 1 or b[5] != 1:
            raise ValueError(f"{path}: not a 32-bit little-endian ELF")
        self.data = b
        shoff, = struct.unpack_from("<I", b, 0x20)
        shentsize, shnum, shstrndx = struct.unpack_from("<HHH", b, 0x2E)
        raw = [struct.unpack_from("<IIIIIIIIII", b, shoff + i * shentsize) for i in range(shnum)]
        strtab = raw[shstrndx][4] if shnum else 0
        self.sections = []
        for (nm, typ, flags, addr, off, size, *_rest) in raw:
            self.sections.append(Section(self._str(strtab, nm), typ, flags, addr, off, size))
        self.symbols = []
        for i, (nm, typ, flags, addr, off, size, link, info, align, entsize) in enumerate(raw):
            if typ != SHT_SYMTAB:
                continue
            str_off = raw[link][4]
            for j in range(size // 16):
                n, value, sz, inf, _other, shndx = struct.unpack_from("<IIIBBH", b, off + j * 16)
                name = self._str(str_off, n)
                if name:
                    self.symbols.append(Symbol(name, value, sz, inf & 0xF, shndx))
        self._by_name = {}
        for s in self.symbols:
            self._by_name.setdefault(s.name, s)

    def _str(self, off, n):
        end = self.data.index(b"\0", off + n)
        return self.data[off + n:end].decode("latin-1")

    def section(self, name):
        return next((s for s in self.sections if s.name == name), None)

    def symbol(self, name):
        return self._by_name.get(name)

    def functions(self):
        """{start address (Thumb bit clear): (name, size)}, the first name at an address"""
        out = {}
        for s in self.symbols:
            if s.type == STT_FUNC and s.shndx:
                out.setdefault(s.value & ~1, (s.name, s.size))
        return out

    def loaded_sections(self):
        return [s for s in self.sections if s.loaded and s.size]

    def read(self, addr, n):
        """n bytes at addr from a loaded section, or None (outside the image, or bss)"""
        for s in self.loaded_sections():
            if s.addr <= addr and addr + n <= s.addr + s.size:
                o = s.offset + addr - s.addr
                return self.data[o:o + n]
        return None

    def word(self, addr):
        b = self.read(addr, 4)
        return None if b is None else struct.unpack("<I", b)[0]

    def words(self):
        """every aligned 32-bit word the image carries: (address, value)"""
        for s in self.loaded_sections():
            start = (s.addr + 3) & ~3
            for a in range(start, s.addr + s.size - 3, 4):
                o = s.offset + a - s.addr
                yield a, struct.unpack_from("<I", self.data, o)[0]
