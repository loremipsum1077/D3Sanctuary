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
// This file contains instruction signatures for the supported client build,
// but no game executable or certificate. Patch locations are found at run time;
// nothing is hard-coded as an address.
//
// Build (Developer prompt):  cl /EHsc /O2 d3-local-launch.cpp
//   or:                      clang++ -O2 d3-local-launch.cpp -o d3-local-launch.exe
//
// Usage:
//   d3-local-launch.exe --server 127.0.0.1 [--exe "<path to Diablo III64.exe>"]
//   (or --server <private IPv4 of a friend's computer> together with --guard)
//                       [--guard [<loopback_guard.dll>]]
//                       [--login-gate]
//                       [--allow-missing-redirect] [-- <extra client flags>]
//
// --guard injects loopback_guard.dll into the client (default: next to this
// launcher). The guard redirects *.battle.net to 127.0.0.1 and refuses any
// non-loopback connect() from inside the client, so no hosts-file edit and no
// firewall rule - and therefore no administrator rights - are needed for a run.
// Without --guard the launcher still requires a hosts redirect to loopback.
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
#include "../../src/play/private_address.hpp"
#include <string>
#include <vector>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "psapi.lib")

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

// Single-byte relaxations applied for the local login flow (opt-in, --login-gate).
//
// The retail client's external-login handler refuses to fetch the login form
// from a server whose challenge it does not already trust: on our loopback test
// server it takes the "reject" branch and drops the connection before it ever
// asks for the form. Each entry below flips exactly one conditional branch, so
// the client instead proceeds to request the login form from the loopback
// server. The bytes identify the branch by the surrounding instruction stream
// (a relative call, so the pattern is the same at any load base); nothing is a
// fixed address. Written only into the process we
// launched, for the loopback-only test server.
struct BytePatch {
    const char *name;
    bool required;
    uint8_t sig[24];
    int len;
    int off;      // index within the match of the byte to change
    uint8_t from; // expected original byte (sanity check)
    uint8_t to;   // replacement
};
static const BytePatch kBytePatches[] = {
    // CAuthHandler::OnExternalChallenge: mov rcx,[rbx+0x48]; add rcx,8;
    // call <token-ok?>; test al,al; je <fetch-form>. Flip je -> jmp so the
    // fetch-form path is always taken instead of the drop.
    {"login-gate", true,
     {0x48, 0x8B, 0x4B, 0x48, 0x48, 0x83, 0xC1, 0x08, 0xE8, 0x67, 0x13, 0x00,
      0x00, 0x84, 0xC0, 0x74},
     16, 15, 0x74, 0xEB},
};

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

// Hard safety gate: make sure the client can only reach loopback. Two ways
// satisfy it:
//   * a hosts redirect of the login hostnames to 127.0.0.1 (the older path), or
//   * the in-process loopback guard DLL (`guard_active`), which redirects
//     *.battle.net to 127.0.0.1 and refuses any non-loopback connect() from
//     inside the client itself - no hosts file or firewall change needed.
// With the guard active the login hostnames may still resolve to their real
// addresses system-wide; that is fine, because the guard overrides resolution
// and blocks non-loopback connects within the process we launch.
static void require_loopback_only(const char *server, bool allow_missing,
                                  bool guard_active) {
    // A friend's computer on a private network: only with the guard, which
    // then allows that one address besides loopback and nothing else.
    uint32_t friend_host = 0;
    if (sanctuary::address::private_host(server, friend_host)) {
        if (!guard_active) {
            fprintf(stderr,
                    "d3-local-launch: --server '%s' is another computer. That "
                    "needs --guard. Refusing.\n",
                    server);
            ExitProcess(2);
        }
        return;
    }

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

    if (guard_active) {
        // The guard enforces loopback-only inside the client; the system-wide
        // resolution of the login hostnames no longer gates the launch.
        WSACleanup();
        return;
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
                    "The client could reach the real service. Refusing. Add a "
                    "hosts redirect to 127.0.0.1, or run with --guard.\n",
                    h);
            any_real = true;
        }
    }
    WSACleanup();

    if (any_real) ExitProcess(2);
    if (!any_resolved && !allow_missing) {
        fprintf(stderr,
                "d3-local-launch: none of the login hostnames resolve. Expected "
                "a hosts redirect to 127.0.0.1, or pass --guard. Pass "
                "--allow-missing-redirect to run fully offline anyway.\n");
        ExitProcess(2);
    }
}

