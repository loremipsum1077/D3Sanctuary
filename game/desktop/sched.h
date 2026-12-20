#pragma once
// Only the yield used by one-time initialization in the protobuf runtime.
extern "C" __declspec(dllimport) int __stdcall SwitchToThread(void);
inline int sched_yield() { return SwitchToThread() ? 0 : 0; }
