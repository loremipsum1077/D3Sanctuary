// Play only. Never call guest code or read payloads while handling a fault.
static bool frame_word(unsigned address,unsigned& value) {
    uint64_t raw;
    if (!vm_base || address>0xfffffff8 ||
        !ReadProcessMemory(GetCurrentProcess(),vm_base+address,&raw,sizeof(raw),nullptr)) return false;
    value=unsigned(_byteswap_uint64(raw));
    return true;
}

// Read only validated handles and the stage. The last world being built
// can differ from the player's world during a portal transition.
static void report_player_world(FILE* out) {
    if (!joined_player || !fault_game) return;
    auto word=[](unsigned a) -> unsigned {
        unsigned raw;
        if (a<0x10000 || a>0xfffffffc ||
            !ReadProcessMemory(GetCurrentProcess(),vm_base+a,&raw,4,nullptr)) return ~0u;
        return _byteswap_ulong(raw);
    };
    unsigned common=fault_game+0x3d0;
    if (word(common+0xc4)+0x58!=joined_player) return;
    unsigned id=word(joined_player+4), index=id&65535;
    unsigned pool=word(word(common+0xf0)), shift=word(pool+0x164);
    if (id==~0u || shift>16 || index>=word(pool+0x100)) return;
    unsigned chunks;
    if (!frame_word(pool+0x120,chunks)) return;
    unsigned actor=word(chunks+4*(index>>shift))+640*(index%(1u<<shift));
    if (word(actor)!=id || word(actor+0x44)!=0) return;
    unsigned world=word(actor+0x90);
    if (world==~0u) return;
    unsigned base=word(word(fault_game+0x570)+0x11c);
    unsigned object=base+0x330*(world&65535);
    if (word(object)==world)
        fprintf(out,"player world object %08x stage %u\n",object,word(object+0x180));
}

static void print_cpu(FILE* out,const ppu_context& c) {
    fprintf(out,"lr %016llx ctr %016llx cr %08x xer %08x fpscr %08x vscr %08x vrsave %08x\n",
        c.lr,c.ctr,c.cr,c.xer,c.fpscr,c.vscr,c.vrsave);
    for (unsigned i=0;i<32;++i) {
        uint64_t fp;
        memcpy(&fp,&c.fpr[i],8);
        fprintf(out,"r%u %016llx f%u %016llx v%u ",i,c.gpr[i],i,fp,i);
        for (auto byte:c.vr[i].b) fprintf(out,"%02x",unsigned(byte));
        fputc('\n',out);
    }
    fprintf(out,"guest stack (return addresses)\n%08x\n",unsigned(c.lr));
}

static void fault_report(const char* reason,unsigned site,unsigned exception) {
    static std::atomic_flag writing;
    if (writing.test_and_set()) return;
    FILE* out=fopen("fault.txt","w");
    if (!out) { fprintf(stderr,"cannot write fault.txt\n"); return; }
    // Only internal diagnostics. No exception strings, paths, socket data or guest strings.
    unsigned tid=schedule.current;
    auto it=workers.find(tid);
    auto cpu=it==workers.end() ? boot_cpu : &it->second.state;
    fprintf(out,"reason %.96s\nsite %08x exception %08x guest thread %08x\n",
            reason,site,exception,tid);
    fprintf(out,"last guest boundary %08x host exception address %016llx\n",
            last_boundary,exception_address);
    fprintf(out,"last world object %08x stage %u\n",fault_world,stage);
    report_player_world(out);
    received_types.print(out,"client to server");
    sent_types.print(out,"server to client");
    fprintf(out,"recent cuts\n");
    for (unsigned i=cut_count>16 ? cut_count-16 : 0;i<cut_count;++i)
        fputs(last_cuts[i%16],out);
    fflush(out);
    for (auto id:schedule.order) {
        auto wait=schedule.waiting.find(id);
        fprintf(out,"thread %08x %s",id,id==tid ? "current " : "");
        fputs(wait==schedule.waiting.end() ? "runnable" : wait->second.c_str(),out);
        if (deadlines.contains(id)) fprintf(out," deadline %llu",deadlines.at(id));
        fputc('\n',out);
    }
    if (cpu) {
        ppu_context c{};
        if (ReadProcessMemory(GetCurrentProcess(),cpu,&c,sizeof(c),nullptr)) {
            print_cpu(out,c);
            // PPC64 ELF linkage area: back chain at SP, saved LR at caller SP+16.
            unsigned sp=c.gpr[1],caller,lr;
            for (unsigned i=0;i<128 && sp && frame_word(sp,caller);++i) {
                if (caller<=sp || caller>0xffffffe0 || caller%16 || !frame_word(caller+16,lr)) break;
                if (lr && !(lr&3) && lr<0x1000000) fprintf(out,"%08x\n",lr);
                sp=caller;
            }
        }
    }
    fclose(out);
}

static LONG WINAPI play_crash(EXCEPTION_POINTERS* info) {
    exception_address=uintptr_t(info->ExceptionRecord->ExceptionAddress);
    auto record=info->ExceptionRecord;
    auto code=record->ExceptionCode;
    if (code==EXCEPTION_ACCESS_VIOLATION && record->NumberParameters>=2) {
        uintptr_t offset=record->ExceptionInformation[1]-uintptr_t(vm_base);
        fault_report(record->ExceptionInformation[0] ? "memory write fault" : "memory read fault",
                     offset<=0xffffffff ? unsigned(offset) : 0,code);
    } else fault_report("native exception",0,code);
    ExitProcess(2);
}
