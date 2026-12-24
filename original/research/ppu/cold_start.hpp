#include <algorithm>
// Private host only. The compiled function table is specific to one ELF.
#include <bcrypt.h>
#pragma comment(lib,"bcrypt.lib")
namespace test_console {
#define TEST_VALUE(name, value) constexpr unsigned name = value;
#include "test_console.inc"
#undef TEST_VALUE
}
static bool cold;
static constexpr unsigned cold_tid=test_console::thread_id,
    cold_tls=test_console::tls_base, cold_stack=test_console::stack_base;
static unsigned cold_used;

struct Schedule {
    std::vector<unsigned> order;
    std::map<unsigned,std::string> waiting;
    unsigned current;
    Schedule(unsigned id): order{id}, current(id) {}
    unsigned block(std::string reason) {
        if (!reason.empty()) waiting[current]=reason;
        size_t i=0;
        while (order.at(i)!=current) ++i;
        for (size_t j=1;j<=order.size();++j) {
            unsigned id=order[(i+j)%order.size()];
            if (!waiting.contains(id)) return current=id;
        }
        for (auto& [id,why]:waiting) fprintf(stderr,"wait %08x %s\n",id,why.c_str());
        blocked("all waiting",current,0);
        return 0;
    }
};
static Schedule schedule(cold_tid);
struct Worker {
    ppu_context state{};
    unsigned pc, priority, base, size;
};
static std::map<unsigned,Worker> workers;
static unsigned main_priority;

static unsigned io_base, io_size, io_next;
extern "C" bool cold_cut(void* state,unsigned pc) {
    if (!cold) return false;
    if (pc==test_console::cut_pad) {
        auto& c=*static_cast<ppu_context*>(state);
        CUT_LOG("cut %08x %08x\n",pc,unsigned(c.lr-4));
        for (unsigned i=0;i<0x568;i++) guarded.insert(0xf12a20+i);
        for (unsigned i=0;i<4;i++) guarded.insert(0xf0fc5c+i);
        c.gpr[3]=1;
        return true;
    }
    if (pc!=test_console::cut_gcm) return false;
    auto& c=*static_cast<ppu_context*>(state);
    io_base=c.gpr[5]; io_next=io_size=c.gpr[4];
    CUT_LOG("cut %08x %08x\n",pc,unsigned(c.lr-4));
    for (unsigned i=0;i<4;i++) guarded.insert(0x1004800+i);
    c.gpr[3]=0;
    return true;
}

static unsigned user_memory(unsigned op,uint64_t size,uint64_t flags,unsigned out) {
    if (op==349) {
        for (auto it=regions.begin();it!=regions.end();++it) {
            auto [a,n]=*it;
            if (a==size && a>=test_console::heap && a<test_console::video_base) {
                if (!VirtualFree(vm_base+a,n,MEM_DECOMMIT)) blocked("free",a,n);
                cold_used-=n;
                regions.erase(it);
                return 0;
            }
        }
        return 0x80010002;
    }
    unsigned align=flags==0x200 ? 65536 : (!flags || flags==0x400 ? 1048576 : 0);
    if (!size || (align && size%align)) return 0x80010010;
    if (!align) return 0x80010002;
    if (size>test_console::user_total-cold_used) return 0x80010004;
    // LV2 releases the allocation on a null result pointer.
    if (!out) return 0x8001000d;
    unsigned base=test_console::heap;
    auto sorted=regions;
    std::sort(sorted.begin(),sorted.end());
    for (auto [a,n]:sorted) {
        if (base+size<=a) break;
        if (a+n>base) base=(a+n+align-1)&-align;
    }
    if (!VirtualAlloc(vm_base+base,size,MEM_COMMIT,PAGE_READWRITE))
        blocked("allocation",base,size);
    regions.emplace_back(base,size);
    cold_used+=size;
    vm_write32(out,base);
    TRACE("test allocate %08x %08x\n",unsigned(size),base);
    return 0;
}

static void test_switches();
static int cold_test() {
    vm_base=(uint8_t*)VirtualAlloc(nullptr,1ull<<32,MEM_RESERVE,PAGE_NOACCESS);
    if (!vm_base || !VirtualAlloc(vm_base,8192,MEM_COMMIT,PAGE_READWRITE)) return 1;
    test_switches();
    guarded={4096,4097,4098,4099};
    vm_write16(4097,123);
    if (vm_read16(4097)!=123 || guard_access(4094,4,false) || guard_access(4099,1,false)) return 2;
    direct_access(4096,0,false);
    direct_access(4096,3,true);
    if (!guard_access(4096,3,false) || guard_access(4099,1,false)) return 5;
    // A clean first page must not hide guards in the middle or at
    // the end. A partial store clears only the bytes it reaches.
    guarded={0x5fff,0x8000,0x8001};
    if (guard_access(0x3000,0x6000,false) || !guard_access(0x3000,0x2fff,false)) return 6;
    if (!guard_access(0x3000,0x5001,true) || !guard_access(0x3000,0x5001,false) ||
        guard_access(0x3000,0x5002,false)) return 7;
    if (!guard_access(0x3000,0x6000,true) || !guarded.empty()) return 8;
    if (user_memory(348,1,0,256)!=0x80010010 ||
        user_memory(348,65536,512,0)!=0x8001000d ||
        user_memory(348,65536,1,256)!=0x80010002 ||
        user_memory(348,0x10000000,0,256)!=0x80010004 ||
        user_memory(348,65536,512,256) || user_memory(348,1048576,0,260) ||
        user_memory(349,vm_read32(256),0,0) ||
        user_memory(349,vm_read32(256),0,0)!=0x80010002 || cold_used!=1048576) return 3;
    return 0;
}

static void cold_stop(ppu_context& c, unsigned pc) {
    if (play_time.on) blocked("unexpected stop",pc,c.lr);
    if (c.vrsave!=0xffffffff) blocked("unexpected VRSAVE",pc,c.vrsave);
    registers(fopen("after.regs","wb"),c,pc,true);
    save_memory();
    exit(2);
}

static std::string sfo_path, archive_dir, game_dir, scratch, cache_root;
static bool cache_name(const std::string& leaf) {
    return leaf=="CacheCommon.cpk" || leaf=="enGB_CacheCommon.cpk" ||
           leaf=="CacheAct1.cpk" || leaf=="CacheAct2.cpk" ||
           leaf=="CacheAct3.cpk" || leaf=="CacheAct4.cpk";
}

static std::string archive_path(unsigned addr,const char* action="stat") {
    std::string guest;
    for (unsigned i=0;i<256 && vm_read8(addr+i);i++) guest+=char(vm_read8(addr+i));
    std::string prefix="/dev_bdvd/PS3_GAME/USRDIR/CPKs/";
    TRACE("%s %s\n",action,guest.c_str());
    static const bool log_paths=play_time.on && getenv("D3_ARCHIVE_LOG");
    if (log_paths && guest.ends_with(".cpk")) fprintf(stderr,"%s %s\n",action,guest.c_str());
    if (!cache_root.empty() && guest.starts_with("/dev_hdd1/")) {
        auto leaf=guest.substr(10);
        if (!cache_name(leaf))
            blocked("cache path",addr,0);
        return cache_root+"/"+leaf;
    }
    if (guest=="/dev_hdd1" && test_console::empty_cache) return guest;
    if (guest=="/dev_bdvd/PS3_GAME/USRDIR") return archive_dir+"/..";
    if (guest=="/dev_bdvd/PS3_GAME/USRDIR/CPKs") return archive_dir;
    if (!scratch.empty() && guest==game_dir+"/ICON0.PNG") return scratch+"/ICON0.PNG";
    if (guest.starts_with("/dev_hdd0/game/") && guest.find("..")==std::string::npos)
        return {}; // Empty game data mount
    if (!guest.starts_with(prefix)) {
        auto root=prefix.substr(0,prefix.size()-5);
        if (!guest.starts_with(root)) blocked("archive path",addr,0);
        auto leaf=guest.substr(root.size());
        if (leaf=="D3Prefs.txt") return archive_dir+"/../"+leaf;
        for (unsigned char ch:leaf) if (!isalnum(ch) && ch!='_') blocked("leaf",addr,0);
        return archive_dir+"/../"+leaf;
    }
    auto name=guest.substr(prefix.size());
    for (char ch:name.substr(0,name.ends_with(".cpk") ? name.size()-4 : name.size()))
        if (!isalnum((unsigned char)ch) && ch!='_') blocked("archive name",addr,0);
    for (int act=1;act<=4;++act) {
        auto leaf="Act"+std::to_string(act)+".cpk";
        if (_stricmp(name.c_str(),leaf.c_str())) continue;
        auto path=std::filesystem::is_directory(optional_act) ? optional_act+"/"+leaf :
                  act==1 ? optional_act : "";
        return std::filesystem::is_regular_file(path) ? path : "";
    }
    return archive_dir+"/"+name;
}
static uint64_t seconds(FILETIME f) {
    return ((uint64_t(f.dwHighDateTime)<<32)|f.dwLowDateTime)/10000000-11644473600ull;
}

