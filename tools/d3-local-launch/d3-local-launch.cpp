// d3-local-launch - start a locally owned Diablo III client against our own
// offline test server.
//
// The retail client pins the server certificate against its own signed trust
// list, so it drops the connection right after the TLS handshake when it talks
// to a server it does not recognise. For local protocol work we run our own
// copy of the client and relax that single trust check *in the memory of the
// process we start* - no file on disk is ever modified. The game's own TLS is
// otherwise untouched.
//
// This is strictly for an offline, loopback-only test server. Pointing a
// patched client at the real service, or signing in with a real account, can
// get that account banned. The launcher therefore refuses to run unless the
// hostnames the client uses for login all resolve to loopback (i.e. a hosts
// redirect to our own machine is in place) - see require_loopback_only().
//
// This file contains no game code, no game bytes and no certificate. The one
// location it changes is found at run time by scanning the loaded code for a
// byte pattern; nothing about that location is hard-coded as an address.
//
// Build (Developer prompt):  cl /EHsc /O2 d3-local-launch.cpp
//   or:                      clang++ -O2 d3-local-launch.cpp -o d3-local-launch.exe
//
// Usage:
//   d3-local-launch.exe --server 127.0.0.1 [--exe "<path to Diablo III64.exe>"]
//                       [--allow-missing-redirect] [-- <extra client flags>]
//
// --allow-missing-redirect only drops the DNS gate when every login hostname
// fails to resolve at all (fully offline); it never allows a real address.

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winternl.h>
#include <psapi.h>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

#pragma comment(lib, "ws2_32.lib")

// Login hostnames the retail client connects to. Redirecting these (e.g. via
// the Windows hosts file) to 127.0.0.1 is how our test server receives the
// connection; the gate below insists that redirect is actually active.
static const char *kLoginHosts[] = {
    "us.actual.battle.net",
    "eu.actual.battle.net",
    "kr.actual.battle.net",
};

// Entry signatures of the server-certificate verification routines. Each is a
// register-shuffle / prologue unique to one function; the bytes carry no secret
// and identify only where in our own running copy to apply the change. Found by
// pattern, never by a fixed address, so they survive the OS loading the image at
// a random base.
//
// The first entry is the method that returns the overall trust verdict for a
// server certificate; it is the one that must be relaxed. The other two are the
// internal helpers it may call down into, patched as a backstop in case the
// verdict is taken from a helper's return on some paths. `required` marks a
// signature that must be present (a version mismatch otherwise).
struct Target {
    const char *name;
    bool required;
    uint8_t sig[32];
};
static const Target kTargets[] = {
    {"verdict", true,
     {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48,
      0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7C, 0x24, 0x20, 0x41, 0x56,
      0x48, 0x83, 0xEC, 0x30, 0x45, 0x0F, 0xB6, 0xF1, 0x49, 0x8B}},
    {"trust-helper", false,
     {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48,
      0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xEC, 0x40, 0x49, 0x8B,
      0xF1, 0x49, 0x8B, 0xE8, 0x48, 0x8B, 0xFA, 0x48, 0x8B, 0xD9}},
    {"chain-fallback", false,
     {0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57,
      0x48, 0x8D, 0x6C, 0x24, 0xA0, 0x48, 0x81, 0xEC, 0x60, 0x01, 0x00,
      0x00, 0x48, 0x8B, 0x05, 0xA2, 0xB8, 0xA1, 0x00, 0x48, 0x33}},
};

// "mov al, 1 ; ret" - makes a verification routine report success. This is our
// own instruction, written only into the process we launched.
static const uint8_t kPatch[] = {0xB0, 0x01, 0xC3};

static const char *kDefaultExe =
    "C:\\Program Files (x86)\\Diablo III\\x64\\Diablo III64.exe";

static void fail(const char *msg) {
    fprintf(stderr, "d3-local-launch: %s (error %lu)\n", msg, GetLastError());
    ExitProcess(1);
}

