// Snapshot-backed, single-thread test services. No waits or host calls.
#include <sstream>
struct Kernel {
    struct Lock { unsigned owner; uint64_t value; int recursive; };
    unsigned tid=0, base=0, size=0;
    std::map<unsigned,Lock> locks;
    std::map<std::pair<unsigned,unsigned>,unsigned> readers;
    static void require(bool ok) {
        if (!ok) throw std::runtime_error("unsupported kernel state");
    }
    void record(std::string kind,std::istream& in) {
        if (kind!="stack" && kind!="reader" && kind!="mutex" && kind!="rwlock") return;
        unsigned key,a;
        uint64_t b;
        require(bool(in>>key>>a>>b));
        if (kind=="stack") {
            if (key==tid) {
                require(!base && a && b && b<=0x100000000ull-a);
                base=a; size=unsigned(b);
            }
        } else if (kind=="reader") {
            require(b && b<=0xffffffff && readers.emplace(std::make_pair(key,a),unsigned(b)).second);
        } else {
            require(key>>24==(kind=="mutex"?0x85:0x88));
            require(locks.emplace(key,Lock{a,b,-1}).second);
        }
    }
    uint64_t call(unsigned op,unsigned a,unsigned b,TestClock clock,TestCounter& counter) {
        require(tid>>24==1);
        if (op==147) return TestCounter::hz;
        if (op==149) return counter.system_us();
        if (op==49 || op==144 || op==145 || op==100 || op==120 || op==0x350d454e) {
            require(a && !(a%4) && a<=0xfffffff8);
            if (op==49) {
                require(base && size);
                vm_write32(a,base); vm_write32(a+4,size);
            } else if (op==0x350d454e) {
                vm_write64(a,tid);
            } else if (op==144 || op==145) {
                require(b && !(b%4) && b<=0xfffffff8);
                if (op==144) {
                    vm_write32(a,0); vm_write32(b,0);
                } else {
                    auto us=clock.tick()-62135596800000000ull;
                    vm_write64(a,us/1000000); vm_write64(b,(us%1000000)*1000);
                }
            } else {
                require(b && !(b%4) && b<=0xfffffff0);
                bool mutex=op==100;
                unsigned protocol=vm_read32(b), attr=vm_read32(b+4);
                require(protocol>=1 && protocol<=(mutex?3u:2u));
                if (mutex) {
                    require((attr==16 || attr==32) && vm_read32(b+8)==0x200);
                    auto adaptive=vm_read32(b+12);
                    require(adaptive==0x1000 || adaptive==0x2000);
                } else require(attr==0x200);
                unsigned id=mutex?0x85ffff00:0x88ffff00;
                while (locks.contains(id)) { require(id&0xffffff); id-=256; }
                require(id&0xffffff);
                locks[id]={0,0,int(mutex && attr==16)};
                vm_write32(a,id);
            }
            return 0;
        }
        require(locks.contains(a));
        auto& l=locks.at(a);
        require(!l.owner || l.owner==tid);
        if (a>>24==0x85) {
            require(op>=102 && op<=104 && (l.owner || !l.value) && l.value<=0xffffffff);
            if (op==104) {
                if (!l.owner) return 0x80010009;
                if (l.value) --l.value;
                else l.owner=0;
            } else if (!l.owner) l.owner=tid;
            else {
                if (!l.recursive) return 0x80010008;
                require(l.recursive==1 || l.value);
                if (l.value==0xffffffff) return 0x80010011;
                ++l.value;
            }
        } else {
            require(a>>24==0x88);
            for (auto [key,count]:readers) require(key.first!=a || key.second==tid);
            auto& n=readers[{a,tid}];
            require(!(n && l.owner) && l.value==2ull*l.owner-2ull*n);
            switch (op) {
            case 122: case 123: require(!l.owner && n<0xffffffff); ++n; break;
            case 124: require(n); --n; break;
            case 125: case 126: case 148: require(!n && !l.owner); l.owner=tid; break;
            case 127: require(l.owner==tid); l.owner=0; break;
            default: require(false);
            }
            l.value=2ull*l.owner-2ull*n;
        }
        return 0;
    }
};
