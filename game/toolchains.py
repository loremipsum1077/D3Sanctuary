"""The two compilers that can build the full link.

Msvc is clang-cl with Microsoft's linker, headers and libraries. Llvm is the
llvm-mingw package, which needs nothing else and may be shared, so TownPortal
uses it on the player's PC. Both take the same clang-cl flags."""
import os
from pathlib import Path
import re
import subprocess

from link_inventory import family, inventory
from link_stubs import find_absent, find_aliases


def run(command, work):
    return subprocess.run(command, cwd=work, env={**os.environ, "VSLANG": "1033"},
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT)


class Msvc:
    needs_aliases = True

    def __init__(self, compiler):
        self.start = [compiler, "--driver-mode=cl", "--target=x86_64-pc-windows-msvc"]

    def compile(self, flags, source, obj):
        return [*self.start, "/nologo", "/w", "/c", *flags, "/Fo" + str(obj), str(source)]

    def link(self, work, objects, output):
        response = work / "objects.rsp"
        response.write_text("\n".join(objects), encoding="ascii")
        return run(["link.exe", "/nologo", "/opt:noref", "/incremental:no", "/subsystem:console",
                    "/stack:8388608", "/debug:full", "/map:" + output + ".map", "/out:" + output,
                    "@" + response.name, "kernel32.lib", "synchronization.lib", "ws2_32.lib"], work)

    def missing(self, log, objects, work):
        return inventory(log, objects)["symbols"]

    def absent(self, names, listed):
        return find_absent(names, listed)

    def aliases(self, work, executable, names):
        """Forward missing functions that differ from a definition only in spelling."""
        wanted = {symbol.partition("@@")[0] for symbol in names if symbol.startswith("?") and symbol[1] != "?"}
        found = set()
        for line in (work / (executable + ".map")).read_text(errors="replace").splitlines():
            match = re.match(r"\s+[0-9a-f]{4}:[0-9a-f]{8}\s+(\?\S+)\s+[0-9a-f]{16}\s", line)
            if match and match[1].partition("@@")[0] in wanted and match[1] not in names:
                found.add(match[1])
        (work / "names.txt").write_text("\n".join(sorted(found)), encoding="ascii")
        text = subprocess.run(["undname.exe", "names.txt"], cwd=work, check=True, capture_output=True,
                              text=True, env={**os.environ, "VSLANG": "1033"}).stdout.splitlines()
        readable = [line.strip() for line in text if "__cdecl " in line or "__vectorcall " in line]
        if len(readable) != len(found):
            raise ValueError("Review the undecorated definition names")
        return find_aliases(names, dict(zip(sorted(found), readable)))


UNDEFINED = re.compile(r"error: undefined symbol: (\S+)$")
REFERENCE = re.compile(r">>> referenced by (?:.*[(\\/])?([^\s:()\\/]+\.obj)")


class Llvm:
    # Its names hold neither return types nor class or struct, so spellings agree.
    needs_aliases = False

    def __init__(self, folder):
        self.bin = Path(folder).resolve() / "bin"

    def tool(self, name):
        return str(self.bin / (name + ".exe"))

    def compile(self, flags, source, obj):
        # The recovered code casts pointers to 32-bit integers, which clang-cl allows too.
        command = ["-w", "-fms-extensions", "-fno-strict-aliasing", "-ffunction-sections", "-fdata-sections"]
        plain = Path(source).suffix in (".c", ".s")
        items = iter(map(str, flags))
        for flag in items:
            if flag.startswith("/clang:"):
                command.append(flag[7:])
            elif flag == "/I":
                command += ["-I", next(items)]
            elif flag[:2] in ("/D", "/I"):
                command.append("-" + flag[1:])
            elif flag == "/O2":
                command.append("-O2")
            elif flag.startswith("/std:"):
                command += [] if plain else ["-std=" + flag[5:].replace("c++", "gnu++")]
            elif flag not in ("/EHsc", "/Gy", "/Gw"):
                raise ValueError("No equivalent for the flag " + flag)
        return [self.tool("clang" if plain else "clang++"), *command, "-c", str(source), "-o", str(obj)]

    def link(self, work, objects, output):
        response = work / "objects.rsp"
        # MinGW's start code sets up the last object's globals first. Tables in some
        # units copy pointers from others, so keep the order Microsoft's linker gives.
        response.write_text("\n".join(reversed(list(objects))), encoding="ascii")
        return run([self.tool("clang++"), "-static", "-Wl,--stack,8388608", "-Wl,--error-limit=0",
                    "-Wl,--no-demangle", "-Wl,-Map=" + output + ".map", "-o", output, "@" + response.name,
                    "-lws2_32", "-lsynchronization"], work)

    def missing(self, log, objects, work):
        symbols, current = {}, None
        for line in log.splitlines():
            if match := UNDEFINED.search(line):
                current = symbols.setdefault(match[1], {"name": match[1], "objects": set(), "files": set()})
            elif " error: " in line and "linker command failed" not in line:
                raise ValueError("Unexpected link error: " + line[:180])
            elif current and (match := REFERENCE.search(line)):
                current["objects"].add(objects.get(match[1], match[1]))
                current["files"].add(match[1])
        if not symbols:
            raise ValueError("The link failed without a missing name")
        read = subprocess.run([self.tool("llvm-cxxfilt")], input="\n".join(symbols), check=True,
                              capture_output=True, text=True).stdout.splitlines()
        if len(read) != len(symbols):
            raise ValueError("Review the readable names")
        for symbol, entry, name in zip(symbols, symbols.values(), read):
            # A plain name does not say what it is. Only variables are reached through .refptr.
            reference = f".refptr.{symbol}\0".encode()
            if not symbol.startswith("_Z") and any(reference in (work / file).read_bytes()
                                                   for file in entry.pop("files") if (work / file).is_file()):
                name = "variable " + name
            entry.pop("files", None)
            entry.update(name=name, family=family(name), objects=sorted(entry["objects"]))
        return symbols

    def absent(self, names, listed):
        found = {}
        for symbol, readable in names.items():
            name = readable.replace("(anonymous namespace)", "").partition("(")[0].split(" ")[-1]
            if symbol.startswith("_Z") and "(" in readable and name in listed:
                found[symbol] = name
        return found
