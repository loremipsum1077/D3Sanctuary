import sys; from where import WORK
import struct
from elftools.elf.elffile import ELFFile
d=open(WORK+'ps3.elf','rb').read()
segs=[(s['p_vaddr'],s['p_offset'],s['p_filesz'],s['p_memsz'],s['p_flags']) for s in ELFFile(open(WORK+'ps3.elf','rb')).iter_segments() if s['p_type']=='PT_LOAD']
def rd(a,n):
    for v,o,f,m,_ in segs:
        if v<=a<v+m: b=d[o+a-v:o+min(a-v+n,f)] if a-v<f else b''; return b.ljust(n,b'\0')
def u(a): return struct.unpack('>I',rd(a,4))[0]
def text(a): b=rd(a,200); return b[:b.find(b'\0')].decode('latin1')
