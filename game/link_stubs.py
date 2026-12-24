"""Generate private x64 COFF stubs for symbols the full server link cannot resolve yet."""
import re

# LINK prints "__cdecl Name(" for a function. A variable that holds a function
# pointer shows "__cdecl*name" and a callback type argument "__cdecl(". The
# decorated form alone is ambiguous, since a digit after @@ can also be a
# repeated argument type.
FUNCTION = re.compile(r"__(?:cdecl|vectorcall) (?!\*)")
# Large enough for the null constants and group pointers the server reads.
DATA_BYTES = 4096


def classify(symbol, readable):
    if symbol.startswith("__imp_"):
        return "import"
    # LLVM's readable names end with the arguments of a function.
    if symbol.startswith("_Z"):
        return "code" if re.search(r"\)(?: const)?(?: \[clone .*\])?$", readable) else "data"
    if readable.startswith("variable "):  # LLVM's toolchain marks these itself.
        return "data"
    # Plain C names carry no type. The engine's C services are all functions.
    if not symbol.startswith("?") or FUNCTION.search(readable):
        return "code"
    return "data"


def signature(readable):
    """Reduce a readable function name to what the original console ABI compares.

    It ignores the return type and whether a type is a class, struct or enum."""
    match = re.search(r"__(?:cdecl|vectorcall) ([^(]+\(.*)$", readable)
    if not match:
        return None
    text = re.sub(r"\b(?:class|struct|enum|union) ", "", match[1].replace(" __ptr64", ""))
    return re.sub(r"\s*\*\s*const\b", " *", text).replace(" ", "")


def find_aliases(missing, defined):
    """Pair missing functions with the one definition that differs only in spelling.

    Both arguments map decorated to readable names."""
    bodies = {}
    for symbol, readable in defined.items():
        bodies.setdefault(signature(readable), set()).add(symbol)
    aliases = {}
    for symbol, readable in missing.items():
        key = signature(readable) if classify(symbol, readable) == "code" else None
        matches = bodies.get(key, set()) - {symbol} if key else set()
        if len(matches) == 1:
            aliases[symbol] = matches.pop()
    return aliases


def read_absent(text):
    """Read the reviewed list of services that a server does not have."""
    names = [line.strip() for line in text.splitlines() if line.strip() and not line.startswith("#")]
    if len(names) != len(set(names)):
        raise ValueError("Repeated name in the absent service list")
    return set(names)


def find_absent(symbols, names):
    """Select missing functions on that list. A zero result must fit in a register."""
    found = {}
    for symbol, readable in symbols.items():
        match = re.search(r"^(.*)__(?:cdecl|vectorcall) ([^(]+)\(", readable)
        if classify(symbol, readable) != "code" or not match or match[2] not in names:
            continue
        result = match[1].strip()
        if result.endswith("&") or re.search(r"\b(?:class|struct) [^*]*$", result):
            raise ValueError(f"{match[2]} returns an object and needs a real body")
        found[symbol] = match[2]
    return found


def quote(text):
    if any(ord(char) < 32 or ord(char) > 126 for char in text):
        raise ValueError("Unexpected character in a symbol name")
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def generate(symbols, aliases=None, absent=()):
    """Return assembly that defines every symbol in a {decorated: readable} map.

    Aliases forward to an existing body instead of stopping the process. Absent
    services return zero."""
    code, data, names, listed = [], [], [], []
    for i, (symbol, readable) in enumerate(sorted(symbols.items())):
        kind = classify(symbol, readable)
        if aliases and symbol in aliases:
            code += [f"    .globl {quote(symbol)}", f"{quote(symbol)}:", f"    jmp {quote(aliases[symbol])}"]
            continue
        if symbol in absent:
            code += [f"    .globl {quote(symbol)}", f"{quote(symbol)}:", "    xorps %xmm0, %xmm0",
                     "    xorl %eax, %eax", "    ret"]
            continue
        names += [f"stub_name_{i}:", f"    .asciz {quote(readable)}"]
        if kind == "data":
            data += ["    .p2align 4", f"    .globl {quote(symbol)}", f"{quote(symbol)}:",
                     f"    .zero {DATA_BYTES}"]
            listed.append(f"    .quad stub_name_{i}")
            continue
        label = f"stub_code_{i}" if kind == "import" else symbol
        if kind == "code":
            code += [f"    .globl {quote(symbol)}"]
        # Keep the first argument in rdx. A constructor returns it.
        code += [f"{quote(label)}:", "    movq %rcx, %rdx", f"    leaq stub_name_{i}(%rip), %rcx",
                 f"    movl ${int(symbol.startswith('??0'))}, %r8d", "    jmp d3_unimplemented"]
        if kind == "import":
            names += ["    .p2align 3", f"    .globl {quote(symbol)}", f"{quote(symbol)}:",
                      f"    .quad {quote(label)}"]
    return "\n".join([
        "# Generated for one private link. Do not commit.",
        "    .text", *code, "    .bss", *data,
        '    .section .rdata,"dr"', *names, "    .p2align 3",
        "    .globl d3_stub_data", "d3_stub_data:", *listed, "    .quad 0", ""])