static std::string title_id() {
    std::ifstream file(sfo_path,std::ios::binary);
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(file)),{});
    auto le=[&](size_t off,unsigned width=4) {
        size_t v=0;
        while (width) v=v*256+data.at(off+--width);
        return v;
    };
    if (le(0)!=0x46535000) blocked("invalid SFO",0,0);
    for (size_t i=0;i<le(16);i++) {
        size_t entry=20+16*i, key=le(8)+le(entry,2);
        if (key+9<=data.size() && !memcmp(data.data()+key,"TITLE_ID",9) &&
            le(entry+2,2)==0x204) {
            size_t start=le(12)+le(entry+12), n=le(entry+4);
            if (n<=le(entry+8) && start+n<=data.size())
                return std::string((char*)data.data()+start,n).c_str();
        }
    }
    blocked("missing title",0,0);
    return {};
}
static bool takeover;
static void wait_flag(unsigned id,uint64_t timeout=0,bool semaphore=false);
static std::map<unsigned,std::vector<unsigned>> lock_wait;
static void cold_import(ppu_context& c,unsigned nid) {
    TRACE("import %08x %08x\n",unsigned(c.lr-4),nid);
    static std::map<unsigned,std::pair<unsigned,unsigned>> callbacks;
    static std::set<unsigned> modules;
    unsigned a=c.gpr[3], b=c.gpr[4], arg=c.gpr[5];
    static std::set<unsigned> attached_flags, active_guards;
    static std::map<unsigned,unsigned> directories;
    static std::map<unsigned,std::string> paths_by_fd;

    static std::map<unsigned,std::string> titles;
    auto paths=[](unsigned x,unsigned y,std::string dir) {
        for (unsigned i=0;i<=dir.size();i++) vm_write8(x+i,dir[i]);
        dir+="/USRDIR";
        for (unsigned i=0;i<=dir.size();i++) vm_write8(y+i,dir[i]);
    };
    static std::set<unsigned> network;
    if (test_clock.accepts(nid,a)) {
        TRACE("test clock %08x %08x\n",nid,a);
        vm_write64(c.gpr[1]+40,c.gpr[2]);
        test_clock.apply(nid,a,c.gpr[4],c.gpr[5]);
        c.gpr[3]=0;
        return;
    }
    switch (nid) {
    case 0x24a1ea07: {
        if (!test_console::worker_stack || c.gpr[8]>1) goto unknown;
        unsigned index=workers.size(), tid=cold_tid+1+index;
        unsigned base=test_console::worker_stack+index*0x100000;
        unsigned size=(c.gpr[7]+4095)&~4095u;
        if (!size) size=4096;
        if (size>=0x100000 || !VirtualAlloc(vm_base+base,size,MEM_COMMIT,PAGE_READWRITE))
            blocked("worker stack",base,size);
        regions.emplace_back(base,size);
        cold_used+=size;
        unsigned tls=cold_tls+0x60+(index+1)*0x1fc;
        vm_write64(tls,vm_read64(0xe8e6c4));
        auto& w=workers[tid];
        w.base=base; w.size=size;
        w.priority=c.gpr[6];
        w.pc=vm_read32(b);
        w.state.gpr[1]=base+size-112;
        w.state.gpr[2]=vm_read32(b+4);
        w.state.gpr[3]=c.gpr[5];
        w.state.gpr[13]=tls+0x7000;
        w.state.vscr=65536;
        w.state.vrsave=0xffffffff;
        schedule.order.push_back(tid);
        TRACE("test create %08x %08x %08x %08x\n",tid,w.pc,base,size);
        vm_write64(a,tid);
        c.gpr[3]=0;
        break;
    }
    case 0x1e7bff94: {
        if (!test_console::empty_cache) goto unknown;
        auto local="cache-"+std::to_string(GetCurrentProcessId());
        if (!CreateDirectoryA(local.c_str(),nullptr)) blocked("cache",a,0);
        cache_root=local;
        TRACE("test empty cache\n");
        for (char ch:"/dev_hdd1") vm_write8(32+a++,ch);
        c.gpr[3]=0;
        break;
    }
    case 0x0d5b4a14:
    case 0xecdcf2ab:
    case 0x718bf5f8:
    case 0x4d5ff8e2:
    case 0xa397d042:
    case 0x2cb51f0d: {
        static std::map<unsigned,std::fstream> files;
        if (!test_console::disc_read) goto unknown;
        unsigned out=c.gpr[6];
        if (nid==0x718bf5f8) {
            auto path=archive_path(a,"open");
            bool cache=!cache_root.empty() && path.starts_with(cache_root+"/");
            if (cache) TRACE("test cache open %x\n",b);
            if (cache && b && b!=2 && b!=0x242 && b!=0x241 && b!=0x42) goto unknown;
            if (!cache && b && (b!=0x241 || scratch.empty() || path!=scratch+"/ICON0.PNG")) goto unknown;
            unsigned fd=3;
            while (files.contains(fd) || directories.contains(fd)) ++fd;
            auto& file=files[fd];
            if (cache && b==0x42) std::ofstream(path,std::ios::app|std::ios::binary);
            auto access=(b&3)==2 ? std::ios::in|std::ios::out : b ? std::ios::out : std::ios::in;
            if (b&512) access|=std::ios::trunc;
            file.open(path,std::ios::binary|access);
            if (!file) {
                files.erase(fd);
                if (!path.empty() && errno!=ENOENT) blocked("disc open",a,errno);
                c.gpr[3]=int32_t(0x80010006);
                break;
            }
            paths_by_fd[fd]=path; open_files=files.size();
            vm_write32(arg,fd);
        } else if (nid==0x2cb51f0d) { files.erase(a); paths_by_fd.erase(a); open_files=files.size(); }
        else if (nid==0xecdcf2ab) {
            auto& file=files.at(a);
            if ((paths_by_fd.at(a)!=scratch+"/ICON0.PNG" &&
                 (cache_root.empty() || !paths_by_fd.at(a).starts_with(cache_root+"/"))) ||
                !guard_access(b,arg,false)) blocked("scratch write",a,b);
            file.write((char*)vm_base+b,arg);
            if (!file) blocked("write",a,b);
            TRACE("write %u %08x %u\n",a,b,arg);
            if (out) vm_write64(out,arg);
        }
        else if (nid==0xa397d042) {
            auto& file=files.at(a);
            file.clear();
            file.seekg(int64_t(c.gpr[4]),arg==0 ? std::ios::beg : arg==1 ? std::ios::cur : std::ios::end);
            if (!file) blocked("seek",a,b);
            uint64_t pos=file.tellg();
            TRACE("seek %u %llu\n",a,pos);
            vm_write64(out,pos);
        } else {
            auto& file=files.at(a);
            std::streampos pos{};
            if (nid==0x0d5b4a14) {
                file.clear();
                pos=file.tellg();
                file.seekg(c.gpr[4]);
                if (!file) blocked("offset",a,b);
                TRACE("offset %llu\n",c.gpr[4]);
                b=arg; arg=c.gpr[6]; out=c.gpr[7];
            }
            file.read((char*)vm_base+b,arg);
            if (file.bad()) blocked("read",a,b);
            unsigned count=file.gcount();
            if (nid==0x0d5b4a14) { file.clear(); file.seekg(pos); }
            guard_access(b,count,true);
            TRACE("read %u %08x %u\n",a,b,count);
            if (out) vm_write64(out,count);
        }
        c.gpr[3]=0;
        break;
    }
    case 0xff42dcc3:
        if (!directories.erase(a)) goto unknown;
        c.gpr[3]=0;
        break;
    case 0x5c74903d: {
        auto& index=directories.at(a);
        vm_write8(b,1);
        vm_write8(b+1,index ? 2 : 1);
        for (int i=0;i<256;i++) vm_write8(b+2+i,i<1+int(index!=0) ? '.' : 0);
        vm_write64(arg,index++<2 ? 258 : 0);
        c.gpr[3]=0;
        break;
    }
    case 0x3f61245c: {
        auto path=archive_path(a,"opendir");
        if (path=="/dev_hdd1") {
            unsigned fd=3;
            while (directories.contains(fd) || paths_by_fd.contains(fd)) ++fd;
            directories[fd]=0;
            vm_write32(b,fd);
            c.gpr[3]=0;
            break;
        }
        if (!path.empty() && (GetFileAttributesA(path.c_str())!=INVALID_FILE_ATTRIBUTES ||
            GetLastError()!=ERROR_FILE_NOT_FOUND)) goto unknown;
        c.gpr[3]=int32_t(0x80010006);
        break;
    }
    case 0xef3efa34:
    case 0x7de6dced: {
        if (!test_console::disc_stat) goto unknown;
        auto file=nid==0xef3efa34 ? paths_by_fd.at(a) : archive_path(a);
        WIN32_FILE_ATTRIBUTE_DATA info{};
        if (file.empty() || !GetFileAttributesExA(file.c_str(),GetFileExInfoStandard,&info)) {
            if (!file.empty() && GetLastError()!=ERROR_FILE_NOT_FOUND) blocked("stat",a,GetLastError());
            c.gpr[3]=int32_t(0x80010006);
            break;
        }
        bool cache=!cache_root.empty() && file.starts_with(cache_root+"/");
        if (cache || (!scratch.empty() && file==scratch+"/ICON0.PNG")) {
            TRACE("test scratch time %u\n",test_console::scratch_time);
            vm_write32(b,0100666);
            vm_write64(b+4,cache ? ~0ull : 0);
            for (unsigned i=12;i<=28;i+=8) vm_write64(b+i,test_console::scratch_time);
            vm_write64(b+36,(uint64_t(info.nFileSizeHigh)<<32)|info.nFileSizeLow);
            vm_write64(b+44,cache ? 32768 : 4096);
            c.gpr[3]=0;
            break;
        }
        bool folder=info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY;
        vm_write32(b,folder ? 040555 : 0100444);
        vm_write64(b+4,~0ull);
        auto key="D3_ATIME_"+file.substr(file.find_last_of("/\\")+1);
        const char* atime=getenv(key.c_str());
        vm_write64(b+12,atime ? strtoull(atime,nullptr,10) : seconds(info.ftLastAccessTime));
        vm_write64(b+20,seconds(info.ftLastWriteTime));
        vm_write64(b+28,seconds(info.ftCreationTime));
        vm_write64(b+36,folder ? 2048 : (uint64_t(info.nFileSizeHigh)<<32)|info.nFileSizeLow);
        vm_write64(b+44,2048);
        c.gpr[3]=0;
        break;
    }
    case 0xc2d8cf95: {
        using namespace std::chrono;
        c.gpr[3]=weekday{sys_days{year{int(a)}/month{b}/day{arg}}}.c_encoding();
        break;
    }
    case 0x139a9e9b:
    case 0xbd5a59fc:
        if (!test_console::network || !network.insert(nid).second) goto unknown;
        TRACE("test network %08x\n",nid);
        c.gpr[3]=0;
        break;
    case 0xdb9819f3:
        if (!test_console::game_folder || a!=3) goto unknown;
        game_dir="/dev_hdd0/game/";
        for (unsigned i=0;i<10 && vm_read8(b+i);i++) game_dir+=char(vm_read8(b+i));
        vm_write32(arg,test_console::free_kb);
        vm_write64(arg+4,0);
        TRACE("test game data absent\n");
        c.gpr[3]=2;
        break;
    case 0x42a2e133: {
        if (!test_console::game_folder || game_dir.empty()) goto unknown;
        auto local="game-"+std::to_string(GetCurrentProcessId());
        if (!CreateDirectoryA(local.c_str(),nullptr) ||
            !CreateDirectoryA((local+"/USRDIR").c_str(),nullptr)) blocked("scratch",a,b);
        scratch=local;
        paths(b,arg,"/dev_hdd0/game/_GDATA_"+std::to_string(test_console::game_folder));
        TRACE("test create game data\n");
        c.gpr[3]=0;
        break;
    }
    case 0xdaa5cd20:
        if (!test_console::game_folder || game_dir.empty()) goto unknown;
        titles[a].clear();
        for (unsigned i=0;i<128 && vm_read8(b+i);i++) titles[a]+=char(vm_read8(b+i));
        TRACE("test game title %u\n",a);
        c.gpr[3]=0;
        break;
    case 0x70acec67: {
        if (!test_console::disc) goto unknown;
        if (!game_dir.empty()) {
            paths(a,b,game_dir);
            TRACE("test permit game data\n");
            c.gpr[3]=0;
            break;
        }
        TRACE("test permit disc\n");
        for (char ch:"/dev_bdvd/PS3_GAME") vm_write8(a++,ch);
        for (char ch:"/dev_bdvd/PS3_GAME/USRDIR") vm_write8(b++,ch);
        c.gpr[3]=0;
        break;
    }
    case 0xf52639ea:
        if (!test_console::disc) goto unknown;
        TRACE("test disc\n");
        vm_write32(a,test_console::disc);
        vm_write32(b,0);
        vm_write32(arg,test_console::free_kb);
        vm_write32(arg+4,0xffffffff);
        vm_write32(arg+8,test_console::system_kb);
        c.gpr[3]=0;
        break;
    case 0x3a5d726a: {
        if (!test_console::disc || a!=100 || !arg) goto unknown;
        auto title=title_id().substr(0,arg-1);
        TRACE("disc TITLE_ID\n");
        for (unsigned i=0;i<=title.size();i++) vm_write8(b+i,title[i]);
        c.gpr[3]=0;
        break;
    }
    case 0xcdc6aefd: {
        if (!test_console::empty_save || a!=1 || b!=test_console::local_user ||
            c.gpr[6] || (vm_read32(c.gpr[8])!=0xb65ff4 && vm_read32(c.gpr[8])!=0x36b24)) goto unknown;
        TRACE("test empty save %08x\n",unsigned(c.gpr[8]));
        auto cb=c;
        unsigned sp=c.gpr[1]-0x900, result=sp+128, stat=sp+160;
        for (unsigned i=result;i<sp+0x900;i+=4) vm_write32(i,0);
        vm_write32(result+16,vm_read64(c.gpr[1]+112));
        vm_write32(stat,test_console::free_kb);
        vm_write32(stat+4,1);
        vm_write32(stat+0x658,test_console::save_system_kb);
        for (unsigned i=0;i<32 && vm_read8(arg+i);i++) vm_write8(stat+32+i,vm_read8(arg+i));
        cb.gpr[1]=sp;
        cb.gpr[2]=vm_read32(c.gpr[8]+4);
        cb.gpr[3]=result;
        cb.gpr[4]=stat;
        cb.gpr[5]=sp+0x800;
        dispatch(&cb,vm_read32(c.gpr[8]));
        if (vm_read32(result)!=unsigned(-4)) blocked("save callback",result,vm_read32(result));
        c.gpr[3]=int32_t(0x8002b401);
        break;
    }
    case 0x45f8f3aa:
    case 0xf9732ac8:
    case 0x2b761140:
    case 0x0ce13c6b:
    case 0xbd28fdbf:
    case 0xe7dcd3b4:
    case 0xbcc09fe7: {
        if (!test_console::psn_setup) goto unknown;
        TRACE("test profile %08x\n",nid);
        if (nid==0x45f8f3aa) {
            if (!callbacks.contains(0xbd28fdbf) || vm_read32(a+12)!=1 || !b || c.gpr[6]) goto unknown;
            callbacks[nid]={b,arg};
        } else if (nid==0xf9732ac8) {
            if (!callbacks.contains(0x45f8f3aa) || b) goto unknown;
            callbacks[nid]={vm_read32(a),vm_read32(a+4)};
        } else if (nid==0x2b761140) {
            if (a && a!=test_console::local_user) goto unknown;
            vm_write32(b,test_console::local_user);
            auto user="User "+std::to_string(test_console::local_user);
            for (unsigned i=0;i<=user.size();i++) vm_write8(b+4+i,user[i]);
        } else {
            if (nid==0x0ce13c6b) vm_write32(arg,test_console::handler);
            callbacks[nid]=nid==0xbcc09fe7 ? std::pair{b,arg} : std::pair{a,b};
        }
        c.gpr[3]=0;
        break;
    }
    case 0xdabbc2c0:
        for (char ch:"127.0.0.1") if (vm_read8(a++)!=ch) goto unknown;
        c.gpr[3]=0x7f000001;
        break;
    case 0x1e585b5d:
    case 0x6005cde1:
        if (!test_console::disconnected || (nid==0x1e585b5d && a!=16)) goto unknown;
        c.gpr[3]=nid==0x1e585b5d ? uint64_t(int32_t(test_console::disconnected)) : c.gpr[13]-0x7004;
        TRACE("test offline %llx\n",c.gpr[3]);
        break;
    case 0x39567781:
        if (!test_console::trophy_unavailable) goto unknown;
        TRACE("test trophies unavailable\n");
        c.gpr[3]=int32_t(test_console::trophy_unavailable);
        break;
    case 0xd5d0b256:
    case 0x373523d4: {
        static std::set<unsigned> completed;
        if (nid==0x373523d4) {
            if (!completed.erase(a) || arg!=1 || vm_read16(b)!=1) goto unknown;
            TRACE("replacement complete\n");
        } else {
            if ((c.lr-4!=test_console::unpack_job && c.lr-4!=test_console::unpack_cached)) goto unknown;
            unsigned obj=c.gpr[c.lr-4==test_console::unpack_job ? 29 : 27], desc=vm_read32(obj+60), flag=vm_read32(obj+52);
            if (!attached_flags.contains(flag) || !active_guards.contains(a) || completed.contains(flag))
                blocked("inactive archive chain",a,flag);
            if (vm_read32(obj+56)!=a) blocked("guard mismatch",obj,a);
            auto slot=[&](unsigned i) { return unsigned(vm_read64(desc+48+i*8)); };
            unsigned src=slot(0), n=slot(1), pos=slot(2);
            if (!n || n>16384 || !guard_access(src,n,false)) blocked("job input",src,n);
            auto pipe=[](bool send,void* buf,unsigned size) {
                auto p=static_cast<unsigned char*>(buf);
                while (size) {
                    DWORD done=0;
                    BOOL ok=send ? WriteFile(GetStdHandle(STD_OUTPUT_HANDLE),p,size,&done,nullptr)
                                 : ReadFile(GetStdHandle(STD_INPUT_HANDLE),p,size,&done,nullptr);
                    if (!ok || !done) blocked("archive helper",size,0);
                    p+=done;
                    size-=done;
                }
            };
            // CacheAct2 sector 1337 ends in an empty flagged header.
            // Only strip a final header at a verified block boundary.
            unsigned packed=n;
            if (n>=12 && !vm_read32(src+n-6) && vm_read16(src+n-2)==0x8000) {
                unsigned at=0;
                while (at+6<n-6) {
                    unsigned size=vm_read16(src+at+4)&0x7fff;
                    if (!size) break;
                    at+=6+size;
                }
                if (at==n-6) {
                    packed=at;
                    if (play_time.on) fprintf(stderr,"replacement empty archive trailer %08x\n",src);
                }
            }
            if (auto error=unpacker->run(vm_base+src,packed)) blocked(error,src,n);
            unsigned result[]={unsigned(unpacker->size()),unsigned(unpacker->blocks())};
            auto output=unpacker->data();
            if (!play_time.on) {
                pipe(true,&n,4);
                pipe(true,vm_base+src,n);
                unsigned check[2];
                pipe(false,check,8);
                if (result[0]!=check[0] || result[1]!=check[1]) blocked("unpack length",src,n);
                std::vector<unsigned char> expected(check[0]);
                pipe(false,expected.data(),check[0]);
                if (memcmp(expected.data(),output,check[0])) blocked("unpack bytes",src,n);
            }
            TRACE("replacement %08x %u %u %u\n",src,n,result[0],result[1]);
            for (unsigned i=3;i<=7;i+=2) {
                unsigned size=slot(i), dst=slot(i+1);
                if (pos>result[0] || size>result[0]-pos) {
                    fprintf(stderr,"span %u pos %u size %u\n",i,pos,size);
                    blocked("short output",dst,size);
                }
                if (size) {
                    memcpy(vm_base+dst,output+pos,size);
                    guard_access(dst,size,true);
                    pos+=size;
                }
            }
            vm_write8(slot(9),1);
            completed.insert(flag);
        }
        c.gpr[3]=0;
        break;
    }
    case 0x3548f483:
    case 0x303c19cd:
    case 0x5ef96465:
    case 0x87630976:
    case 0x68aaeba9:
    case 0xf31731bb: {
        if (!test_console::guarded_chain) goto unknown;
        static std::map<unsigned,unsigned> entries, guards, flags;
        auto& r=c.gpr;
        unsigned sp=r[1];
        TRACE("test chain %08x %08x %08x\n",nid,a,b);
        if (nid==0x3548f483) {
            vm_write32(arg,a);
            vm_write32(arg+4,b);
            vm_write32(arg+8,r[6]);
            vm_write16(arg+12,r[7]);
            vm_write16(arg+14,r[8]);
            vm_write64(arg+16,vm_read64(r[9]));
            vm_write32(arg+24,r[10]);
            vm_write8(arg+28,vm_read64(sp+112));
            vm_write32(arg+32,vm_read64(sp+120));
            vm_write32(arg+36,vm_read64(sp+128));
            vm_write8(arg+40,vm_read64(sp+136));
            vm_write32(arg+44,vm_read64(sp+144));
            vm_write32(arg+48,vm_read64(sp+152));
            vm_write64(arg+52,0);
            vm_write8(arg+60,0);
        } else if (nid==0x303c19cd) {
            entries[b]=vm_read32(arg+8);
            for (unsigned i=0;i<256;i++) guarded.insert(b+i);
        } else if (nid==0x5ef96465) {
            flags[arg]=0;
            for (unsigned i=0;i<128;i++) guarded.insert(arg+i);
        } else if (nid==0x87630976) {
            flags.at(a)=1;
            attached_flags.insert(a);
        }
        else if (nid==0x68aaeba9) {
            if (arg!=1 || r[6] || r[7]!=1) blocked("job guard",a,b);
            guards[a]=b;
            for (unsigned i=0;i<128;i++) guarded.insert(b+i);
        } else {
            if (vm_read64(entries.at(a))!=(guards.at(a)|15)) blocked("unguarded job",a,b);
            active_guards.insert(guards.at(a));
        }
        r[3]=0;
        break;
    }
    case 0x95180230:
    case 0x1051d134:
    case 0x9dcbcb5d:
    case 0x30aa96c4: {
        if (!test_console::register_spurs) goto unknown;
        TRACE("test spurs %08x %08x\n",nid,a);
        if (nid==0x95180230) {
            for (unsigned i=0;i<512;i+=4) vm_write32(a+i,0);
            for (unsigned i=0;i<5;i++) vm_write32(a+4*i,c.gpr[4+i]);
            vm_write8(a+20,c.gpr[9]);
        } else if (nid==0x1051d134) vm_write32(a+40,vm_read32(a+40)|0x10000000);
        else if (nid==0x9dcbcb5d) {
            if (vm_read32(a+8)!=6 || vm_read8(b)!=1 || arg!=1 || vm_read8(a+20))
                blocked("workload",a,arg);
            vm_write32(a+40,vm_read32(a+40)|0x2000000);
            vm_write64(a+56,vm_read64(b));
            vm_write32(a+64,arg);
            unsigned mask=0;
            for (unsigned i=0;i<6;i++) if (vm_read8(c.gpr[6]+i)) mask|=1<<i;
            vm_write32(a+68,mask);
        } else {
            static std::map<unsigned,std::vector<unsigned char>> contexts;
            contexts[a].assign(vm_base+b,vm_base+b+512);
            for (unsigned i=0;i<8192;i++) guarded.insert(a+i);
        }
        c.gpr[3]=0;
        break;
    }
    case 0x2c847572:
    case 0x96328741:
        if (!test_console::offline_setup) goto unknown;
        callbacks.try_emplace(nid,a,0);
        TRACE("test exit %08x\n",a);
        break;
    case 0x9d98afa0:
        if (!test_console::offline_setup || a>=4) goto unknown;
        callbacks[a]={b,arg};
        TRACE("test callback %u %08x %08x\n",a,b,arg);
        c.gpr[3]=0;
        break;
    case 0x189a74da:
    case 0x63ff6ff9:
    case 0x32267a31:
    case 0x5a59e258:
        if (!test_console::offline_setup) goto unknown;
        if (nid==0x32267a31) {
            modules.insert(a);
            TRACE("test load %04x\n",a);
        }
        c.gpr[3]=nid==0x5a59e258 && !modules.contains(a) ? int32_t(0x80012003) : 0;
        break;
    case 0xa114ec67: {
        unsigned ea=c.gpr[3], size=c.gpr[4];
        if (!size || ((ea|size)&0xfffff) || size>test_console::io_limit-io_next)
            blocked("GCM map",c.lr-4,size);
        vm_write32(c.gpr[5],io_next);
        TRACE("test map %08x %08x %08x\n",ea,size,io_next);
        io_next+=size;
        c.gpr[3]=0;
        break;
    }
    case 0xe315a0b2: {
        using namespace test_console;
        unsigned a=c.gpr[3];
        static bool mapped=false;
        if (!video_size) goto unknown;
        if (!mapped) {
            if (!VirtualAlloc(vm_base+video_base,video_size,MEM_COMMIT,PAGE_READWRITE))
                blocked("local memory",video_base,video_size);
            regions.emplace_back(video_base,video_size);
            TRACE("test local memory %08x %08x\n",video_base,video_size);
            mapped=true;
        }
        TRACE("test configuration %08x\n",a);
        vm_write32(a,video_base);
        vm_write32(a+4,io_base);
        vm_write32(a+8,video_size);
        vm_write32(a+12,io_size);
        vm_write32(a+16,video_memory_hz);
        vm_write32(a+20,video_core_hz);
        break;
    }
    case 0x887572d5: {
        using namespace test_console;
        unsigned out=c.gpr[5];
        if (c.gpr[3] || c.gpr[4] || !out) blocked("display arguments",c.lr-4,nid);
        const char* mode=getenv("D3_TEST_DISPLAY");
        bool full=mode && !strcmp(mode,"1080");
        if (mode && !full && strcmp(mode,"720")) blocked("display mode",c.lr-4,nid);
        TRACE("test display %up %08x\n",full ? 1080u : 720u,out);
        vm_write16(out,(enabled<<8)|rgb);
        vm_write32(out+8,((full ? hd1080 : hd720)<<24)|(progressive<<16)|(conversion<<8)|wide);
        vm_write16(out+14,refresh);
        c.gpr[3]=0;
        break;
    }
    case 0x744680a2: // Already initialized by the loader, void return.
        if (c.gpr[13]!=cold_tls+0x7060) blocked("TLS",c.lr-4,nid);
        break;
    case MutexService::create:
    case MutexService::lock:
    case MutexService::unlock:
        if (nid!=MutexService::create && !vm_read64(c.gpr[3]) &&
            !vm_read64(c.gpr[3]+8) && !vm_read32(c.gpr[3]+16)) {
            c.gpr[3]=int32_t(nid==MutexService::lock ? 0x80010005 : 0x80010009);
            break;
        }
        if (nid==MutexService::create) {
            unsigned addr=c.gpr[3];
            auto old=service.queues.extract(addr);
            c.gpr[3]=int32_t(service.call(nid,addr,c.gpr[4]));
            if (old) service.queues[addr].merge(old.mapped());
        } else if (takeover && nid==MutexService::lock && vm_read32(a)!=service.tid &&
                   vm_read32(a)!=MutexService::free_owner && service.queues.contains(a)) {
            if (b || vm_read32(a+4)!=lock_wait[a].size()) blocked("mutex wait",a,b);
            TRACE("wait mutex %08x %08x\n",a,vm_read32(a));
            lock_wait[a].push_back(service.tid);
            vm_write32(a+4,lock_wait[a].size());
            schedule.waiting[service.tid]="mutex "+std::to_string(a);
            if (workers.contains(service.tid)) workers.at(service.tid).pc=c.lr;
            vm_write64(c.gpr[1]+40,c.gpr[2]);
            wait_flag(0);
            c.gpr[3]=0;
        } else if (takeover && lock_wait.contains(a) && !lock_wait.at(a).empty()) {
            auto& queue=lock_wait.at(a);
            if (vm_read32(a)!=service.tid) blocked("mutex owner",a,service.tid);
            vm_write32(a+4,0);
            c.gpr[3]=int32_t(service.call(nid,a,b));
            if (vm_read32(a)==MutexService::free_owner) {
                TRACE("wake mutex %08x %08x\n",a,queue.front());
                schedule.waiting.erase(queue.front());
                vm_write32(a,queue.front());
                queue.erase(queue.begin());
            }
            vm_write32(a+4,queue.size());
        } else c.gpr[3]=int32_t(service.call(nid,c.gpr[3],c.gpr[4]));
        break;
    case 0x8461e528:
        c.gpr[3]=counter.system_us();
        break;
    case 0x350d454e:
        c.gpr[3]=kernel.call(nid,c.gpr[3],0,test_clock,counter);
        break;
    default:
    unknown:
        // Stop before executing the import stub.
        unsigned site=c.lr-4, branch=vm_read32(site);
        if ((branch&0xfc000003)!=0x48000001) blocked("indirect import",site,nid);
        cold_stop(c,site+(int32_t(branch<<6)>>6 & ~3));
        return;
    }
    vm_write64(c.gpr[1]+40,c.gpr[2]);
}

