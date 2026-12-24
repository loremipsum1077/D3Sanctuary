// Single scheduled PPU. Queue IDs are guest identifiers, never host slots.
#include <map>
#include <set>
#include <stdexcept>
struct MutexService {
    unsigned tid=0, next=0x95ffff00;
    std::map<unsigned,std::set<unsigned>> queues;
    std::set<unsigned> ids;
    static constexpr unsigned lock=0x1573dc3f, unlock=0x1bc200f4, attempt=0xaeb78725,
                              create=0x2f85c0ef, free_owner=0xffffffff;
    static bool valid(unsigned protocol,unsigned rec) {
        return (protocol==1 || protocol==2 || protocol==4) && (rec==16 || rec==32);
    }
    void add(unsigned a,unsigned id) {
        if (!a || (id>>24)!=0x95 || !ids.insert(id).second || !queues[a].insert(id).second)
            throw std::runtime_error("duplicate or invalid mutex");
    }
    unsigned call(unsigned op,unsigned a,unsigned arg) {
        if ((tid>>24)!=1 || !a || (a&7) || a>0xffffffe8)
            throw std::runtime_error("invalid mutex address or thread");
        if (op==create) {
            if (!arg || arg>0xfffffff8 || arg%4 || queues.contains(a))
                throw std::runtime_error("invalid mutex creation");
            unsigned protocol=vm_read32(arg), rec=vm_read32(arg+4);
            if (!valid(protocol,rec)) return 0x80010002;
            while (ids.contains(next)) next-=256;
            if ((next>>24)!=0x95) throw std::runtime_error("queue IDs exhausted");
            add(a,next);
            vm_write32(a,free_owner);
            vm_write32(a+4,0);
            vm_write32(a+8,protocol|rec);
            vm_write32(a+12,0);
            vm_write32(a+16,next);
            return 0;
        }
        if (!queues.contains(a)) throw std::runtime_error("unregistered mutex");
        unsigned owner=vm_read32(a), waiter=vm_read32(a+4), attr=vm_read32(a+8);
        unsigned depth=vm_read32(a+12), id=vm_read32(a+16);
        if (!queues.at(a).contains(id) || !valid(attr&15,attr&~15u) ||
            (depth && (owner==free_owner || !(attr&16))) || !owner || (owner>=0xfffffffdu && owner!=free_owner))
            throw std::runtime_error("invalid mutex state");
        if (waiter) throw std::runtime_error("mutex has waiters");
        if (owner!=tid && owner!=free_owner) throw std::runtime_error("mutex owned by another thread");
        if (op==unlock) {
            if (owner!=tid) return 0x80010009;
            if (depth) vm_write32(a+12,depth-1);
            else vm_write32(a,free_owner);
        } else if (op==lock || op==attempt) {
            if (owner==free_owner) vm_write32(a,tid);
            else if (!(attr&16)) return 0x80010008;
            else if (depth==0xffffffff) return 0x80010011;
            else vm_write32(a+12,depth+1);
        } else throw std::runtime_error("unknown mutex operation");
        return 0;
    }
};
