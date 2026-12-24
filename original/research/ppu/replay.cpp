// Appended to the lift's preamble and fixture.cpp's big-endian VM helpers.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <vector>
#include <fstream>
#include <map>
#include <sstream>
#include <thread>
#include <atomic>
#include <unordered_map>
#include <filesystem>
#include <psapi.h>
#include "../unpack/unpack.hpp"

#define TRACE(...) do { if (!play_time.on) fprintf(stderr,__VA_ARGS__); } while(0)
static std::unique_ptr<unpack::Unpacker> unpacker;
static std::atomic_bool quitting;
static std::atomic_uint64_t completed;
static std::atomic_bool in_game, sample_due;
static std::atomic_uint boundary_pc;
static void capture_stall(ppu_context&,unsigned);
static void test_stall(ppu_context&,unsigned);
template<unsigned N> struct Recent {
    unsigned values[N]{}, count=0;
    void add(unsigned type) { values[count++%N]=type; }
    void print(FILE* out,const char* label) const {
        fprintf(out,"%s",label);
        for (unsigned i=count>N ? count-N : 0;i<count;++i) fprintf(out," %u",values[i%N]);
        fputc('\n',out);
    }
};
static Recent<50> received_types,sent_types;
static char last_cuts[16][96];
static unsigned cut_count,fault_world,fault_game,last_boundary;
static uintptr_t exception_address;
static uint64_t save_begin;
static void fault_report(const char*,unsigned,unsigned=0);
static ppu_context* boot_cpu;
// Keep a sample and count repeated calls at each cut in play mode.
#define CUT_LOG(...) do { static uint64_t hits; \
    if (play_time.on) snprintf(last_cuts[cut_count++%16],96,__VA_ARGS__); \
    if (!play_time.on || ++hits<=3) fprintf(stderr,__VA_ARGS__); } while(0)
static unsigned port,open_files;
static std::string optional_act;


static Kernel kernel;
static TestCounter counter;
static TestClock test_clock;
static bool rows;
#include <unordered_set>
static MutexService service;
static bool model;
static std::unordered_set<unsigned> written, changes, inputs;
static unsigned row;
static bool active;
static void registers(FILE*,ppu_context&,unsigned&,bool);
extern "C" void blocked(const char*,unsigned,unsigned);
struct GuardSet : std::unordered_set<unsigned> {
    bool pages[1<<20]{};
    void insert(unsigned address) {
        pages[address>>12]=true;
        std::unordered_set<unsigned>::insert(address);
    }
    void operator=(std::initializer_list<unsigned> addresses) {
        clear();
        for (unsigned a:addresses) insert(a);
    }
};
static GuardSet guarded;
static __declspec(noinline) bool guard_spans(unsigned a,unsigned n,bool store) {
    // A bulk read or write can span many pages. Only pages ever
    // marked by a cut need the exact per-byte check.
    while (n && !guarded.empty()) {
        unsigned span=std::min(n,4096u-(a&4095));
        if (guarded.pages[a>>12]) {
            for (unsigned i=0;i<span;i++) {
                if (store) guarded.erase(a+i);
                else if (guarded.contains(a+i)) return false;
            }
        }
        a+=span;
        n-=span;
    }
    return true;
}
static __forceinline bool guard_access(unsigned a,unsigned n,bool store) {
    if (!guarded.pages[a>>12] && n<=4096-(a&4095)) return true;
    return guard_spans(a,n,store);
}
extern "C" void direct_access(unsigned a,unsigned n,bool store) {
    if (n && !guard_access(a,n,store)) blocked("cut data",a,n);
}
static __declspec(noinline) void observe_model(unsigned a,unsigned n,bool store) {
    for (unsigned i=0;i<n;++i) {
        unsigned j=a+i;
        if (store) { written.insert(j); changes.insert(j); }
        else if (!written.contains(j)) inputs.insert(j);
    }
}
static __forceinline void observe(unsigned a,unsigned n,bool store) {
    if (!guard_access(a,n,store)) blocked("cut data",a,n);
    if (model) observe_model(a,n,store);
}
static void dump_row(ppu_context* ctx) {
    auto name=std::to_string(row);
    std::ofstream data(name+".delta",std::ios::binary), reads(name+".reads",std::ios::binary);
    for (unsigned a:changes) {
        data.write((char*)&a,4);
        data.put(vm_base[a]);
    }
    for (unsigned a:inputs) reads.write((char*)&a,4);
    data.close(); reads.close();
    if (!data || !reads) exit(3);
    if (ctx) {
        unsigned pc=0x454d34;
        registers(fopen((name+".regs").c_str(),"wb"),*ctx,pc,true);
    }
    inputs.clear(); changes.clear();
}
extern "C" void walk_step(unsigned complete, unsigned index, unsigned record,void* state) {
    if (rows) TRACE( "row %u %08x %s\n",index,record,complete?"end":"begin");
    if (model) {
        row=index;
        if (!complete) counter.sites.clear();
        active=!complete;
        if (complete) dump_row((ppu_context*)state);
    }
}