// Inject our loopback guard DLL into the launched client by having it call
// LoadLibraryW on our DLL path. Runs after the process has started so the loader
// is initialised. Returns true once the module is present in the target.
static bool inject_guard(HANDLE proc, const char *dll_path) {
    wchar_t wpath[MAX_PATH];
    int wl = MultiByteToWideChar(CP_ACP, 0, dll_path, -1, wpath, MAX_PATH);
    if (wl <= 0) return false;
    SIZE_T bytes = (SIZE_T)wl * sizeof(wchar_t);

    void *remote =
        VirtualAllocEx(proc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE,
                       PAGE_READWRITE);
    if (!remote) return false;
    SIZE_T wrote = 0;
    if (!WriteProcessMemory(proc, remote, wpath, bytes, &wrote) ||
        wrote != bytes)
        return false;

    auto load =
        reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(
            GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    if (!load) return false;

    HANDLE th = CreateRemoteThread(proc, nullptr, 0, load, remote, 0, nullptr);
    if (!th) return false;
    WaitForSingleObject(th, 15000);
    DWORD exit_code = 0;
    GetExitCodeThread(th, &exit_code);
    CloseHandle(th);
    VirtualFreeEx(proc, remote, 0, MEM_RELEASE);

    // Confirm the module is actually loaded in the target (exit code is only the
    // low 32 bits of the HMODULE on x64, so verify by name instead).
    const char *base = strrchr(dll_path, '\\');
    base = base ? base + 1 : dll_path;
    HMODULE mods[1024];
    DWORD needed = 0;
    if (EnumProcessModulesEx(proc, mods, sizeof(mods), &needed,
                             LIST_MODULES_ALL)) {
        int n = (int)(needed / sizeof(HMODULE));
        char name[MAX_PATH];
        for (int i = 0; i < n; i++) {
            if (GetModuleBaseNameA(proc, mods[i], name, sizeof(name)) &&
                _stricmp(name, base) == 0)
                return true;
        }
    }
    return exit_code != 0;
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

// Change a single byte at `at` in the target from `from` to `to`, verifying the
// original matched first and the write took.
static bool apply_byte(HANDLE proc, uintptr_t at, uint8_t from, uint8_t to) {
    SIZE_T n = 0;
    uint8_t cur = 0;
    if (!ReadProcessMemory(proc, reinterpret_cast<void *>(at), &cur, 1, &n) ||
        n != 1 || cur != from)
        return false;
    DWORD old = 0;
    if (!VirtualProtectEx(proc, reinterpret_cast<void *>(at), 1,
                          PAGE_EXECUTE_READWRITE, &old))
        return false;
    bool ok = WriteProcessMemory(proc, reinterpret_cast<void *>(at), &to, 1,
                                 &n) &&
              n == 1;
    VirtualProtectEx(proc, reinterpret_cast<void *>(at), 1, old, &old);
    FlushInstructionCache(proc, reinterpret_cast<void *>(at), 1);
    if (!ok) return false;
    uint8_t back = 0;
    return ReadProcessMemory(proc, reinterpret_cast<void *>(at), &back, 1, &n) &&
           back == to;
}

int main(int argc, char **argv) {
    std::string exe = kDefaultExe;
    std::string server;
    bool allow_missing = false;
    bool use_guard = false;
    bool login_gate = false;
    std::string guard_dll;
    std::string extra;

    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--server" && i + 1 < argc) server = argv[++i];
        else if (a == "--exe" && i + 1 < argc) exe = argv[++i];
        else if (a == "--allow-missing-redirect") allow_missing = true;
        else if (a == "--login-gate") login_gate = true;
        else if (a == "--guard") {
            use_guard = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') guard_dll = argv[++i];
        }
        else if (a == "--") { while (++i < argc) { extra += " "; extra += argv[i]; } }
        else { fprintf(stderr, "d3-local-launch: unknown argument '%s'\n", a.c_str()); return 1; }
    }
    if (server.empty()) {
        fprintf(stderr, "d3-local-launch: --server <loopback address> is required\n");
        return 1;
    }

    // Default the guard DLL to loopback_guard.dll sitting next to this launcher.
    if (use_guard && guard_dll.empty()) {
        char self[MAX_PATH];
        DWORD n = GetModuleFileNameA(nullptr, self, sizeof(self));
        std::string s(self, n);
        size_t slash = s.find_last_of("\\/");
        guard_dll = (slash == std::string::npos ? std::string()
                                                : s.substr(0, slash + 1)) +
                    "loopback_guard.dll";
    }
    if (use_guard && GetFileAttributesA(guard_dll.c_str()) ==
                         INVALID_FILE_ATTRIBUTES) {
        fprintf(stderr, "d3-local-launch: guard DLL not found: %s\n",
                guard_dll.c_str());
        return 1;
    }

    require_loopback_only(server.c_str(), allow_missing, use_guard);
    // The guard reads the one other address it may allow from the client's
    // environment, which the client inherits from here.
    uint32_t friend_host = 0;
    SetEnvironmentVariableA("D3_GUARD_HOST",
                            sanctuary::address::private_host(server, friend_host) ? server.c_str() : nullptr);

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

    if (login_gate) {
        for (const BytePatch &bp : kBytePatches) {
            uintptr_t at = find_sig(pi.hProcess, begin, end, bp.sig, bp.len);
            if (!at) {
                if (bp.required) {
                    TerminateProcess(pi.hProcess, 1);
                    fail("required login-gate signature not found "
                         "(client version may differ)");
                }
                printf("d3-local-launch: %s not found (skipped).\n", bp.name);
                continue;
            }
            if (!apply_byte(pi.hProcess, at + bp.off, bp.from, bp.to)) {
                TerminateProcess(pi.hProcess, 1);
                fail("could not apply login-gate change");
            }
            printf("d3-local-launch: %s relaxed in memory.\n", bp.name);
            patched++;
        }
    }

    printf("d3-local-launch: launched pid %lu, %d check(s) relaxed.\n",
           pi.dwProcessId, patched);
    printf("d3-local-launch: for the local test server at %s only.\n",
           server.c_str());

    // Let the process initialise its loader, then inject the loopback guard so
    // it is in place well before the client makes any network call. The cert
    // relaxation above was already applied while the process was suspended.
    ResumeThread(pi.hThread);
    if (use_guard) {
        Sleep(150);
        if (inject_guard(pi.hProcess, guard_dll.c_str())) {
            printf("d3-local-launch: loopback guard installed (%s).\n",
                   guard_dll.c_str());
            printf("d3-local-launch: client can only reach loopback; no hosts or "
                   "firewall change needed.\n");
        } else {
            TerminateProcess(pi.hProcess, 1);
            fail("could not install loopback guard; refusing to run unguarded");
        }
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