#define D3_ACCESS(a,n,w) observe(a,n,w)
#include "../game_start/game_start.hpp"
// During 17A5A4 only the upload arguments consume the untouched buffer IDs.
static std::set<unsigned> buffer_slots;
// Both 17A618 and 17B3F4 use the Appearance header + 0x10 as the owner.
static std::map<unsigned,std::set<unsigned>> appearance_slots;
static ppu_context* parked_main;
static unsigned stage=~0u, stage_updates, updates, world_number;
static bool callback;
extern "C" void cold_boundary(void*,unsigned);
#include "player_join.hpp"
#include "script_errors.hpp"

static std::map<unsigned,ScriptJumps> script_threads;
static ScriptJumps& script_chain() { return script_threads[schedule.current]; }

extern "C" jmp_buf& script_save(ScriptJumps::Buffer& b,unsigned guest,unsigned site) {
    return script_chain().save(b,guest,site);
}
extern "C" void script_leave(ScriptJumps::Buffer& b) {
    if (!script_chain().leave(b)) blocked("script handler order",b.site,b.guest);
}
extern "C" void script_check(unsigned guest) {
    auto& chain=script_chain();
    if (chain.accepts(guest)) return;
    char reason[192];
    auto* b=chain.top;
    snprintf(reason,sizeof reason,"script error %s at 926888 buffer %08x active %08x saved at %08x",
        b && b->guest==guest ? "across host callback" : "without matching live handler",
        guest,b ? b->guest : 0,b ? b->site : 0);
    blocked(reason,0xb4db18,guest);
}
extern "C" void script_jump(unsigned guest) {
    static unsigned errors;
    if (play_time.on && errors++<20) fprintf(stderr,"script error %u, back to the protected call\n",errors);
    if (!script_chain().jump(guest)) script_check(guest);
}

