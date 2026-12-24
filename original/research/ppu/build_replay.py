"""Build a private console from batch.py + audit.py output.

With clang-cl this needs the x64 tools of Visual Studio. With llvm-mingw's clang++ it needs
nothing else."""
import csv
import json
import os
import subprocess
import sys
from collections import deque
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from batch import OUT, GEN, check_upstream, load
from audit import issue

HERE = Path(__file__).resolve().parent
BUILD = OUT / "console"


def guard_direct(line):
    """Observe just the bytes read by partial vector loads, and the dcbz store."""
    if "vm_base" not in line or 'extern "C"' in line:
        return line
    if "uint8_t* m = vm_base" in line:
        if "m[sh + i]" in line:
            access = "direct_access((uint32_t)ea,16-sh,false); "
        elif "m[i - (int)(16u - sh)]" in line:
            access = "direct_access((uint32_t)ea-sh,sh,false); "
        else:
            raise ValueError("unknown vector load")
        return line.replace("uint8_t* m =", access+"uint8_t* m =")
    if "memset(vm_base + (uint32_t)ea, 0, 128)" in line:
        return line.replace("memset(", "direct_access((uint32_t)ea,128,true); memset(")
    raise ValueError("unrecognized direct VM access")


def instrument(path):
    dest = BUILD / path.name
    code = path.read_text("latin1")
    if "table" in path.name:
        dest.write_text(code, "latin1")
        return dest
    sites = deque()
    calls = deque()
    lines = ['#include "script_errors.hpp"',
             'extern "C" jmp_buf& script_save(ScriptJumps::Buffer&,unsigned,unsigned);',
             'extern "C" void script_leave(ScriptJumps::Buffer&);',
             'extern "C" void script_check(unsigned);',
             'extern "C" void script_jump(unsigned);',
             'extern "C" void direct_access(unsigned,unsigned,bool);',
             'extern "C" bool animation_guard(void*, unsigned);',
             'extern "C" bool world_entry(void*, unsigned);',
             'extern "C" void cold_boundary(void*, unsigned);',
             'extern "C" bool cold_cut(void*, unsigned);',
             'extern "C" void replay_sc(void*, unsigned);',
             'extern "C" unsigned long long read_timebase(void*, unsigned);',
             'extern "C" void blocked(const char*, unsigned, unsigned);',
             'extern "C" void walk_step(unsigned, unsigned, unsigned, void*);']
    # Log the original walk decisions after these calls, before either snap.
    walk_returns = {"00805DF4", "00805E28", "00806074", "008060C0",
                    "004CA770", "004CA7C0", "004CA880"}
    lines.append('extern "C" void walk_probe(void*, unsigned);')
    # Protected functions, their setjmp sites and Lua state registers.
    handlers = {"009269EC": ("926a2c", 29), "00927724": ("9278c4", 31),
                "009279B4": ("927a28", 30)}
    saved, retired = [], []
    entry = None
    for line in code.splitlines():
        line = guard_direct(line)
        if line.startswith("void func_"):
            if sites or calls:
                raise ValueError((sites,calls))
            entry = line[10:18]
            if entry in handlers:
                line += "\n    ScriptJumps::Buffer handler;"
            if 0x1b000 <= int(entry,16) < 0x3ab000 or entry in (
                    "003FFA1C","00619F5C","0001AA10","008D7FF4","00400D28",
                    "0080C45C","008D9FF0","0047F678","006CC040","0068B610","006CF878",
                    "004EBC5C","0069C570","00425704","00B1193C","006802B4","0069C8B8"):
                line += f"\n    if (world_entry(ctx,0x{entry})) return;"
            if entry == "00801880":
                line += "\n    cold_boundary(ctx,0x801880);"
            if entry == "000BD174":
                line += "\n    cold_boundary(ctx,0xbd174);"
            if entry == "003FEF0C":
                line += "\n    cold_boundary(ctx,0x3fef0c);"
            if entry in ("00918400","001C5D1C"):
                line += f"\n    if (cold_cut(ctx,0x{entry})) return;"
            calls = deque(syscalls.get(int(entry,16), ()))
            sites = deque(events.get(entry, []))
        elif "ppu_timebase_now()" in line:
            label = lines[-1]
            if not label.startswith("loc_") or not label.endswith(":"):
                raise ValueError("missing timebase site")
            pc = int(label[4:-1],16)
            # Preserve the lift's upper-word extraction for mftbu.
            line = line.replace("ppu_timebase_now()",f"read_timebase(ctx,0x{pc:x})")
        elif "lv2_syscall(ctx);" in line:
            line = line.replace("lv2_syscall(ctx);",
                                f"replay_sc(ctx,0x{calls.popleft():x});")
        elif line.startswith("    ") and (kind := issue(line)):
            pc, expected = sites.popleft()
            if kind != expected:
                raise ValueError((pc, line))
            if kind == "indirect":
                if f"ctx->lr = 0x{int(pc,16)+4:08X};" not in line:
                    raise ValueError(line)
            elif kind == "table-default":
                line = line.replace("default: ps3_indirect_call(ctx);",
                                    f'default: blocked("table-default",0x{pc},ctx->ctr);')
                if "ps3_indirect_call" in line:
                    raise ValueError(line)
            else:
                reason = "ignored trap" if kind=="/* trap:" else kind
                line = f'        blocked("{reason}",0x{pc},0);'
        if "ctx->lr = 0x00010514; func_0002DC3C(ctx)" in line:
            lines.append("        cold_boundary(ctx,0x10510);")
        # setjmp must run in the frame that it returns to. The guest side has
        # already saved or restored the registers, including r3.
        if "func_00B4D9F4(ctx);" in line:
            site, _ = handlers[entry]
            saved.append(entry)
            lines.append(f"        {{ jmp_buf& host_jump = script_save(handler,ctx->gpr[3],0x{site});")
            line += " setjmp(host_jump); }"
        # Retire on both paths where Lua restores the previous error link.
        if entry in handlers and line.strip() == (
                f"vm_write32(ctx->gpr[{handlers[entry][1]}] + 0x70, ctx->gpr[3]);"):
            retired.append(entry)
            line += " script_leave(handler);"
        if "func_00B4DB18(ctx);" in line:
            lines.append("        { unsigned guest_jump = ctx->gpr[3]; script_check(guest_jump);")
            line += " script_jump(guest_jump); }"
        # capture_patch.GUARDS. Keep both original continuations in the lift.
        if line.endswith("goto loc_0047F0A8;") and lines[-3]=="loc_0047ED38:":
            lines.append("        if (animation_guard(ctx,0x47ed3c)) goto missing_release;")
        if line.endswith("goto loc_0047ED78;") and "0047F0A8" in lines[-1]:
            line += "\nmissing_release:"
        lines.append(line)
        if "ctx->lr = 0x00" in line:
            lr = line.split("ctx->lr = 0x",1)[1][:8]
            if lr in walk_returns:
                lines.append(f"        walk_probe(ctx,0x{lr});")
            elif lr in ("00805F60","00806180"):
                lines.insert(-1,f"        walk_probe(ctx,0x{lr});")
        if "ctx->lr = 0x0047E6DC; func_0061229C(ctx)" in line:
            lines.append("        if (animation_guard(ctx,0x47e6dc)) goto missing_add;")
        if line.endswith("goto loc_0047E9F8;"):
            lines.append("missing_add:")
        if "ctx->lr = 0x00683A3C; func_0005E3C0(ctx)" in line:
            lines.insert(-1,"        cold_boundary(ctx,0x683a38);")
        if "ctx->lr = 0x00683B5C; func_00454CC0(ctx)" in line:
            lines.append("        cold_boundary(ctx,0x683b5c);")
        if "ctx->lr = 0x003FFC5C; func_006839E0(ctx)" in line:
            lines.append("        cold_boundary(ctx,0x3ffc5c);")
        if "ctx->lr = 0x00802B1C; func_00801880(ctx)" in line:
            lines.insert(-1,"        cold_boundary(ctx,0x802b18);")
        if line == "loc_00688EA4:":
            lines.append("        cold_boundary(ctx,0x688ea4);")
        if line.endswith("goto loc_00688EA4;"):
            lines.insert(-1,"        cold_boundary(ctx,0x6890e0);")
        if "ctx->lr = 0x0068D544; func_00689528(ctx)" in line:
            lines.insert(-1,"        cold_boundary(ctx,0x68d540);")
            lines.append("        cold_boundary(ctx,0x68d544);")
        if entry=="00680A08" and "ctx->gpr[3] = vm_read32(ctx->gpr[24] + 0x264);" in line:
            lines.insert(-1,"        cold_boundary(ctx,0x680c98);")
        if "ctx->lr = 0x00804BE4; func_006802B4(ctx)" in line:
            lines.append("        cold_boundary(ctx,0x804be4);")
        if "ctx->lr = 0x0069CB94; func_00730440(ctx)" in line:
            lines.append("        cold_boundary(ctx,0x69cb94);")
        if "ctx->lr = 0x006828A0; func_00680A08(ctx)" in line:
            lines.append("        cold_boundary(ctx,0x6828a0);")
        if line.startswith("loc_0080EA74:"):
            lines.append("        cold_boundary(ctx,0x80ea74);")
        if "ctx->lr = 0x006A80C0; func_004024EC(ctx)" in line:
            lines.append("        cold_boundary(ctx,0x6a80c0);")
        if "ctx->lr = 0x006A81E8; func_0069C570(ctx)" in line:
            lines.insert(-1,"        cold_boundary(ctx,0x6a81e4);")
            lines.append("        cold_boundary(ctx,0x6a81e8);")
        if line == "loc_0047F678:":
            lines.append("        cold_boundary(ctx,0x47f678);")
        if "ctx->gpr[4]" in line and entry == "006CC040" and "ctx->gpr[4] = vm_read32(ctx->gpr[29] + 0x180);" in line:
            lines.append("        cold_boundary(ctx,0x6cc118);")
        if line in ("loc_00010DA8:", "loc_00454D34:"):
            lines.append(f"        cold_boundary(ctx,0x{line[4:-1]});")
        if line in ("loc_00454CF4:", "loc_00454D34:"):
            phase = int(line=="loc_00454D34:")
            lines.append(f"        walk_step({phase},ctx->gpr[29],ctx->gpr[31],ctx);")
    if sites or calls:
        raise ValueError((sites,calls))
    if saved != retired:
        raise ValueError(("unpaired script handlers", saved, retired))
    dest.write_text("\n".join(lines), "latin1")
    return dest