static std::vector<std::pair<unsigned,unsigned>> regions;
static void save_memory() {
    FILE* output=fopen("after.bin","wb");
    for (auto [base,size]:regions) {
        DWORD old;
        if (!VirtualProtect(vm_base+base,size,PAGE_READONLY,&old)) blocked("output mapping",0,base);
        if (!output || fwrite(vm_base+base,1,size,output)!=size) blocked("memory write",0,base);
    }
    if (fclose(output)) blocked("output flush",0,0);
}

static bool fixture;
extern "C" void blocked(const char* why, unsigned pc, unsigned value) {
    fprintf(stderr, "STOP %s pc/site=%08x value=%08x\n", why, pc, value);
    if (play_time.on) { fault_report(why,pc); ExitProcess(2); }
    if (active) { active=false; dump_row(nullptr); }
    if (model && !regions.empty()) {
        model=false;
        save_memory();
    }
    exit(2);
}
static void dispatch(ppu_context*,unsigned);
#include "cold_start.hpp"
#include "fault_report.hpp"
#include "stall_report.hpp"
extern "C" void lv2_syscall(ppu_context* c) { blocked("syscall r11",0,c->gpr[11]); }
static void kernel_call(ppu_context& c,unsigned pc,unsigned op) {
    unsigned a=c.gpr[3],b=c.gpr[4];
    const char* reason="syscall";
    if (counter.mode) {
        try {
            if ((op==149 || op==145) && !counter.allow(pc)) reason="clock limit";
            else {
                auto rc=kernel.call(op,a,b,test_clock,counter);
                unsigned id=(op==100 || op==120)?vm_read32(a):a;
                TRACE("test-kernel %08x %08x %08x %llu\n",pc,op,id,rc);
                c.gpr[3]=rc;
                return;
            }
        } catch (const std::runtime_error&) {}
    }
    if (active) registers(fopen("stop.regs","wb"),c,pc,true);
    blocked(reason,pc,op);
}
extern "C" void replay_sc(void* state,unsigned pc) {
    auto& c=*static_cast<ppu_context*>(state);
    if (cold) return cold_sc(c,pc);
    kernel_call(c,pc,c.gpr[11]);
}
static bool locked;
extern "C" void ps3_hle_call(unsigned nid, ppu_context* c) {
    if (cold) return cold_import(*c,nid);
    // Only the isolated allocator's uncontended fixture mutex.
    if (fixture && c->gpr[3]==0x2601960 &&
        ((!locked && nid==0x1573dc3f && c->lr==0x164d0 && !c->gpr[4]) ||
         (locked && nid==0x1bc200f4 && c->lr==0x164f4))) {
        locked = !locked;
        c->gpr[3]=0;
        return;
    }
    const unsigned a = c->gpr[3];
    if (counter.mode && nid==0x350d454e) {
        vm_write64(c->gpr[1]+40,c->gpr[2]);
        kernel_call(*c,c->lr-4,nid);
        return;
    }
    if (counter.mode && nid==0x8461e528) {
        unsigned site=c->lr-4;
        if (!counter.allow(site)) {
            registers(fopen("stop.regs","wb"),*c,site,true);
            blocked("clock limit",site,nid);
        }
        vm_write64(c->gpr[1]+40,c->gpr[2]);
        c->gpr[3]=counter.system_us();
        TRACE("test-system %u %08x %llu\n",counter.mode,site,c->gpr[3]);
        return;
    }
    if (test_clock.mode && nid==0x9dafc0d9 && !counter.allow(c->lr-4)) {
        unsigned site=c->lr-4;
        registers(fopen("stop.regs","wb"),*c,site,true);
        blocked("clock limit",site,nid);
    }
    if (test_clock.accepts(nid,a)) {
        TRACE("test-clock %c %08x %08x\n",test_clock.mode,unsigned(c->lr-4),nid);
        if (nid==0x40e895d3) TRACE("test-setting %08x %08x\n",unsigned(c->lr-4),a);
        vm_write64(c->gpr[1]+40,c->gpr[2]);
        try { test_clock.apply(nid,a,c->gpr[4],c->gpr[5]); }
        catch (const std::runtime_error& err) { blocked(err.what(),c->lr-4,nid); }
        c->gpr[3]=0;
        return;
    }
    if (model && (nid==service.lock || nid==service.unlock || nid==service.attempt || nid==service.create)) {
        try {
            // The HLE lift skips the import stub's std r2,40(r1).
            vm_write64(c->gpr[1]+40,c->gpr[2]);
            auto rc=service.call(nid,a,c->gpr[4]);
            TRACE("mutex %08x %08x %08x\n",nid,a,rc);
            if (!rc && nid==service.create) TRACE("created %08x %08x\n",a,*service.queues.at(a).begin());
            c->gpr[3]=uint64_t(int64_t(int32_t(rc)));
            return;
        } catch (const std::runtime_error& err) {
            unsigned site=c->lr-4;
            TRACE("%s\n",err.what());
            if (active) registers(fopen("stop.regs","wb"),*c,site,true);
            blocked("unsafe lightweight mutex",site,nid);
        }
    }
    TRACE("import r3=%08x r4=%08x\n",a,unsigned(c->gpr[4]));
    if (active) {
        unsigned site=c->lr-4;
        registers(fopen("stop.regs","wb"),*c,site,true);
    }
    blocked("import NID",c->lr-4,nid);
}
extern "C" uint64_t read_timebase(void* state,unsigned pc) {
    auto& c=*static_cast<ppu_context*>(state);
    if (counter.mode) {
        if (cold || counter.allow(pc)) {
            auto ticks=counter.next();
            TRACE("test-counter %u %08x %llu\n",counter.mode,pc,ticks);
            return ticks;
        }
        registers(fopen("stop.regs","wb"),c,pc,true);
        blocked("counter limit",pc,c.lr-4);
    }
    if (active) registers(fopen("stop.regs","wb"),c,pc,true);
    blocked("timebase (caller in value)",pc,c.lr-4);
}
extern "C" uint64_t ppu_timebase_now() { blocked("timebase",0,0); return 0; }