// Test only. The outer target is live, but a jump to it would skip
// restoration of host state. Do not modify guest memory or registers.
static void test_script_escape() {
    ScriptJumps::Buffer test;
    if (setjmp(script_save(test,0xfffffffc,0))) blocked("test escaped guard",0,0);
    script_chain().callback([&]{
        script_check(test.guest);
        script_jump(test.guest);
    });
}

extern "C" bool animation_guard(void* state,unsigned pc) {
    if (!takeover) return false;
    auto& c=*static_cast<ppu_context*>(state);
    if (pc==test_console::animation_add) {
        int value=int(c.gpr[3]);
        c.cr=(c.cr & 0x0fffffff) | ((value<0 ? 8u : value ? 4u : 2u) | (c.xer>>31 & 1u))<<28;
        if (value) return false;
    } else if (pc!=test_console::animation_release || !(c.cr & (1u<<25))) return false;
    TRACE("replacement animation guard %08x %08x\n",pc,unsigned(c.gpr[pc==0x47e6dc ? 23 : 26]));
    return true;
}

extern "C" void walk_probe(void*,unsigned);
extern "C" bool world_entry(void* state,unsigned pc) {
    if (cold && pc==test_console::cut_buttons) {
        auto& c=*static_cast<ppu_context*>(state);
        CUT_LOG("cut %08x %08x\n",pc,unsigned(c.lr-4));
        c.gpr[3]=0;
        return true;
    }
    if (!takeover) return false;
    auto& c=*static_cast<ppu_context*>(state);
    // The separate position correction at 7ECAE4 has no walk request.
    if (pc==0x4ebc5c && c.lr==0x7ecae8) walk_probe(state,0x7ecae8);
    if (hero && session_entry(c,pc)) {
        if (pc==0x69c570 && play_time.on && saves_written && std::getenv("D3_TEST_SCRIPT_ESCAPE"))
            test_script_escape();
        return true;
    }
    if (pc==test_console::screen_enabled && guarded.contains(0xec3df8)) {
        CUT_LOG("cut loading screen query %08x\n",unsigned(c.lr-4));
        c.gpr[3]=0;
        return true;
    }
    if ((pc==test_console::index_release && (c.lr==0x17b7cc || c.lr==0x17b7e4)) ||
        (pc==test_console::vertex_release && (c.lr==0x17b7d8 || c.lr==0x17b7f0 || c.lr==0x17b7fc))) {
        // First handle walk. The CPU lists are freed immediately afterwards.
        if (c.lr==0x17b7cc) {
            auto slots=appearance_slots.extract(unsigned(c.gpr[31]));
            if (slots) for (unsigned slot:slots.mapped()) guard_access(slot,4,true);
        }
        CUT_LOG("cut buffer release %08x %08x\n",pc,unsigned(c.lr-4));
        return true;
    }
    if (pc==test_console::vertex_buffers || pc==test_console::index_buffers ||
        pc==test_console::vertex_upload || pc==test_console::index_upload) {
        unsigned site=c.lr-4;
        if (site<0x17a754 || site>0x17a8c4) cold_stop(c,pc);
        auto remember=[&](unsigned slot) {
            buffer_slots.insert(slot);
            appearance_slots[unsigned(c.gpr[31])].insert(slot);
        };
        CUT_LOG("cut buffer %08x %08x\n",pc,site);
        if (pc==test_console::vertex_buffers || pc==test_console::index_buffers) {
            unsigned head=c.gpr[3];
            for (unsigned node=head ? vm_read32(head) : 0;node;node=vm_read32(node+12))
                remember(node+4);
        } else if (site==0x17a884 || site==0x17a8a4 || site==0x17a8c4) {
            remember(c.gpr[16]+(site==0x17a884 ? 0 : site==0x17a8a4 ? 4 : 8));
        }
        return true;
    }
    if (pc==test_console::font_scale) {
        const char* mode=getenv("D3_TEST_DISPLAY");
        unsigned height=mode && !strcmp(mode,"1080") ? 1080 : 720;
        for (unsigned addr:{0xe91c4c,0xe91c50,0xf15d90})
            for (unsigned i=0;i<4;i++) guarded.insert(addr+i);
        c.fpr[1]=height/720.0;
        CUT_LOG("cut font scale %08x %u\n",unsigned(c.lr-4),height);
        return true;
    }
    if (pc==test_console::shader_vertex || pc==test_console::shader_pixel) {
        // D8FF30 +44 still owns shader data, indexing and the buffer free.
        unsigned slot=vm_read32(c.gpr[3]+28)+200*c.gpr[4]+(pc==test_console::shader_vertex ? 132 : 136);
        for (unsigned i=0;i<4;i++) guarded.insert(slot+i);
        CUT_LOG("cut shader %08x %08x %08x\n",pc,unsigned(c.lr-4),slot);
        return true;
    }
    if (pc==0x68b610 || (pc==0x6cf878 && c.lr==0x6cc2e0)) {
        TRACE("callback %08x %08x\n",pc,unsigned(c.lr-4));
        if (vm_read32(c.gpr[29]+0x180)!=6 || c.lr!=0x6cc2e0)
            blocked("unexpected world callback",pc,c.lr);
        cold_boundary(&c,pc);
        callback=true;
    }
    game_start::GameStart rules(vm_base,[&](unsigned entry) {
        dispatch(&c,entry);
    },[](const std::string& line){fprintf(stderr,"%s\n",line.c_str());});
    game_start::Registers args{c.gpr[3],c.gpr[4],c.lr};
    if (pc==0x619f5c) CUT_LOG("cut system_messages\n");
    auto action=rules.enter(pc,args);
    if (action==game_start::Action::Stop) cold_stop(c,pc);
    if (pc==0x211e4 && action==game_start::Action::Return)
        for (unsigned i=0;i<4;i++) guarded.insert(0xec3df8+i);
    if (pc==0x3ffa1c) guard_access(0xf0fc5c,4,true);
    c.gpr[3]=args.r3;
    return action==game_start::Action::Return;
}

