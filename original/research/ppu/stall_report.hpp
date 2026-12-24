// Play only. The guest thread owns all containers and guest memory.
// Publish a bounded copy. Neither the timer nor the writer follows live pointers.
struct StallSample {
    struct Wait { unsigned id; char reason[128]; uint64_t deadline; };
    Wait waits[64];
    unsigned threads,tid,world,phase,pc,depth,stack[128],cuts;
    decltype(last_cuts) history;
    Recent<50> incoming,outgoing;
    ppu_context cpu;
};
static StallSample sample_slot;
static SRWLOCK sample_lock=SRWLOCK_INIT;

static void capture_stall(ppu_context& cpu,unsigned pc) {
    static StallSample s; // Only the running guest writes this scratch copy.
    s.cpu=cpu;
    s.pc=pc;
    s.tid=schedule.current;
    s.world=fault_world;
    s.phase=stage;
    s.incoming=received_types;
    s.outgoing=sent_types;
    s.cuts=cut_count;
    memcpy(s.history,last_cuts,sizeof(last_cuts));
    s.threads=0;
    for (auto id:schedule.order) {
        if (s.threads==64) break;
        auto& w=s.waits[s.threads++];
        auto it=schedule.waiting.find(id);
        w.id=id;
        strncpy_s(w.reason,it==schedule.waiting.end() ? "runnable" : it->second.c_str(),_TRUNCATE);
        w.deadline=deadlines.contains(id) ? deadlines.at(id) : 0;
    }
    unsigned sp=cpu.gpr[1],caller,lr;
    s.depth=0;
    for (unsigned i=0;i<128 && sp && frame_word(sp,caller);++i) {
        if (caller<=sp || caller>0xffffffe0 || caller%16 || !frame_word(caller+16,lr)) break;
        if (lr && !(lr&3) && lr<0x1000000) s.stack[s.depth++]=lr;
        sp=caller;
    }
    if (!TryAcquireSRWLockExclusive(&sample_lock)) return;
    sample_slot=s;
    ReleaseSRWLockExclusive(&sample_lock);
    sample_due=false;
}

static constexpr unsigned stall_limit=30000, quit_grace=10000;
static std::atomic_uint64_t recovery_ms;
static std::atomic_uint report_pc;
static std::atomic_uint64_t report_tick, report_ms;
static std::atomic_bool write_stall;
static unsigned test_pause;
static bool freeze_after_save;

static void test_stall(ppu_context& cpu,unsigned pc) {
    if (!test_pause || (freeze_after_save && !saves_written)) return;
    capture_stall(cpu,pc);
    auto delay=test_pause;
    test_pause=0;
    fprintf(stderr,"test update pause %u ms\n",delay);
    Sleep(delay);
}

// Never hold the guest's stderr stream lock while writing diagnostics.
static void stall_log(const char* line) {
    DWORD written;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE),line,DWORD(strlen(line)),&written,nullptr);
}

static void write_snapshot() {
    StallSample s;
    AcquireSRWLockShared(&sample_lock);
    s=sample_slot;
    ReleaseSRWLockShared(&sample_lock);
    FILE* out=fopen("stall.txt","w");
    if (out) {
        fprintf(out,"no completed game update for %llu ms (awake observation time), completed %llu\n",
                report_ms.load(),report_tick.load());
        fprintf(out,"snapshot at a guest boundary, may predate the stall\n"
                    "last guest boundary %08x sampled boundary %08x guest thread %08x\n"
                    "last world object %08x stage %u\n",report_pc.load(),s.pc,s.tid,s.world,s.phase);
        s.incoming.print(out,"client to server");
        s.outgoing.print(out,"server to client");
        fprintf(out,"recent cuts\n");
        for (unsigned i=s.cuts>16 ? s.cuts-16 : 0;i<s.cuts;++i) fputs(s.history[i%16],out);
        for (unsigned i=0;i<s.threads;++i) {
            auto& w=s.waits[i];
            fprintf(out,"thread %08x %s%s",w.id,w.id==s.tid ? "current " : "",w.reason);
            if (w.deadline) fprintf(out," deadline %llu",w.deadline);
            fputc('\n',out);
        }
        print_cpu(out,s.cpu);
        for (unsigned i=0;i<s.depth;i++) fprintf(out,"%08x\n",s.stack[i]);
        fclose(out);
    }
    stall_log(out ? "no completed game update for 30 seconds, see stall.txt\n"
                  : "no completed game update for 30 seconds, cannot write stall.txt\n");
}

// Separate I/O from both the update thread and the quit deadline.
static void stall_writer() {
    for (;;) {
        if (write_stall.exchange(false)) write_snapshot();
        if (auto ms=recovery_ms.exchange(0)) {
            char line[96];
            snprintf(line,sizeof(line),"updates resumed after %llu ms of observed stall\n",ms);
            stall_log(line);
        }
        Sleep(100);
    }
}

static uint64_t awake_ms() {
    ULONGLONG value=0;
    QueryUnbiasedInterruptTime(&value); // excludes suspend and hibernation
    return value/10000;
}
static void watch_updates() {
    auto last=awake_ms(), count=completed.load();
    uint64_t idle=0, grace=0;
    for (;;) {
        Sleep(250);
        auto now=awake_ms(), elapsed=now-last;
        last=now;
        auto current=completed.load();
        if (current!=count || !in_game) {
            if (idle>=stall_limit && current!=count) recovery_ms=idle;
            idle=grace=0;
            count=current;
        } else if (elapsed<=2000) { // a stopped watcher cannot attest to a stall
            if (idle<stall_limit && idle+elapsed>=stall_limit) {
                report_pc=boundary_pc.load();
                report_tick=current;
                report_ms=idle+elapsed;
                write_stall=true;
            }
            idle+=elapsed;
            if (idle>=stall_limit && quitting) {
                grace+=elapsed;
                if (grace>=quit_grace && in_game && completed==count)
                    TerminateProcess(GetCurrentProcess(),3);
            }
        }
        if (in_game) sample_due=true;
    }
}

static void start_watch() {
    if (auto mode=getenv("D3_TEST_STALL")) {
        if (!strcmp(mode,"freeze")) test_pause=INFINITE;
        if (!strcmp(mode,"after-save")) { test_pause=INFINITE; freeze_after_save=true; }
        if (!strcmp(mode,"pause")) test_pause=33000;
    }
    std::thread(stall_writer).detach();
    std::thread(watch_updates).detach();
}
