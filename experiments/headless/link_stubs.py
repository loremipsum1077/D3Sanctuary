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
    # Plain C names carry no type. The engine's C services are all functions.
    if not symbol.startswith("?") or FUNCTION.search(readable):
        return "code"
    return "data"


def quote(text):
    if any(ord(char) < 32 or ord(char) > 126 for char in text):
        raise ValueError("Unexpected character in a symbol name")
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def generate(symbols):
    """Return assembly that defines every symbol in a {decorated: readable} map."""
    code, data, names, listed = [], [], [], []
    for i, (symbol, readable) in enumerate(sorted(symbols.items())):
        kind = classify(symbol, readable)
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