def compile_one(source):
    obj = BUILD / (source.stem + ".obj")
    subprocess.run([*flags, "-c", source, "-o", obj] if mingw else [*flags, "/c", "/Fo"+str(obj), source], check=True)
    return obj


if __name__ == "__main__":
    upstream, clang, elf = sys.argv[1:4]
    load(elf)  # Check reference hash before using the file-backed text.
    image = Path(elf).read_bytes()
    syscalls = {}
    for bound in json.loads((OUT/"bounds.json").read_text()):
        start = bound["start"]
        syscalls[start] = [pc for pc in range(start,bound["end"],4)
                           if image[pc-65536:pc-65532]==b"\x44\x00\x00\x02"]
    check_upstream(upstream)
    BUILD.mkdir(exist_ok=True)
    optimized = "--optimized" in sys.argv
    if optimized:
        BUILD = OUT / "optimized"
        BUILD.mkdir(exist_ok=True)
    flags = [clang, "/nologo","/std:c++20","/EHsc","/Od","/w","/bigobj","/I"+str(GEN),"/I"+str(HERE),
             "/I"+str(Path(upstream)/"runtime/ppu")]
    if optimized:
        flags[flags.index("/Od")] = "/O2"
        flags += ["/fp:strict","/clang:-fno-strict-aliasing","/clang:-fwrapv"]
    mingw = "++" in Path(clang).stem
    if mingw:
        flags = [clang, "-std=c++20", "-w", "-D_WIN32_WINNT=0x0A00", "-I"+str(GEN), "-I"+str(HERE), "-I"+str(Path(upstream)/"runtime/ppu"),
                 *(("-O2","-ffp-model=strict","-fno-strict-aliasing","-fwrapv") if optimized else ("-O0",))]
    events = {}
    with (OUT/"issues.csv").open() as f:
        for row in csv.DictReader(f):
            events.setdefault(row["entry"], []).append((row["pc"], row["kind"]))
    paths = sorted(GEN.glob("*.cpp"))
    if len(paths) != 97:
        raise ValueError("expected all 97 units")
    with ThreadPoolExecutor(max(4, (os.cpu_count() or 4)//2)) as pool:
        objects = list(pool.map(lambda p: compile_one(instrument(p)), paths))
    header = paths[0].read_text("latin1").split("void func_",1)[0]
    host = BUILD/"host.cpp"
    helpers = (HERE/"fixture.cpp").read_text().split("using Hook")[0]
    helpers = helpers.replace("T v = 0;", "observe(a,sizeof(T),false); T v = 0;")
    helpers = helpers.replace("T v) {", "T v) { observe(a,sizeof(T),true);")
    host.write_text(header + "\nstatic void observe(unsigned,unsigned,bool);\n" + helpers
                    + (HERE/"mutex.hpp").read_text()
                    + (HERE/"test_clock.hpp").read_text()
                    + (HERE/"kernel.hpp").read_text()
                    + (HERE/"replay.cpp").read_text(), "latin1")
    host = compile_one(host)
    if mingw:                           # the libraries that MSVC's pragmas name, and no DLL of the toolchain
        subprocess.run([*flags, host, *objects, "-o", BUILD/"replay.exe", "-static", "-Wl,--stack,16777216",
                        "-lbcrypt", "-lws2_32"], check=True)
    else:
        subprocess.run([*flags, host, *objects, "/Fe"+str(BUILD/"replay.exe"), "/link", "/STACK:16777216"], check=True)
