#pragma once
// Process control without the Windows headers, which clash with engine types.
[[noreturn]] void stop_process();
[[noreturn]] void end_process(int code);
void pause_milliseconds(unsigned milliseconds);
void watch_crashes();
void stage(const char* name);
const char* current_stage();
void list_stub_data();