static unsigned start_index(unsigned n) { return n==~0u ? 0 : n; }
static unsigned save_seconds=test_console::save_seconds;
static bool resume_hero=false;
// Play only. No guest writes or calls. Negative results denote skipped checks.
extern "C" void walk_probe(void* state,unsigned lr) {
    if (!play_time.on) return;
    static const bool enabled=getenv("D3_WALK_LOG")!=nullptr;
    if (!enabled) return;
    auto& r=static_cast<ppu_context*>(state)->gpr;
    struct Walk {
        int validation=-1, path=-1, narrow=-1, fallback=-1;
        unsigned ground=0, mask=0, hit=~0u;
        bool searched=false;
    };
    static Walk w;
    switch (lr) {
    case 0x805df4: w=Walk{}; return;
    case 0x805e28: w.validation=int(r[3]); return;
    case 0x806074: w.ground=unsigned(r[3]); w.mask=unsigned(r[27]); return;
    case 0x4ca770: w.narrow=int(r[3]); w.hit=~0u; w.fallback=-1; return;
    case 0x4ca7c0: w.hit=unsigned(r[28]); return;
    case 0x4ca880: w.fallback=int(r[3]); return;
    case 0x8060c0: w.searched=true; w.path=int(r[3]); return;
    }
    auto word=[](unsigned a) {
        unsigned raw;
        return ReadProcessMemory(GetCurrentProcess(),vm_base+a,&raw,4,nullptr)
            ? _byteswap_ulong(raw) : ~0u;
    };
    auto number=[&](unsigned a) {
        unsigned raw=word(a);
        float f;
        memcpy(&f,&raw,4);
        return f;
    };
    if (lr==0x7ecae8) {
        unsigned snap=unsigned(r[5])+8;
        fprintf(stderr,"walk 235 7ecae4 correction %.3f %.3f %.3f reason %u\n",
                number(snap),number(snap+4),number(snap+8),word(snap+16));
        return;
    }
    unsigned a=unsigned(r[22])+0x58, b=unsigned(r[26])+0x10;
    fprintf(stderr,"walk 235 %06x %s start %.3f %.3f %.3f goal %.3f %.3f %.3f speed %.3f "
            "validation %d ground %08x mask %08x path %d narrow %d hit %08x fallback %d ticks %u flags %08x\n",
            lr-4,lr==0x805f60?"validation":!w.searched?"ground":"path",
            number(a),number(a+4),number(a+8),number(b),number(b+4),number(b+8),
            number(b+16),w.validation,w.ground,w.mask,w.path,w.narrow,w.hit,w.fallback,word(b-4),word(b+20));
}

