#include "../player/player.hpp"
#include "../pc_v1/connection.hpp"
#include "../pc_v1/fixes.hpp"

static std::unique_ptr<player::Player> hero;
static std::unique_ptr<pc_v1::Connections> links;
static std::unique_ptr<pc_v1::Fixes> fixes;
static ppu_context* current_cpu;
static unsigned released;
static FILE* heartbeat_file;
static bool stored;
static unsigned connections,joined_player,saves_written;
static unsigned departure_globals, saved_pass;
static bool campaign_saved;
static bool entered;     // this connection's player has finished joining
static uint64_t accepted_us;
// The first-world callback stays set after H. Track later worlds separately.
struct WorldWait {
    unsigned stage=~0u, first=0, last=0;
    bool stalled(unsigned value,unsigned pass) {
        if (stage!=value || pass-last>1) first=pass;
        last=pass;
        stage=value;
        return pass-first>=999;
    }
};
static std::map<unsigned,WorldWait> loading;

// Fixed space even for long sessions. Keep exact microsecond ranks through
// 65 ms, a separate overflow bucket and the actual maximum.
struct Durations {
    uint64_t start=0, count=0, longest=0, buckets[65537]{};
    void finish(uint64_t now,const char* what) {
        auto cost=now-start;
        ++count;
        ++buckets[std::min<uint64_t>(cost,65536)];
        longest=std::max(longest,cost);
        if (cost>16666) fprintf(stderr,"slow %s %llu %llu us\n",what,count,cost);
    }
    unsigned rank(unsigned p) const {
        if (!count) return 0;
        uint64_t seen=0;
        for (unsigned i=0;i<65536;i++) {
            seen+=buckets[i];
            if (seen*100>=count*p) return i;
        }
        return 65536;
    }
    void report(const char* what) const {
        fprintf(stderr,"%s count %llu median/p95/p99/max us %u %u %u %llu\n",
                what,count,rank(50),rank(95),rank(99),longest);
    }
};
static Durations passes,ticks;

// Whether the server can end after it was told to quit. The game saves a player who leaves
// within a few passes. One who left while loading may never be saved, so don't wait for ever.
enum class Quit { Wait, Saved, NothingToSave, SaveMissing };
static Quit quit_state(bool connected,bool playing,bool left,bool saved,bool joined,unsigned passes_since) {
    if (connected || playing) return Quit::Wait;
    if (!left || saved) return Quit::Saved;
    if (passes_since<300) return Quit::Wait;
    return joined ? Quit::SaveMissing : Quit::NothingToSave;
}

// Read the same two list counts as 614974, only on the scheduler thread.
static bool pending_preloads() {
    auto manager=vm_read32(test_console::preload_manager);
    return manager && (vm_read32(manager+0x48) || vm_read32(manager+0x78));
}

static void sample_preloads(bool pump) {
    static const bool enabled=getenv("D3_PRELOAD_STATS")!=nullptr;
    if (!enabled) return;
    auto manager=vm_read32(test_console::preload_manager);
    if (!manager) return;
    unsigned pending=vm_read32(manager+0x48), ready=vm_read32(manager+0x78);
    static unsigned last_pending=~0u, last_ready=~0u, pumps;
    static uint64_t next;
    pumps+=pump;
    auto now=play_time.us();
    if (pending==last_pending && ready==last_ready && now<next) return;
    fprintf(stderr,"preload ms %llu pass %u pending %u ready %u pumps %u\n",
            now/1000,updates,pending,ready,pumps);
    last_pending=pending;
    last_ready=ready;
    next=now+30000000;
}