static void guest_call(ppu_context* c, unsigned pc) {
    if (session_call(*c,pc)) return;
    static const auto index=[] {
        std::unordered_map<unsigned,unsigned> result;
        for (unsigned i=0;i<function_table_count;i++) result.emplace(function_table[i].addr,i);
        return result;
    }();
    auto found=index.find(pc);
    if (found!=index.end()) {
        function_table[found->second].func(c);
        DRAIN_TRAMPOLINE(c);
        return;
    }
    blocked("unknown target",c->lr-4,pc);
}
// Only explicit host re-entry is a boundary. Guest indirect calls can
// legitimately throw through guest_call to the current protected frame.
static void dispatch(ppu_context* c, unsigned pc) {
    script_chain().callback([&]{ guest_call(c,pc); });
}
extern "C" void ps3_indirect_call_to(ppu_context* c, unsigned pc) {
    TRACE("call %08x %08x\n",unsigned(c->lr-4),pc);
    if (takeover && c->lr==0x48b5d0)
        TRACE("definition %u %u\n",vm_read32(c->gpr[3]+60),vm_read32(c->gpr[4]));
    if (fixture && pc==0xfe001000 && c->lr==0x454d24) {
        TRACE("record %08x %08x\n",unsigned(c->gpr[3]),unsigned(c->gpr[2]));
        return;
    }
    guest_call(c,pc);
    if (takeover && pc==0x17a5a4) {
        for (unsigned a:buffer_slots)
            for (unsigned i=0;i<4;i++) guarded.insert(a+i);
        buffer_slots.clear();
    }
}
extern "C" void ps3_indirect_call(ppu_context* c) { ps3_indirect_call_to(c,c->ctr); }

