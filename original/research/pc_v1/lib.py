from where import WORK
import struct,pefile
class PC:
    def __init__(s,p=WORK+'pc.exe'):
        pe=pefile.PE(p); s.pe=pe; s.base=0x800000
        s.mem=bytearray(pe.OPTIONAL_HEADER.SizeOfImage)
        d=pe.__data__
        for x in pe.sections:
            r=d[x.PointerToRawData:x.PointerToRawData+min(x.SizeOfRawData,x.Misc_VirtualSize)]
            s.mem[x.VirtualAddress:x.VirtualAddress+len(r)]=r
    def u(s,a): return struct.unpack_from('<I',s.mem,a-s.base)[0]
    def text(s,a):
        o=a-s.base
        if not 0<=o<len(s.mem): return None
        e=s.mem.find(b'\0',o,o+200); return s.mem[o:e].decode('latin1') if e>0 else None
    def find(s,b):
        r=[];i=-1
        while (i:=s.mem.find(b,i+1))>=0: r.append(i+s.base)
        return r
