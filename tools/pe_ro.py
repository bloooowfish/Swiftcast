# pe_ro.py - read-only PE helpers (file opened 'rb'; nothing is ever written to the game folders).
import os, struct, bisect
import pefile, capstone

BENCH = os.environ.get("SWIFTCAST_BENCH_EXE", r"C:\FFXIV EVERCOLD BENCH\game\ffxiv_dx11.exe")
RETAIL = os.environ.get("SWIFTCAST_RETAIL_EXE", r"D:\SquareEnix\FINAL FANTASY XIV - A Realm Reborn\game\ffxiv_dx11.exe")

class Img:
    def __init__(self, path):
        self.path = path
        with open(path, 'rb') as f:
            data = f.read()
        self.pe = pefile.PE(data=data, fast_load=True)
        self.pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_EXCEPTION']])
        self.base = self.pe.OPTIONAL_HEADER.ImageBase
        self.size = self.pe.OPTIONAL_HEADER.SizeOfImage
        self.tds = self.pe.FILE_HEADER.TimeDateStamp
        # mapped image (section alignment), like LoadLibraryEx would lay it out
        self.mem = bytearray(self.size)
        hdr = self.pe.OPTIONAL_HEADER.SizeOfHeaders
        self.mem[:hdr] = data[:hdr]
        self.secs = []
        for s in self.pe.sections:
            raw = data[s.PointerToRawData:s.PointerToRawData + min(s.SizeOfRawData, s.Misc_VirtualSize)]
            self.mem[s.VirtualAddress:s.VirtualAddress + len(raw)] = raw
            self.secs.append((s.Name.rstrip(b'\0').decode('ascii', errors='replace'), s.VirtualAddress, s.Misc_VirtualSize, s.Characteristics))
        text_secs = [x for x in self.secs if x[0] == '.text']
        if not text_secs:
            raise RuntimeError(f"{path}: missing .text section")
        self.text = text_secs[0]
        self.funcs = []
        if hasattr(self.pe, 'DIRECTORY_ENTRY_EXCEPTION'):
            for e in self.pe.DIRECTORY_ENTRY_EXCEPTION:
                self.funcs.append((e.struct.BeginAddress, e.struct.EndAddress))
        self.funcs.sort()
        self.fstarts = [a for a, b in self.funcs]
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
        self.md.detail = True

    def rva(self, va): return va - self.base if va >= self.base else va
    def b(self, rva, n): return bytes(self.mem[rva:rva + n])
    def func_at(self, rva):
        i = bisect.bisect_right(self.fstarts, rva) - 1
        if i >= 0 and self.funcs[i][0] <= rva < self.funcs[i][1]: return self.funcs[i]
        return None
    def dis(self, rva, n):
        return list(self.md.disasm(self.b(rva, n), self.base + rva))