// True if every resolved address for `host` is a loopback address. `any` is set
// if the name resolved to at least one address at all.
static bool host_is_loopback_only(const char *host, bool *any) {
    *any = false;
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    addrinfo *res = nullptr;
    if (getaddrinfo(host, nullptr, &hints, &res) != 0 || !res)
        return true; // could not resolve -> no real address exposed
    bool ok = true;
    for (addrinfo *p = res; p; p = p->ai_next) {
        *any = true;
        if (p->ai_family == AF_INET) {
            auto *a = reinterpret_cast<sockaddr_in *>(p->ai_addr);
            if (ntohl(a->sin_addr.s_addr) != INADDR_LOOPBACK) ok = false;
        } else if (p->ai_family == AF_INET6) {
            auto *a = reinterpret_cast<sockaddr_in6 *>(p->ai_addr);
            if (!IN6_IS_ADDR_LOOPBACK(&a->sin6_addr)) ok = false;
        } else {
            ok = false;
        }
    }
    freeaddrinfo(res);
    return ok;
}

// Hard safety gate: refuse to run unless the client's login hostnames point at
// loopback, so a patched client can never reach the real service.
static void require_loopback_only(const char *server, bool allow_missing) {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) fail("WSAStartup failed");

    bool any = false;
    if (!host_is_loopback_only(server, &any) || !any) {
        fprintf(stderr,
                "d3-local-launch: --server '%s' must resolve to loopback "
                "(127.0.0.1 / ::1). Refusing.\n",
                server);
        ExitProcess(2);
    }

    bool any_real = false;
    bool any_resolved = false;
    for (const char *h : kLoginHosts) {
        bool resolved = false;
        bool lb = host_is_loopback_only(h, &resolved);
        if (resolved) any_resolved = true;
        if (resolved && !lb) {
            fprintf(stderr,
                    "d3-local-launch: '%s' resolves to a NON-loopback address. "
                    "The client could reach the real service. Refusing. "
                    "Add a hosts redirect to 127.0.0.1 first.\n",
                    h);
            any_real = true;
        }
    }
    WSACleanup();

    if (any_real) ExitProcess(2);
    if (!any_resolved && !allow_missing) {
        fprintf(stderr,
                "d3-local-launch: none of the login hostnames resolve. Expected "
                "a hosts redirect to 127.0.0.1. Pass --allow-missing-redirect to "
                "run fully offline anyway.\n");
        ExitProcess(2);
    }
}

// Read the launched process's main-image base from its PEB. Reliable even
// before the loader has run (right after CREATE_SUSPENDED), when the module
// enumeration APIs are not yet usable.
static uintptr_t remote_image_base(HANDLE proc) {
    auto NtQuery = reinterpret_cast<NTSTATUS(NTAPI *)(
        HANDLE, PROCESSINFOCLASS, PVOID, ULONG, PULONG)>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"),
                       "NtQueryInformationProcess"));
    if (!NtQuery) fail("NtQueryInformationProcess not found");

    PROCESS_BASIC_INFORMATION pbi{};
    if (NtQuery(proc, ProcessBasicInformation, &pbi, sizeof(pbi), nullptr) != 0)
        fail("NtQueryInformationProcess failed");

    // PEB.ImageBaseAddress sits at offset 0x10 on x64.
    uintptr_t base = 0;
    SIZE_T got = 0;
    auto *peb = reinterpret_cast<uint8_t *>(pbi.PebBaseAddress);
    if (!ReadProcessMemory(proc, peb + 0x10, &base, sizeof(base), &got) ||
        got != sizeof(base))
        fail("could not read image base from PEB");
    return base;
}

// Find the executable code range [begin, end) inside the launched process by
// reading its PE headers from memory.
static void text_range(HANDLE proc, uintptr_t base, uintptr_t *begin,
                       uintptr_t *end) {
    uint8_t hdr[0x1000];
    SIZE_T got = 0;
    if (!ReadProcessMemory(proc, reinterpret_cast<void *>(base), hdr,
                           sizeof(hdr), &got))
        fail("could not read PE headers");

    auto dos = reinterpret_cast<IMAGE_DOS_HEADER *>(hdr);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS64 *>(hdr + dos->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if ((sec[i].Characteristics & IMAGE_SCN_CNT_CODE) ||
            (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)) {
            *begin = base + sec[i].VirtualAddress;
            *end = *begin + sec[i].Misc.VirtualSize;
            return;
        }
    }
    fail("no executable section found");
}