static void play_update() {
    sample_preloads(false);
    auto now=play_time.us();
    bool ended=false;
    if (joined_player) {
        passes.finish(now,"pass");
        if (vm_read32(joined_player+60)==~0u && vm_read32(joined_player+4)==~0u) {
            fprintf(stderr,"gone %u\n",updates);
            in_game=false;
            joined_player=0;
        }
    }
    // A pending join (13, before 40) already has an owner at 680C98.
    // 6AB3B4 can request shutdown without ever reaching 804BE4.
    bool shutdown=departure_globals && (vm_read32(departure_globals+0xdc)&4);
    if (campaign_saved && !shutdown) blocked("campaign shutdown missing",0x68d544,0);
    if (shutdown && (campaign_saved || (test_console::end_on_departure && !joined_player))) {
        if (!campaign_saved && (!stored || saved_pass!=updates)) blocked("missing departure save",0x68d544,0);
        fprintf(stderr,"%s, restart from the returned save\n",
                campaign_saved ? "campaign completed" : "game ended on departure");
        links->disconnect();
        ended=true;
    }
    if (!joined_player && (entered || stored)) departure_globals=0;
    static uint64_t next;
    auto state=ended ? Quit::Saved :
        quitting ? quit_state(connections,joined_player,released,stored,entered,updates-released) : Quit::Wait;
    bool done=state!=Quit::Wait;
    if (now<next && !done) return;
    next=now+30000000;
    PROCESS_MEMORY_COUNTERS mem{sizeof(mem)};
    GetProcessMemoryInfo(GetCurrentProcess(),&mem,sizeof(mem));
    fprintf(stderr,"stats ms %llu pass %u rss %llu threads %zu files %u connections %u\n",
        now/1000,updates,mem.WorkingSetSize,workers.size()+1,open_files,connections);
    passes.report("passes");
    ticks.report("ticks");
    if (state==Quit::NothingToSave) fprintf(stderr,"the player left before joining, nothing to save\n");
    if (state==Quit::SaveMissing) blocked("missing departure save",0x68d544,0);
    if (done) {
        if (heartbeat_file) fclose(heartbeat_file);
        ExitProcess(state==Quit::SaveMissing ? 2 : 0);
    }
}
static constexpr unsigned connection_base=0x50011000;

static uint64_t invoke(unsigned code,uint64_t a,uint64_t b,uint64_t x,uint64_t y,
                       unsigned toc=0,uint64_t stack=0) {
    auto* caller=current_cpu;
    auto c=*caller;
    if (toc) c.gpr[2]=toc;
    if (stack) c.gpr[1]=stack;
    c.gpr[3]=a; c.gpr[4]=b; c.gpr[5]=x; c.gpr[6]=y;
    dispatch(&c,code);
    current_cpu=caller;
    return c.gpr[3];
}

static void load_player(ppu_context& c,const char* session) {
    constexpr unsigned base=0x50000000, size=0x60000;
    static_assert(player::Player::BLOCK_SIZE<=0x11000 &&
                  0x11000+pc_v1::Connections::BLOCK_SIZE<=size);
    if (!VirtualAlloc(vm_base+base,size,MEM_COMMIT,PAGE_READWRITE)) blocked("player memory",base,size);
    regions.emplace_back(base,size);
    current_cpu=&c;
    fixes=std::make_unique<pc_v1::Fixes>(vm_base,[](auto pc,auto toc,auto sp,auto a,auto b){
        return invoke(pc,a,b,0,0,toc,sp);
    },[](auto line){fprintf(stderr,"%s\n",line.c_str());});
    hero=std::make_unique<player::Player>(vm_base,base,[](auto pc,auto a,auto b,auto x,auto y){
        return invoke(pc,a,b,x,y);
    },session);
    hero->timestamp=[] {
        stored=true;
        ++saves_written;
        if (play_time.on) {
            saved_pass=updates;
            fprintf(stderr,"save %u at %llu ms\n",saves_written,play_time.us()/1000);
            return unsigned((play_time.unix_start+play_time.us())/1000000);
        }
        fprintf(stderr,"test save time %u\n",test_console::record_epoch);
        return test_console::record_epoch;
    };
    hero->load(test_console::party_host);
    TRACE("test party host %u\n",test_console::party_host);
    links=std::make_unique<pc_v1::Connections>(vm_base,base+0x11000,[](auto desc,auto a,auto b,auto x){
        return invoke(vm_read32(desc),a,b,x,0,vm_read32(desc+4));
    },port);
    links->set_user(hero->user());
    if (play_time.on) return;
    const char* replay=getenv("D3_REPLAY");
    links->replay=replay!=nullptr;
    static std::fstream tape;
    tape.open(replay ? replay : "connection.bin",std::ios::binary | (replay ? std::ios::in : std::ios::out));
    links->poll=[](bool accept,int n,char* data,int space) {
        int header[]={int(accept),n,space};
        if (links->replay) {
            tape.read((char*)header,sizeof header);
            if (!tape || header[0]!=accept || space!=header[2] || (!accept && header[1]>space))
                blocked("connection order",updates,space);
            n=header[1];
            if (!accept && n>0) tape.read(data,n);
        } else {
            tape.write((char*)header,sizeof header);
            if (!accept && n>0) tape.write(data,n);
            tape.flush();
        }
        if (!tape) blocked("connection tape",updates,space);
        TRACE("poll %u %d %d\n",updates,int(accept),n);
        return n;
    };
    cold_boundary(&c,0x58f49c);
}

