// Opt-in deterministic test inputs. Never consult the machine clock.
#include <chrono>
#include <map>
// One wall-time sample anchors the calendar to the same monotonic source
// as the timebase, waits and system time. Reads never advance play time.
struct PlayClock {
    using Steady=std::chrono::steady_clock;
    bool on=false;
    Steady::time_point origin;
    uint64_t unix_start=0;
    void start() {
        using namespace std::chrono;
        origin=Steady::now();
        unix_start=duration_cast<microseconds>(system_clock::now().time_since_epoch()).count();
        on=true;
    }
    uint64_t us() const {
        return std::chrono::duration_cast<std::chrono::microseconds>(Steady::now()-origin).count();
    }
};
static PlayClock play_time;

struct TestCounter {
    unsigned mode=0;
    uint64_t reads=0;
    std::map<unsigned,unsigned> sites;
    static constexpr uint64_t hz=79800000;
    bool allow(unsigned pc) { return ++sites[pc]<=1000; }
    uint64_t system_us() { return next()*5/399; }
    uint64_t elapsed() const { return play_time.on ? play_time.us() : reads*1000; }
    uint64_t next() {
        if (play_time.on) return 3600*hz + play_time.us()*399/5;
        if (mode==1) return 3600*hz + reads++*79800;
        if (mode==2) return 259200*hz + reads++*23940;
        throw std::runtime_error("no test counter");
    }
};

struct TestClock {
    char mode=0;
    static constexpr uint64_t epoch=50491123200000000ull;
    static constexpr uint64_t limit=315537897600000000ull;
    static void put_date(unsigned a,uint64_t tick) {
        using namespace std::chrono;
        if (tick>=limit) throw std::runtime_error("test clock date out of range");
        const auto t=sys_days{year{1}/1/1}+microseconds{static_cast<int64_t>(tick)};
        auto date=floor<days>(t);
        year_month_day ymd{date};
        hh_mm_ss tod{t-date};
        vm_write16(a,int(ymd.year()));
        vm_write16(a+2,unsigned(ymd.month()));
        vm_write16(a+4,unsigned(ymd.day()));
        vm_write16(a+6,tod.hours().count());
        vm_write16(a+8,tod.minutes().count());
        vm_write16(a+10,tod.seconds().count());
        vm_write32(a+12,tod.subseconds().count());
    }
    static uint64_t get_date(unsigned a) {
        using namespace std::chrono;
        unsigned y=vm_read16(a),m=vm_read16(a+2),d=vm_read16(a+4);
        unsigned h=vm_read16(a+6),mi=vm_read16(a+8),s=vm_read16(a+10),us=vm_read32(a+12);
        year_month_day date{year{int(y)},month{m},day{d}};
        if (!y || y>9999 || m>12 || d>31 || !date.ok() || h>=24 || mi>=60 || s>=60 || us>=1000000)
            throw std::runtime_error("invalid test clock calendar input");
        return duration_cast<microseconds>(sys_days{date}-sys_days{year{1}/1/1}
               +hours{h}+minutes{mi}+seconds{s}+microseconds{us}).count();
    }
    uint64_t tick() const {
        if (play_time.on) return 62135596800000000ull+play_time.unix_start+play_time.us();
        if (!mode) throw std::runtime_error("no calendar clock");
        return mode=='A'?63492595200000000ull:63541026855678901ull;
    }
    bool accepts(unsigned nid,unsigned a) const {
        if (!mode) return false;
        switch (nid) {
        case 0x9dafc0d9: case 0x99b13034: case 0xe7086f05:
        case 0x5f68c268: case 0xc7bdb7eb: case 0x2f010bfa: return true;
        case 0x40e895d3: return a==0x111 || a==0x116 || a==0x117;
        default: return false;
        }
    }
    void apply(unsigned nid,unsigned a,uint64_t b,uint64_t c) const {
        if (!accepts(nid,a)) throw std::runtime_error("unsupported test clock call");
        switch (nid) {
        case 0x9dafc0d9: vm_write64(a,tick()); break;
        case 0x99b13034: put_date(a,vm_read64(b)); break;
        case 0xe7086f05: {
            auto t=get_date(a);
            if (t<epoch) throw std::runtime_error("test clock before FILETIME epoch");
            vm_write64(b,(t-epoch)*10);
            break;
        }
        case 0x5f68c268: put_date(a,epoch+b/10); break;
        case 0xc7bdb7eb: vm_write64(b,get_date(a)); break;
        case 0x2f010bfa: vm_write64(a,vm_read64(b)+c*60000000ull); break;
        case 0x40e895d3: vm_write32(b,a==0x111?1:0); break;
        }
    }
};