static LONG WINAPI fault(EXCEPTION_POINTERS* info) {
    auto e = info->ExceptionRecord;
    if (e->ExceptionCode==EXCEPTION_ACCESS_VIOLATION)
        blocked("memory fault",0,e->ExceptionInformation[1]-uintptr_t(vm_base));
    return EXCEPTION_CONTINUE_SEARCH;
}
static void registers(FILE* f, ppu_context& c, unsigned& pc, bool save) {
    if (!f) blocked("register file",0,0);
    auto scalar = [&](auto& v) {
        unsigned char b[8];
        if (save) {
            memcpy(b,&v,sizeof(v));
            for (int i=sizeof(v)-1;i>=0;--i)
                if (putc(b[i],f)==EOF) blocked("register write",0,0);
        } else {
            for (int i=sizeof(v)-1;i>=0;--i) {
                int x=getc(f);
                if (x==EOF) blocked("short registers",0,0);
                b[i]=x;
            }
            memcpy(&v,b,sizeof(v));
        }
    };
    for (auto& v:c.gpr) scalar(v);
    for (auto& v:c.fpr) scalar(v);
    for (auto& v:c.vr) for (auto& b:v.b) scalar(b);
    scalar(c.cr); scalar(c.lr); scalar(c.ctr); scalar(c.xer);
    scalar(c.fpscr); scalar(c.vscr); scalar(pc);
    if ((!save && getc(f)!=EOF) || fclose(f)) blocked("register size/IO",0,0);
}

static BOOL WINAPI stop_console(DWORD event) {
    if (event!=CTRL_C_EVENT && event!=CTRL_BREAK_EVENT) return FALSE;
    quitting=true;
    return TRUE;
}