extern "C" void cold_boundary(void* state,unsigned pc) {
    if (play_time.on) {
        last_boundary=pc;
        boundary_pc.store(pc,std::memory_order_relaxed);
        if (sample_due.load(std::memory_order_relaxed) && joined_player)
            capture_stall(*static_cast<ppu_context*>(state),pc);
    }
    if (pc==0x680c98) {
        // A remote slot represents the same single offline player on Resume.
        // Let the original join path initialise the vacant owner again.
        if (play_time.on && (test_console::end_on_departure || test_console::campaign_save))
            departure_globals=unsigned(static_cast<ppu_context*>(state)->gpr[24]);
        if (test_console::rejoin_owner && (play_time.on || getenv("D3_KEEP_QUEST"))) {
            static uint64_t first_hi=0, first_lo=0;
            auto& r=static_cast<ppu_context*>(state)->gpr;
            unsigned g=r[24], id=r[23];
            uint64_t hi=vm_read64(id), lo=vm_read64(id+8);
            if (!(first_hi|first_lo)) {
                first_hi=hi;
                first_lo=lo;
            } else if (first_hi==hi && first_lo==lo && vm_read32(g+0x264)==1 &&
                       !(vm_read64(g+0x268)|vm_read64(g+0x270))) {
                vm_write32(g+0x264,0);
                if (play_time.on) fprintf(stderr,"test restore returning owner at 680c98\n");
                else TRACE("test restore returning owner at 680c98\n");
            }
        }
        return;
    }
    if (pc==0x801880) {
        if (play_time.on) sent_types.add(vm_read32(static_cast<ppu_context*>(state)->gpr[4]+4));
        return;
    }
    if (pc==0x80ea74) {
        if (play_time.on) received_types.add(static_cast<ppu_context*>(state)->gpr[3]);
        return;
    }
    if (pc==0x6a80c0 || pc==0x6a81e4) {
        if (play_time.on && joined_player) {
            auto& r=static_cast<ppu_context*>(state)->gpr;
            if (pc==0x6a81e4) save_begin=play_time.us();
            else if (save_seconds && save_seconds<300 && !r[29]) {
                // 6A83FC schedules the next check 18000 ticks ahead.
                unsigned slot=r[31]+0x870, now=r[3], due=vm_read32(slot);
                if (due>now && due-now>save_seconds*60)
                    vm_write32(slot,now+save_seconds*60);
            }
        }
        return;
    }
    if (pc==0x6a81e8 && save_begin) {
        fprintf(stderr,"save duration us %llu\n",play_time.us()-save_begin);
        save_begin=0;
    }
    if (pc==0x683a38) {
        if (resume_hero) {
            auto& c=*static_cast<ppu_context*>(state);
            if (c.gpr[3]!=0xff || c.gpr[4]) blocked("resume slot",pc,c.gpr[3]);
            c.gpr[3]=0;
            if (play_time.on) fprintf(stderr,"resume slot 0 at 683a38\n");
            else TRACE("resume slot 0 at 683a38\n");
        }
        return;
    }
    if (pc==0xbd174) {
        if (play_time.on) sample_preloads(true);
        return;
    }
    if (pc==0x802b18) {
        heartbeat("queue",static_cast<ppu_context*>(state)->gpr[29]);
        return;
    }
    if (pc==0x68d540) {
        if (play_time.on) passes.start=play_time.us();
        return;
    }
    if (pc==0x688ea4 || pc==0x6890e0) {
        // The main thread (400664) advances this counter at 60 Hz. Main is parked.
        // Use completed simulation ticks, including ticks without a player.
        if (pc==0x6890e0 && test_console::app_ticks && hero &&
            (play_time.on || getenv("D3_KEEP_QUEST"))) {
            constexpr unsigned a=test_console::app_ticks;
            unsigned value=vm_read32(a)+1;
            vm_write32(a,value);
            TRACE("test app tick %u\n",value);
        }
        if (play_time.on && joined_player) {
            if (pc==0x688ea4) ticks.start=play_time.us();
            else if (ticks.start) {
                // A join can occur in the middle of a tick.
                ticks.finish(play_time.us(),"tick");
                ++completed;
                test_stall(*static_cast<ppu_context*>(state),pc);
                ticks.start=0;
            }
        }
        return;
    }
    if (!cold) return;
    auto& c=*static_cast<ppu_context*>(state);
    if (pc==test_console::takeover_pc && !getenv("D3_WORLD")) return;
    if (pc==0x47f678) {
        if (takeover && pc==test_console::animation_missing) {
            auto& r=c.gpr;
            r[1]-=144;
            vm_write64(r[1],r[1]+144);
            r[3]=r[1]+112;
            r[4]=6;
            vm_write32(r[3],6);
            vm_write32(r[3]+4,r[30]);
            c.lr=pc;
            r[5]=c.ctr=0x606328;
            dispatch(&c,0x606328);
            int value=int(r[3]);
            c.cr=(c.cr & 0x0fffffff) | ((value<0 ? 8u : value ? 4u : 2u) | (c.xer>>31 & 1u))<<28;
            if (!unsigned(r[3])) r[31]=1;
            TRACE("replacement animation %u lookup %08x\n",unsigned(r[30]),unsigned(r[3]));
            r[1]+=144;
        }
        return;
    }
    std::string progress;
    if (pc==0x804be4 && hero) {
        progress="J";
        if (play_time.on) {
            joined_player=c.gpr[31];
            capture_stall(c,pc);
            in_game=true;
            entered=true;
            if (auto fault=getenv("D3_TEST_JOIN_FAULT")) {
                if (!strcmp(fault,"stop")) blocked("forced join fault",pc,0);
                if (!strcmp(fault,"crash")) RaiseException(0xe0424242,EXCEPTION_NONCONTINUABLE,0,nullptr);
            }
            fprintf(stderr,"join at %llu ms, %llu ms after accept player %08x handle %08x\n",
                play_time.us()/1000,(play_time.us()-accepted_us)/1000,joined_player,vm_read32(joined_player+60));
        }
    }
    if (pc==0x69cb94 || pc==0x6828a0 || pc==0x6a81e8) {
        if (!hero) return;
        progress=pc==0x69cb94 ? "actor" : pc==0x6828a0 ? "join" : "save";
    }
    if (pc==0x58f49c) progress="party";
    if (pc==0x68b610 || (pc==0x6cf878 && c.lr==0x6cc2e0)) {
        if (play_time.on) loading.erase(unsigned(c.gpr[29]));
        stage=6;
        progress="stage6";
    }
    if (pc==0x6cc118) {
        if (play_time.on) { fault_world=c.gpr[29]; fault_game=c.gpr[31]; }
        if (play_time.on) {
            unsigned world=c.gpr[29], value=c.gpr[4];
            if (loading[world].stalled(value,updates)) {
                fprintf(stderr,"world %08x stage %u for 1000 passes\n",world,value);
                for (auto& [id,why]:schedule.waiting) fprintf(stderr,"wait %08x %s\n",id,why.c_str());
                blocked("world build stalled",0x6cc118,world);
            }

        }
        if (!takeover || stage==c.gpr[4]) return;
        stage=c.gpr[4];
        if (!stage) ++world_number;
        unsigned game=c.gpr[31], world=c.gpr[29];
        TRACE("world %08x %08x %u\n",vm_read32(game),vm_read32(world),vm_read32(world+4));
        stage_updates=0;
        progress="stage"+std::to_string(stage);
    }
    if (pc==0x68d544) {
        if (!parked_main) return;
        // A later world can wait in 621444 with the preload worker already
        // asleep on its event flag. Main normally drains this work each frame.
        // Older tapes relied on the old switch order. New recordings opt in.
        static const bool frame_pump=getenv("D3_FRAME_PRELOAD")!=nullptr;
        if (hero && callback && test_console::preload_pump &&
            (stage==0 || ((play_time.on || frame_pump) && pending_preloads())) &&
            schedule.waiting.contains(cold_tid) && schedule.waiting.at(cold_tid)=="host waiting for updates") {
            schedule.waiting.erase(cold_tid);
            TRACE("world preload wake %u\n",updates);
        }
        if (play_time.on) play_update();
        TRACE("update %08x %u\n",schedule.current,stage);
        if (callback && ++updates==1) progress="G";
        else if (campaign_saved) progress="campaign";
        else if (released && updates==released+100) progress="K";
        else if (callback && updates==101) progress="H";
        else if (!callback && ++stage_updates>=1000) progress="stall";
        else return;
    }
    if ((pc==0x683b5c || pc==0x3ffc5c) && !takeover) return;
    static unsigned server_rows;
    std::string name=!progress.empty() ? progress : parked_main && pc==test_console::takeover_pc ? "F" : pc==0x3ffc5c ? "server" : pc==0x683b5c ? "E" : takeover ? "game"+std::to_string(server_rows++) : pc==test_console::takeover_pc ? "takeover" : pc==0x10da8 ? "A" : pc==0x3fef0c ? "B" : "row"+std::to_string(c.gpr[29]);
    if (!play_time.on) {
        if (world_number>1 && name.starts_with("stage"))
            name="world"+std::to_string(world_number)+"-"+name;
        static unsigned save_number;
        if (name=="save" && ++save_number>1)
            name+=std::to_string(save_number);
        TRACE("check %s\n",name.c_str());
        if (c.vrsave!=0xffffffff) blocked("unexpected VRSAVE",pc,c.vrsave);
        unsigned checkpoint_pc = name=="party" ? test_console::takeover_pc : pc;
        if (schedule.current==cold_tid) registers(fopen((name+".regs").c_str(),"wb"),c,checkpoint_pc,true);
        else {
            unsigned main_pc=test_console::takeover_pc;
            workers.at(schedule.current).pc=pc;
            registers(fopen((name+".regs").c_str(),"wb"),*parked_main,main_pc,true);
        }
        for (auto& [tid,w]:workers) {
            if (w.state.vrsave!=0xffffffff) blocked("worker VRSAVE",tid,w.pc);
            registers(fopen((name+"-"+std::to_string(tid)+".regs").c_str(),"wb"),w.state,w.pc,true);
        }
        if (name=="row26" && getenv("D3_SAVE_GLOBALS")) {
            auto prefix="globals";
            std::ofstream dump(std::string(prefix)+".bin",std::ios::binary);
            std::ofstream map(std::string(prefix)+".map");
            for (auto [a,n]:regions) {
                map<<a<<" "<<n<<"\n";
                dump.write((char*)vm_base+a,n);
            }
            if (!map || !dump) blocked("globals dump",pc,0);
        }
        std::ofstream out(name+".sha",std::ios::binary);
        for (auto [base,size]:regions) {
            unsigned char hash[32];
            if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,vm_base+base,size,hash,32))
                blocked("checkpoint",pc,base);
            out.write((char*)hash,32);
        }
        out.close();
        if (!out) blocked("checkpoint write",pc,0);

    }
    if (play_time.on && name=="H") {
        printf("READY port %u at %llu ms\n",links->port(),play_time.us()/1000);
        fflush(stdout);
        return;
    }
    if ((name=="H" && !hero) || ((name=="K" || name=="campaign") && !play_time.on) || name=="stall") cold_stop(c,pc);
    if (name=="H" && hero && !links->replay) {
        std::ofstream("port")<<links->port();
        Sleep(2000);
    }
    if (name=="F") {
        for (;;) {
            schedule.waiting[cold_tid]="host waiting for updates";
            wait_flag(0);
            TRACE("preload pump %08x\n",test_console::preload_pump);
            c.lr=pc;
            dispatch(&c,test_console::preload_pump);
        }
    }
    if (name=="row51") {
        if (!getenv("D3_WORLD")) cold_stop(c,pc);
        for (unsigned n=test_console::park_first;n<=test_console::park_last;n++) {
            schedule.waiting[n]="parked client";
            CUT_LOG("cut thread %08x\n",n);
        }
    }
    if (pc==test_console::takeover_pc) {
        takeover=true;
        if (!test_console::new_game || (!play_time.on && !getenv("D3_JOB_PIPE"))) cold_stop(c,pc);
        auto& r=c.gpr;
        unsigned slot=vm_read32(0xcd46c4);
        unsigned act=vm_read32(vm_read64(vm_read32(0xf33a60))+slot*12+8);
        unsigned request=0x80000000u|act, quest;
        if (play_time.on) {
            // EFCA4-EFCF0, the same Act list as first_world.first_quest.
            current_cpu=&c;
            unsigned def=invoke(0x48d474,vm_read32(0xea3ae8),act,0,0);
            if (!def || vm_read32(def)!=act || int(invoke(0x3ae7a0,def,0,0,0))<=0)
                blocked("Act quest list",pc,act);
            quest=vm_read32(vm_read64(def+24));
        } else {
            fwrite(&request,4,1,stdout);
            fflush(stdout);
            if (!act || fread(&quest,4,1,stdin)!=1) cold_stop(c,pc);
        }
        if (!quest || vm_read32(0xe8ef7c) || vm_read32(0xee4328)) cold_stop(c,pc);
        if (auto session=getenv("D3_PLAYER")) load_player(c,session);
        // 5A718 builds the request from the hero digest (EFBD8).
        // Keep old tapes on the original no-resume path.
        unsigned difficulty=0,chapter=0,handicap=2,flags=0;
        uint64_t step=~0ull;
        if (hero && test_console::resume_lookup && (play_time.on || getenv("D3_SAVED_QUESTS"))) {
            unsigned party=vm_read32(0xe8ef7c);
            unsigned saved=vm_read32(party+0xa4+0x8c);
            unsigned digest=vm_read32(saved+0x10);
            if (!digest) blocked("missing hero digest",pc,saved);
            // EFD30-EFD6C also runs when EFCA4 supplied the first quest.
            // Pass the signed field through. The game's consumers select the row.
            if (vm_read32(saved+0x70)&0x200)
                handicap=vm_read32(vm_read32(saved+0x6c)+0x10);
            unsigned last=vm_read32(digest+0x58);
            bool history=vm_read32(saved+0x20)!=0;
            bool recover=test_console::digest_continue && (play_time.on || getenv("D3_KEEP_QUEST"))
                         && last>1 && last!=~0u;
            // EFC4C reads difficulty even when EFCA4 supplies the first quest.
            bool fresh=last==~0u && test_console::next_difficulty && (play_time.on || getenv("D3_KEEP_QUEST"))
                       && vm_read32(digest+0x48)==0 && vm_read32(digest+0x50)-1u<3;
            if (fresh || ((history || recover) && last!=~0u)) {
                chapter=start_index(vm_read32(digest+0x48));
                difficulty=start_index(vm_read32(digest+0x50));
                flags=(vm_read32(digest+0x20)&1)<<16;
                if (fresh) {
                    fprintf(stderr,"new campaign difficulty %u from digest at efc4c\n",difficulty);
                } else {
                    if (!history)
                        fprintf(stderr,"Continue from digest: no saved quest history, objectives may be missing\n");
                    resume_hero=true;
                    quest=last;
                    step=int32_t(vm_read32(digest+0x5c));
                    TRACE("resume %u %u %u %d %u %u\n",chapter,difficulty,quest,int(step),handicap,flags);
                }
            }
        }
        // First local session serial, as at 42D18. No synthetic party.
        unsigned serial=vm_read32(0xee42d8);
        vm_write32(0xee42d8,serial+1);
        TRACE("test new game %u %u\n",quest,serial);
        r[1]-=128;
        r[3]=serial;
        r[4]=1; r[5]=flags; r[6]=resume_hero; r[7]=int32_t(difficulty); r[8]=int32_t(chapter);
        r[9]=quest; r[10]=step;
        vm_write64(r[1]+112,int32_t(handicap));
        vm_write64(r[1]+120,~0ull);
        c.lr=pc;
        dispatch(&c,test_console::new_game);
        c.lr=pc;
        dispatch(&c,0x3ffda4);
        parked_main=&c;
        cold_boundary(state,pc);
        return;
    }
    const char* stop=getenv("D3_COLD_STOP");
    if (cold && stop && strtoul(stop,nullptr,16)==pc)
        cold_stop(*static_cast<ppu_context*>(state),pc);
}
static std::map<unsigned,std::pair<unsigned,unsigned>> semaphores;
static std::map<unsigned,void*> fibers;
static std::map<unsigned,unsigned> flag_wait;
static void WINAPI run_worker(void* ptr) {
    auto& w=*static_cast<Worker*>(ptr);
    dispatch(&w.state,w.pc);
    blocked("thread return",w.pc,0);
}
// The default Windows timer quantum can exceed the worker's entire budget.
static void sleep_to_deadline(uint64_t end) {
    static HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                               TIMER_MODIFY_STATE|SYNCHRONIZE);
    auto now=play_time.us();
    if (now>=end) return;
    LARGE_INTEGER delta;
    delta.QuadPart=-10*int64_t(end-now);
    if (timer && SetWaitableTimer(timer,&delta,0,nullptr,nullptr,FALSE) &&
        WaitForSingleObject(timer,INFINITE)==WAIT_OBJECT_0) return;
    std::this_thread::sleep_until(play_time.origin+std::chrono::microseconds(end));
}
static std::map<unsigned,uint64_t> deadlines;
static std::set<unsigned> timed_out;
static void wait_flag(unsigned id,uint64_t timeout,bool semaphore) {
    unsigned current=schedule.current;
    if (fibers.empty()) fibers[current]=ConvertThreadToFiber(nullptr);
    bool timed=takeover || play_time.on;
    if (timed && (id || timeout)) {
        schedule.waiting[current]=(semaphore ? "semaphore " : id ? "flag " : "sleep ")+std::to_string(id);
        if (timeout) deadlines[current]=counter.elapsed()+timeout;
        if (id && !semaphore) flag_wait[current]=id;
    }
    if (timed && schedule.waiting.size()==schedule.order.size() && !deadlines.empty()) {
        auto next=std::min_element(deadlines.begin(),deadlines.end(),
            [](auto& a,auto& b){return a.second<b.second;});
        auto now=counter.elapsed();
        if (next->second>now) {
            if (play_time.on)
                sleep_to_deadline(next->second);
            else {
                auto delta=(next->second-now+999)/1000;
                TRACE("test advance %llu\n",delta*1000);
                counter.reads+=delta;
            }
        }
    }
    for (auto tid:schedule.order) {
        if (deadlines.contains(tid) && deadlines.at(tid)<=counter.elapsed()) {
            if (!flag_wait.contains(tid)) {
                deadlines.erase(tid);
                schedule.waiting.erase(tid);
                continue;
            }
            timed_out.insert(tid);
            if (workers.contains(tid)) workers.at(tid).state.gpr[3]=int32_t(0x8001000b);
            deadlines.erase(tid);
            flag_wait.erase(tid);
            schedule.waiting.erase(tid);
        }
    }
    // Serialize a parked call at its continuation, with the pending success
    // result replaced on timeout. No guest instruction runs until resumption.
    if (workers.contains(current)) workers.at(current).state.gpr[3]=0;
    if (!timed && timeout) deadlines[current]=counter.elapsed()+timeout;
    if (!timed && id && !semaphore) flag_wait[current]=id;
    unsigned next=schedule.block(!timed && id ? (semaphore ? "semaphore " : "flag ")+std::to_string(id) : "");
    if (!fibers.contains(next))
        fibers[next]=CreateFiber(8<<20,run_worker,&workers.at(next));
    if (!fibers[current] || !fibers[next]) blocked("fiber",current,next);
    service.tid=kernel.tid=next;
    TRACE("test thread %08x\n",next);
    if (current!=next) SwitchToFiber(fibers[next]);
}
static void cold_sc(ppu_context& c,unsigned pc) {
    if (workers.contains(schedule.current)) workers.at(schedule.current).pc=pc+4;
    unsigned op=c.gpr[11];
    TRACE("sc %08x %u\n",pc,op);
    if (op==141) {
        if (c.gpr[3]%1000 || counter.mode!=1) cold_stop(c,pc);
        TRACE("test sleep %llu\n",c.gpr[3]);
        auto delay=c.gpr[3];
        // A waypoint can run the entire world walk inside one game update.
        static const unsigned wake_lr=play_time.on && getenv("D3_TEST_NO_WORLD_WAKE")
            ? 0 : test_console::world_wait_lr;
        bool world_wait=wake_lr && c.lr==wake_lr;
        if (hero && test_console::preload_pump && (c.lr==0x6232e0 || world_wait) &&
            schedule.waiting.contains(cold_tid) && schedule.waiting.at(cold_tid)=="host waiting for updates") {
            schedule.waiting.erase(cold_tid);
            if (world_wait) TRACE("blocking world preload wake %u\n",updates);
        }
        if (!takeover && !play_time.on) counter.reads+=delay/1000;
        c.gpr[3]=0;
        wait_flag(0,(takeover || play_time.on) ? delay : 0);
        return;
    }
    if (op==49) {
        unsigned base=cold_stack,size=0x40000;
        if (schedule.current!=cold_tid) {
            auto& w=workers.at(schedule.current);
            base=w.base; size=w.size;
        }
        vm_write32(c.gpr[3],base);
        vm_write32(c.gpr[3]+4,size);
        c.gpr[3]=0;
        return;
    }
    if (op==47) {
        unsigned tid=c.gpr[3];
        unsigned priority=c.gpr[4];
        TRACE("test priority %08x %u\n",tid,priority);
        if (priority>3071) c.gpr[3]=int32_t(0x80010002);
        else if (tid!=cold_tid && !workers.contains(tid)) c.gpr[3]=int32_t(0x80010005);
        else {
            (tid==cold_tid ? main_priority : workers.at(tid).priority)=priority;
            c.gpr[3]=0;
        }
        return;
    }
    if (op==169 && test_console::offline_setup && c.gpr[3]==6 && !c.gpr[4]) {
        TRACE("test spu limits 6 0\n");
        c.gpr[3]=0;
        return;
    }
    static std::map<unsigned,uint64_t> flags;
    if (op==85 || op==86 || op==87) {
        auto& r=c.gpr;
        auto& value=flags.at(r[3]);
        if (op==87) {
            value|=r[4];
            for (auto tid:schedule.order) {
                if ((value&1) && flag_wait.contains(tid) && flag_wait.at(tid)==r[3]) {
                    value&=~1ull;
                    deadlines.erase(tid);
                    flag_wait.erase(tid);
                    schedule.waiting.erase(tid);
                    break;
                }
            }
        }
        else {
            if (r[5]!=0x11) cold_stop(c,pc);
            bool ready=(value&r[4])==r[4];
            if (!ready && op==85) {
                if (r[4]!=1 || r[6]) cold_stop(c,pc);
                wait_flag(r[3],r[7]);
                r[3]=timed_out.erase(schedule.current) ? int32_t(0x8001000b) : 0;
                return;
            }
            if (r[6]) vm_write64(r[6],ready ? value : 0);
            if (!ready) { r[3]=int32_t(0x8001000a); return; }
            value&=~r[4];
        }
        r[3]=0;
        return;
    }
    if (op==83) {
        for (auto [tid,key]:flag_wait) if (key==c.gpr[3]) {
            c.gpr[3]=int32_t(0x8001000a);
            return;
        }
        if (!flags.erase(c.gpr[3])) cold_stop(c,pc);
        c.gpr[3]=0;
        return;
    }
    if (op==82) {
        unsigned attr=c.gpr[4];
        if (vm_read32(attr)!=1 || vm_read32(attr+4)!=512 || vm_read32(attr+20)!=0x20000)
            cold_stop(c,pc);
        unsigned key=test_console::event_flag;
        while (flags.contains(key)) key-=256;
        flags[key]=c.gpr[5];
        vm_write32(c.gpr[3],key);
        c.gpr[3]=0;
        return;
    }
    static std::map<unsigned,std::vector<unsigned>> pending;
    if (op==92 || op==93) {
        unsigned id=c.gpr[3];
        if (!semaphores.contains(id)) c.gpr[3]=int32_t(0x80010005);
        else if (auto& value=semaphores.at(id).first; value) {
            --value;
            c.gpr[3]=0;
        } else if (op==93) c.gpr[3]=int32_t(0x8001000a);
        else {
            if (c.gpr[4]) cold_stop(c,pc);
            pending[id].push_back(schedule.current);
            wait_flag(id,0,true);
            c.gpr[3]=0;
        }
        return;
    }
    if (op==94) {
        auto& waiters=pending[c.gpr[3]];
        auto it=semaphores.find(c.gpr[3]);
        int32_t count=c.gpr[4];
        if (it==semaphores.end()) c.gpr[3]=int32_t(0x80010005);
        else if (count<=0) c.gpr[3]=int32_t(0x80010002);
        else if (count>it->second.second-it->second.first+waiters.size()) c.gpr[3]=int32_t(0x8001000a);
        else {
            while (count && !waiters.empty()) {
                schedule.waiting.erase(waiters.front());
                waiters.erase(waiters.begin());
                --count;
            }
            it->second.first+=count;
            c.gpr[3]=0;
        }
        return;
    }
    if (op==90) {
        auto& r=c.gpr;
        unsigned protocol=vm_read32(r[4]);
        if ((protocol!=1 && protocol!=2) || vm_read32(r[4]+4)!=512) cold_stop(c,pc);
        if (!r[6] || r[6]>0x7fffffff || r[5]>r[6]) {
            r[3]=int32_t(0x80010002);
            return;
        }
        unsigned key=test_console::semaphore-256*semaphores.size();
        semaphores[key]={r[5],r[6]};
        vm_write32(r[3],key);
        r[3]=0;
        return;
    }
    if (op==348 || op==349) {
        c.gpr[3]=int32_t(user_memory(op,c.gpr[3],c.gpr[4],c.gpr[5]));
        return;
    }
    if (op==144 || op==145 || op==100 || (op>=102 && op<=104) || op==120 ||
        (op>=122 && op<=127) || (op>=147 && op<=149)) {
        c.gpr[3]=kernel.call(op,c.gpr[3],c.gpr[4],test_clock,counter);
        return;
    }
    if (op!=352) cold_stop(c,pc);
    constexpr unsigned total=test_console::user_total;
    TRACE("memory %08x %08x\n",total,total-cold_used);
    vm_write32(c.gpr[3],total);
    vm_write32(c.gpr[3]+4,total-cold_used);
    c.gpr[3]=0;
}