// Optional local diagnostics. No packet payloads or player identifiers.
static void heartbeat(const char* event,unsigned value) {
    if (!play_time.on) return;
    if (heartbeat_file) {
        using namespace std::chrono;
        fprintf(heartbeat_file,"%lld %s %u\n",duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count(),event,value);
    }
}

static bool session_entry(ppu_context& c,unsigned pc) {
    auto& r=c.gpr;
    if (pc==0x6066c && links) {
        if (play_time.on && quitting) {
            links->disconnect();
            vm_write32(r[3],0);
            return true;
        }
        if (updates<101) {
            vm_write32(r[3],0);
            return true;
        }
        links->accept(r[3]);
        if (auto obj=vm_read32(r[3])) {
            if (play_time.on) {
                accepted_us=play_time.us();
                stored=entered=false;
                released=0;
                ++connections;
            }
            fprintf(stderr,"accept %08x\n",obj);
        }
        return true;
    }
    if (pc==0x6802b4 || pc==0x69c8b8 || pc==player::SEND || pc==player::SAVE)
        TRACE("player %08x %08x %08x\n",pc,unsigned(c.lr-4),unsigned(r[4]));
    current_cpu=&c;
    // At the Act IV quit the game has applied the rewards and unlock but
    // still owns the player. Use the same forced flush as 6AFD94, before
    // 68A1CC requests teardown. Never infer completion from an incoming 308.
    if (pc==player::SEND && test_console::campaign_save && c.lr==test_console::campaign_save+4 &&
        unsigned(r[4])==3 && (play_time.on || getenv("D3_KEEP_QUEST"))) {
        unsigned before=saves_written;
        fprintf(stderr,"campaign save before quit at 68a174\n");
        invoke(0x6a8040,1,0,0,0);
        if (saves_written!=before+1) blocked("missing campaign save",0x68a174,0);
        campaign_saved=true;
    }
    if (hero->enter(pc,r[3],r[4],r[5],r[6])) return true;
    if (fixes->enter(pc,r[1],r[3])) {
        TRACE("replacement %08x\n",pc);
        return true;
    }
    return false;
}

static bool session_call(ppu_context& c,unsigned pc) {
    if (!links || !links->handles(pc)) return false;
    current_cpu=&c;
    if (pc==connection_base+44+8) {
        if (stored || play_time.on) released=updates;
        if (play_time.on && connections) --connections;
    }
    unsigned slot=(pc-connection_base-44)/8;
    unsigned size=c.gpr[5];
    c.gpr[3]=links->run(pc,c.gpr[3],c.gpr[4],c.gpr[5]);
    if (slot==8 && c.gpr[3]) heartbeat("send",size);
    if (slot==9 && c.gpr[3]) heartbeat("flush",0);
    return true;
}