static int play_server(int argc,char** argv) {
    using namespace std::filesystem;
    auto elf=absolute(argv[1]),archives=absolute(argv[2]),session=absolute(argv[3]);
    if (!is_regular_file(session/"player.bin")) throw std::runtime_error("missing session player.bin");
    // Some copies of the disc lack this file, so the setup can name another one.
    auto sfo=getenv("D3_PARAM_SFO") ? absolute(getenv("D3_PARAM_SFO")) : archives/".."/".."/"PARAM.SFO";
    if (!is_regular_file(sfo)) throw std::runtime_error("missing PARAM.SFO, two folders above the archives");
    if (getenv("D3_PARAM_SFO")) _putenv_s("D3_PARAM_SFO",sfo.string().c_str());
    if (argc==5) {
        optional_act=absolute(argv[4]).string();
        if (!exists(optional_act)) optional_act.clear();
    }
    current_path(session);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(play_crash);
    std::set_terminate([]{ fault_report("unhandled C++ exception",0); ExitProcess(2); });
    if (auto option=getenv("D3_SAVE_SECONDS")) {
        char* end=nullptr;
        auto seconds=strtoul(option,&end,10);
        if (!*option || *end || seconds>300 || (seconds && seconds<60))
            throw std::runtime_error("D3_SAVE_SECONDS must be 0 or 60..300");
        save_seconds=seconds;
    }
    fprintf(stderr,"periodic save seconds %u\n",save_seconds ? save_seconds : 300);
    _putenv_s("D3_PLAYER",session.string().c_str());
    _putenv_s("D3_WORLD","1");
    port=getenv("D3_PORT") ? std::stoul(getenv("D3_PORT")) : 28013;
    if (port>65535) throw std::runtime_error("invalid port");
    play_time.start();
    if (getenv("D3_HEARTBEATS")) {
        heartbeat_file=fopen("heartbeat.log","w");
        if (!heartbeat_file) throw std::runtime_error("heartbeat log");
    }
    start_watch();
    SetConsoleCtrlHandler(stop_console,TRUE);
    std::thread([]{
        char line[80];
        while (fgets(line,sizeof(line),stdin))
            if (!strncmp(line,"quit",4)) break;
        quitting=true;
    }).detach();
    static ppu_context state{};
    boot_cpu=&state;
    state.vrsave=0xffffffff;
    cold_boot(state,elf.string().c_str(),archives.string().c_str());
    return 2;
}