// Two tiny service programs. Run the real syscall and fiber switch path.
static void sem_step(unsigned pc,unsigned op,unsigned id) {
    ppu_context c{};
    c.gpr[11]=op;
    c.gpr[3]=id;
    c.gpr[4]=op==94;
    cold_sc(c,pc);
    if (c.gpr[3]) blocked("semaphore fixture",pc,c.gpr[3]);
}
static void WINAPI pong(void*) {
    sem_step(200,94,11);
    sem_step(204,92,12);
    sem_step(208,94,11);
    sem_step(212,92,12);
    blocked("extra switch",216,0);
}
static void test_switches() {
    ppu_context caller{};
    caller.gpr[11]=47;
    caller.gpr[3]=cold_tid;
    caller.gpr[4]=1001;
    cold_sc(caller,0x10000);
    if (caller.gpr[3] || main_priority!=1001) blocked("main priority",cold_tid,main_priority);
    schedule=Schedule(3);
    schedule.order.push_back(2);
    semaphores[11]=semaphores[12]={0,1};
    fibers[3]=ConvertThreadToFiber(nullptr);
    fibers[2]=CreateFiber(0,pong,nullptr);
    TRACE("test thread %08x\n",schedule.current);
    sem_step(100,92,11);
    sem_step(104,94,12);
    sem_step(108,92,11);
    if (schedule.current!=3 || !schedule.waiting.contains(2)) blocked("schedule",112,0);
    DeleteFiber(fibers[2]);
    ConvertFiberToThread();
    if (!VirtualAlloc(vm_base+0xf00000,0x40000,MEM_COMMIT,PAGE_READWRITE))
        blocked("test mapping",0,0);
    ppu_context sample{};
    sample.gpr[3]=512;
    sample.lr=128;
    vm_write32(512+48,4);
    vm_write32(512+44,1);
    vm_write32(0xf3298c,1024);
    for (unsigned i=0;i<4;i++) guarded.insert(0xf0fc5c+i);
    takeover=true;
    if (world_entry(&sample,0x3ffa1c) || vm_read32(0xf0fc5c)!=1)
        blocked("controller write",0,0);
    sample.gpr[31]=1024;
    sample.lr=0x17b7cc;
    appearance_slots[1024].insert(4096);
    for (unsigned i=4096;i<4104;i++) guarded.insert(i);
    if (!world_entry(&sample,test_console::index_release) ||
        !guard_access(4096,4,false) || guard_access(4100,4,false) || appearance_slots.count(1024))
        blocked("appearance guard lifetime",0,0);
    guard_access(4100,4,true);
    takeover=false;
}

