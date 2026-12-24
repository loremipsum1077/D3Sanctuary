// Runtime for the generated stubs. Each one names itself here.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "full_stubs.hpp"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" const char* const d3_stub_data[];

namespace {
// Only for surveying what lies behind a blocker. Results after the first
// skipped call are not evidence of working behavior.
bool skipping() {
    static const bool enabled = [] {
        size_t length = 0;
        char value[4] = {};
        return !getenv_s(&length, value, sizeof value, "D3_STUB_SKIP") && !std::strcmp(value, "1");
    }();
    return enabled;
}

const char* stage_name = "process";

// Print offsets inside this image for lookup in the private link map.
void print_frames(CONTEXT context) {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for (int depth = 0; depth < 40 && context.Rip; ++depth) {
        std::fprintf(stderr, "  frame image+%llx\n", context.Rip - base);
        DWORD64 image = 0, establisher = 0;
        void* handler = nullptr;
        auto* entry = RtlLookupFunctionEntry(context.Rip, &image, nullptr);
        if (entry) {
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, context.Rip, entry, &context, &handler, &establisher, nullptr);
        } else {  // Leaf functions and generated stubs keep the return address on top.
            context.Rip = *reinterpret_cast<DWORD64*>(context.Rsp);
            context.Rsp += 8;
        }
    }
    std::fflush(stderr);
}

LONG WINAPI report_crash(EXCEPTION_POINTERS* info) {
    std::fprintf(stderr, "crash: stage=%s code=%08lx\n", stage_name, info->ExceptionRecord->ExceptionCode);
    print_frames(*info->ContextRecord);
    stop_process();
}

constexpr size_t capacity = 4096;
std::atomic<const char*> seen[capacity];

bool first_call(const char* name) {
    for (auto& slot : seen) {
        const char* current = nullptr;
        if (slot.compare_exchange_strong(current, name)) return true;
        if (current == name) return false;
    }
    return false;
}
}

extern "C" void* d3_unimplemented(const char* name, void* self, int constructor) {
    if (first_call(name)) {
        std::fprintf(stderr, "unimplemented: %s stage=%s\n", name, stage_name);
        CONTEXT here;
        RtlCaptureContext(&here);
        print_frames(here);
    }
    if (skipping()) return constructor ? self : nullptr;
    stop_process();
}

[[noreturn]] void stop_process() {
    std::fflush(nullptr);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    std::abort();
}

[[noreturn]] void end_process(int code) {
    std::fflush(nullptr);
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
    std::abort();
}

// Sleep() ends on Windows' timer tick, by default every 15.6 ms, so a pause of
// 16 ms could last 31. The server then missed ticks and the game ran slow.
void pause_milliseconds(unsigned milliseconds) {
    struct Timer {
        HANDLE handle =
            CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        ~Timer() { if (handle) CloseHandle(handle); }
    };
    thread_local Timer timer;
    LARGE_INTEGER due;
    due.QuadPart = -10000ll * milliseconds;  // Relative, in units of 100 ns.
    if (!milliseconds || !timer.handle ||
        !SetWaitableTimer(timer.handle, &due, 0, nullptr, nullptr, FALSE) ||
        WaitForSingleObject(timer.handle, INFINITE) != WAIT_OBJECT_0)
        Sleep(milliseconds);  // Windows before 10 1803 has no such timer.
}
void watch_crashes() { SetUnhandledExceptionFilter(report_crash); }
const char* current_stage() { return stage_name; }
void stage(const char* name) {
    stage_name = name;
    std::fprintf(stderr, "stage: %s\n", name);
    std::fflush(stderr);
}

void list_stub_data() {
    size_t count = 0;
    for (auto* name = d3_stub_data; *name; ++name, ++count)
        std::fprintf(stderr, "zeroed data: %s\n", *name);
    std::fprintf(stderr, "zeroed data total=%zu\n", count);
}