// Scan [begin, end) in the target for `sig` (length `len`); return its address
// or 0. Fails if the pattern matches more than once.
static uintptr_t find_sig(HANDLE proc, uintptr_t begin, uintptr_t end,
                          const uint8_t *sig, SIZE_T len) {
    const SIZE_T chunk = 1 << 20;
    std::vector<uint8_t> buf(chunk + len);
    uintptr_t found = 0;
    int hits = 0;
    for (uintptr_t a = begin; a < end;) {
        SIZE_T want = (SIZE_T)std::min<uintptr_t>(chunk + len, end - a);
        SIZE_T got = 0;
        if (!ReadProcessMemory(proc, reinterpret_cast<void *>(a), buf.data(),
                               want, &got) ||
            got < len) {
            a += chunk; // skip unreadable region
            continue;
        }
        for (SIZE_T i = 0; i + len <= got; i++) {
            if (memcmp(buf.data() + i, sig, len) == 0) {
                found = a + i;
                if (++hits > 1) fail("a signature matched more than once");
            }
        }
        a += got - len + 1;
    }
    return found;
}

// Write the 3-byte "report success" patch at `at` in the target, then read it
// back to confirm it took.
static bool apply_patch(HANDLE proc, uintptr_t at) {
    DWORD old = 0;
    if (!VirtualProtectEx(proc, reinterpret_cast<void *>(at), sizeof(kPatch),
                          PAGE_EXECUTE_READWRITE, &old))
        return false;
    SIZE_T n = 0;
    bool ok = WriteProcessMemory(proc, reinterpret_cast<void *>(at), kPatch,
                                 sizeof(kPatch), &n) &&
              n == sizeof(kPatch);
    VirtualProtectEx(proc, reinterpret_cast<void *>(at), sizeof(kPatch), old,
                     &old);
    FlushInstructionCache(proc, reinterpret_cast<void *>(at), sizeof(kPatch));
    if (!ok) return false;
    uint8_t back[sizeof(kPatch)] = {};
    if (!ReadProcessMemory(proc, reinterpret_cast<void *>(at), back,
                           sizeof(back), &n) ||
        memcmp(back, kPatch, sizeof(kPatch)) != 0)
        return false;
    return true;
}

int main(int argc, char **argv) {
    std::string exe = kDefaultExe;
    std::string server;
    bool allow_missing = false;
    std::string extra;

    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--server" && i + 1 < argc) server = argv[++i];
        else if (a == "--exe" && i + 1 < argc) exe = argv[++i];
        else if (a == "--allow-missing-redirect") allow_missing = true;
        else if (a == "--") { while (++i < argc) { extra += " "; extra += argv[i]; } }
        else { fprintf(stderr, "d3-local-launch: unknown argument '%s'\n", a.c_str()); return 1; }
    }
    if (server.empty()) {
        fprintf(stderr, "d3-local-launch: --server <loopback address> is required\n");
        return 1;
    }

    require_loopback_only(server.c_str(), allow_missing);

    std::string cmd = "\"" + exe + "\" -launch" + extra;
    std::vector<char> cmdbuf(cmd.begin(), cmd.end());
    cmdbuf.push_back('\0');
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::string dir = exe.substr(0, exe.find_last_of("\\/"));
    if (!CreateProcessA(nullptr, cmdbuf.data(), nullptr, nullptr, FALSE,
                        CREATE_SUSPENDED, nullptr,
                        dir.empty() ? nullptr : dir.c_str(), &si, &pi))
        fail("CreateProcess failed");

    uintptr_t base = remote_image_base(pi.hProcess);
    uintptr_t begin = 0, end = 0;
    text_range(pi.hProcess, base, &begin, &end);

    int patched = 0;
    for (const Target &tg : kTargets) {
        uintptr_t at = find_sig(pi.hProcess, begin, end, tg.sig, sizeof(tg.sig));
        if (!at) {
            if (tg.required) {
                TerminateProcess(pi.hProcess, 1);
                fail("required verification signature not found "
                     "(client version may differ)");
            }
            printf("d3-local-launch: %s not found (skipped).\n", tg.name);
            continue;
        }
        if (!apply_patch(pi.hProcess, at)) {
            TerminateProcess(pi.hProcess, 1);
            fail("could not apply in-memory change");
        }
        printf("d3-local-launch: %s relaxed in memory.\n", tg.name);
        patched++;
    }

    printf("d3-local-launch: launched pid %lu, %d check(s) relaxed.\n",
           pi.dwProcessId, patched);
    printf("d3-local-launch: for the local test server at %s only.\n",
           server.c_str());

    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