static void cold_boot(ppu_context& c,const char* elf,const char* archives) {
    archive_dir=archives;
    if (!play_time.on) if (auto path=getenv("D3_ACT1")) optional_act=path;
    unpacker=std::make_unique<unpack::Unpacker>(unpack::read_key(elf));
    sfo_path=getenv("D3_PARAM_SFO") ? getenv("D3_PARAM_SFO") : std::string(archives)+"/../../PARAM.SFO";
    DWORD attrs=GetFileAttributesA(archives);
    if (attrs==INVALID_FILE_ATTRIBUTES || !(attrs&FILE_ATTRIBUTE_DIRECTORY))
        blocked("archive directory",0,0);
    std::ifstream in(elf,std::ios::binary|std::ios::ate);
    if (in.tellg()!=15429688) blocked("ELF size",0,0);
    std::vector<unsigned char> data(15429688);
    unsigned char hash[32];
    const unsigned char expected[]={0xf5,0x96,0xc5,0x3d,0xee,0xea,0xf0,0xf2,0xd4,0x15,0x17,0xb7,0xe9,0xd2,0x9a,0x87,0x55,0xa3,0x26,0x56,0x6b,0x18,0xe0,0x5c,0xb4,0xc3,0x97,0x94,0x45,0x0a,0x42,0xe7};
    if (!in.seekg(0).read((char*)data.data(),data.size()) ||
        BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,data.data(),data.size(),hash,32) ||
        memcmp(hash,expected,32)) blocked("ELF build",0,0);
    vm_base=(uint8_t*)VirtualAlloc(nullptr,1ull<<32,MEM_RESERVE,PAGE_NOACCESS);
    if (!vm_base) blocked("reserve",0,0);
    auto map_zero=[](unsigned a,unsigned n) {
        n=(n+4095)&~4095u;
        if (!VirtualAlloc(vm_base+a,n,MEM_COMMIT,PAGE_READWRITE)) blocked("map",0,a);
        regions.emplace_back(a,n);
    };
    auto word=[&](unsigned i) {
        unsigned v=0;
        for (int j=0;j<4;++j) v=v*256+data.at(i+j);
        return v;
    };
    unsigned entry=word(28), stack=0;
    auto& r=c.gpr;
    for (unsigned i=0,h=word(36); i<word(56)>>16; ++i,h+=word(52)&65535) {
        unsigned off=word(h+12), a=word(h+20), files=word(h+36), size=word(h+44);
        if (word(h)==1 && size) {
            map_zero(a,size);
            memcpy(vm_base+a,data.data()+off,files);
            cold_used+=(size+65535)&~65535u;
        } else if (word(h)==7) {
            r[8]=a; r[9]=files; r[10]=size;
        } else if (word(h)==0x60000001) {
            stack=word(off+20); r[12]=word(off+24);
        }
    }
    map_zero(cold_stack,stack);
    cold_used+=stack;
    map_zero(cold_tls,0x40000);
    memcpy(vm_base+cold_tls+0x60,vm_base+r[8],r[9]);
    constexpr char program[]="/dev_bdvd/PS3_GAME/USRDIR/EBOOT.BIN";
    unsigned args=cold_stack+stack-32-((sizeof(program)+15)&~15u);
    vm_write64(args,args+32);
    memcpy(vm_base+args+32,program,sizeof(program));
    r[1]=args-0x70; r[2]=vm_read32(entry+4);
    r[3]=1; r[4]=args; r[5]=args+16; r[7]=cold_tid;
    r[11]=entry; r[13]=cold_tls+0x7060;
    c.vscr=65536;
    cold=true;
    service.tid=kernel.tid=schedule.current;
    test_clock.mode=test_console::calendar;
    counter.mode=test_console::counter_mode;
    unsigned pc=vm_read32(entry);
    TRACE("entry %08x\n",pc);
    TRACE("test thread %08x\n",schedule.current);
    dispatch(&c,pc);
    blocked("unexpected entry return",pc,0);
}
