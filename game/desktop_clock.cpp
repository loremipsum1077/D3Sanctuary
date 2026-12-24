#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>
#include <type_traits>
#include "clock_types.inc"
#ifdef D3_FULL_LINK
#include "full_stubs.hpp"
#endif

// Only elapsed time and sleeps. Game ticks remain under simulation control.
int64_t desktop_ticks() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

namespace nn::os {
int64_t GetSystemTickFrequency() { return 1000000000; }
Tick GetSystemTick() { return Tick{desktop_ticks()}; }
TimeSpan ConvertToTimeSpan(Tick tick) {
    static_assert(sizeof(TimeSpan) == sizeof(int64_t) && std::is_trivially_copyable_v<TimeSpan>);
    TimeSpan span;
    std::memcpy(&span, &tick.m_Tick, sizeof(span));
    return span;
}
void SleepThread(TimeSpan delay) {
#ifdef D3_FULL_LINK
    // The engine's own Sleep ends here. Wait as exactly as the rest of the server.
    if (delay.GetNanoSeconds() > 0) pause_milliseconds(unsigned((delay.GetNanoSeconds() + 999999) / 1000000));
#else
    if (delay.GetNanoSeconds() > 0)
        std::this_thread::sleep_for(std::chrono::nanoseconds(delay.GetNanoSeconds()));
#endif
}
}

#ifdef D3_OFFLINE_FIXTURE
#include "BlizzardCore/Include/Blizzard/Hardware.h"
bool check_clock() {
    using namespace nn::os;
    const auto before = GetSystemTick().m_Tick;
    SleepThread(ConvertToTimeSpan(Tick{1000000}));
    return GetSystemTick().m_Tick > before &&
           ConvertToTimeSpan(Tick{GetSystemTickFrequency()}).GetSeconds() == 1 &&
           Blizzard::Hardware::CpuSpeed() == GetSystemTickFrequency();
}
#endif