int main(int argc,char** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(fault);
    if ((argc==4 || argc==5) && argv[1][0]!='-') {
        try { return play_server(argc,argv); }
        catch (const std::exception& e) { fprintf(stderr,"server: %s\n",e.what()); if (play_time.on) fault_report("server exception",0); ExitProcess(2); }
    }
    if (argc==2 && !strcmp(argv[1],"--cold-test")) {
        if (start_index(~0u)!=0 || start_index(3)!=3) return 1;
        if (int rc=cold_test()) return rc;
        WorldWait wait;
        if (wait.stalled(0,0) || wait.stalled(1,1)) return 7;
        for (unsigned pass=3;pass<1002;pass++) if (wait.stalled(1,pass)) return 8;
        if (!wait.stalled(1,1002)) return 9;
        // connected, playing, left, saved, joined, passes since leaving
        if (quit_state(false,false,false,false,false,0)!=Quit::Saved ||         // nobody came
            quit_state(true,false,false,false,false,900)!=Quit::Wait ||
            quit_state(false,true,true,true,true,900)!=Quit::Wait ||
            quit_state(false,false,true,true,true,0)!=Quit::Saved ||
            quit_state(false,false,true,false,false,299)!=Quit::Wait ||         // left while loading
            quit_state(false,false,true,false,false,300)!=Quit::NothingToSave ||
            quit_state(false,false,true,false,true,300)!=Quit::SaveMissing) return 10;
        play_time.start();
        auto t=test_clock.tick(), base=counter.next();
        sleep_to_deadline(play_time.us()+2000);
        if (test_clock.tick()<t+2000 || counter.next()<base+159600 || counter.reads) return 6;
        for (unsigned i=1;i<=100;i++) ticks.finish(i,"test");
        return ticks.rank(50)!=50 || ticks.rank(95)!=95 || ticks.rank(99)!=99;
    }
    if (argc==4 && !strcmp(argv[1],"--cold")) {
        ppu_context state{};
        state.vrsave=0xffffffff;
        cold_boot(state,argv[2],argv[3]);
        return 2;
    }
    fixture = argc==2 && !strcmp(argv[1],"--fixture");
    if (argc==6 && !strcmp(argv[4],"--test-counter") &&
        (!strcmp(argv[5],"1") || !strcmp(argv[5],"2"))) {
        counter.mode=argv[5][0]-'0';
        argc-=2;
    }
    if (argc==4 && !strcmp(argv[1],"--services") && !strcmp(argv[2],"--test-clock")
        && (!strcmp(argv[3],"A") || !strcmp(argv[3],"B"))) test_clock.mode=argv[3][0];
    model=test_clock.mode || (argc==2 && !strcmp(argv[1],"--services"));
    rows=model || (argc==2 && !strcmp(argv[1],"--rows"));
    if (argc!=1 && !fixture && !rows)
        blocked("usage: replay [--fixture|--rows|--services [--test-clock A|B [--test-counter 1|2]]]",0,0);
    if (function_table_count!=32643) blocked("unexpected function table",0,function_table_count);
    ppu_context c{};
    // PPUThread.h (71727479) initializes SPR 256 to all ones.
    // This image's only writer restores a saved context. See inputs.md.
    c.vrsave=0xffffffff;
    unsigned pc;
    registers(fopen("regs.bin","rb"),c,pc,false);
    vm_base=(uint8_t*)VirtualAlloc(nullptr,1ull<<32,MEM_RESERVE,PAGE_NOACCESS);
    if (!vm_base) blocked("reserve",pc,0);
    std::ifstream map("map.txt");
    FILE* input=fopen("memory.bin","rb");
    unsigned a,n,flags;
    uint64_t end=0;
    while (map>>std::hex>>a) {
        if (!(map>>n>>flags) || !n || a<end || ((n|a)&4095) ||
            (end=uint64_t(a)+n)>(1ull<<32) || !input ||
            !VirtualAlloc(vm_base+a,n,MEM_COMMIT,PAGE_READWRITE) ||
            fread(vm_base+a,1,n,input)!=n) blocked("bad map/memory",pc,a);
        DWORD old;
        const DWORD perm=(flags&2) ? PAGE_READWRITE : (flags&1) ? PAGE_READONLY : PAGE_NOACCESS;
        if (flags>255 || (flags&3)==2 || !VirtualProtect(vm_base+a,n,perm,&old))
            blocked("unsupported page flags",a,flags);
        regions.emplace_back(a,n);
    }
    if (regions.empty() || !map.eof() || getc(input)!=EOF) blocked("map/memory size",pc,0);
    fclose(input);
    if (model) {
        std::ifstream thread("threads.txt");
        std::string line;
        unsigned event_pc=0;
        while (std::getline(thread,line)) {
            std::istringstream in(line);
            std::string kind;
            unsigned id,addr,owner;
            in>>kind>>std::hex;
            if (kind=="stop" && !(in>>service.tid>>event_pc)) blocked("invalid thread",pc,0);
            if (counter.mode) {
                kernel.tid=service.tid;
                try { kernel.record(kind,in); }
                catch (const std::runtime_error&) { blocked("invalid thread record",pc,0); }
            }
            if (kind=="lwmutex") {
                if (!(in>>id>>addr>>owner)) blocked("invalid mutex record",pc,0);
                try { service.add(addr,id); }
                catch (const std::runtime_error& err) { blocked(err.what(),pc,addr); }
            }
        }
        if ((pc!=0x683b10 && pc!=0x683b58) || pc!=event_pc || (service.tid>>24)!=1)
            blocked("requires walk and thread",pc,service.tid);
    }
    if (pc==0x683b10 || pc==0x683b58) {
        c.lr=pc+4;
        pc=0x454cc0;
    }
    auto stop=c.lr;
    dispatch(&c,pc);
    if (locked) blocked("unbalanced fixture mutex",pc,0);
    if (c.lr!=stop) blocked("unexpected LR",pc,c.lr);
    pc=c.lr;
    model=false;
    save_memory();
    registers(fopen("after.regs","wb"),c,pc,true);
}
extern "C" int ppu_stwcx32(uint64_t a, uint32_t expected, uint32_t value) {
    if (vm_read32(a)!=expected) return 0;
    vm_write32(a,value);
    return 1;
}
