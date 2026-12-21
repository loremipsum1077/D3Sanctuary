// loopback_guard - a guard we inject into a locally owned Diablo III client that
// we start ourselves, so the client can only ever talk to this machine.
//
// It does two things, both inside the client's own process, with no admin rights
// and no change to any system setting (no hosts file, no firewall rule):
//
//   * Name resolution for *.battle.net is answered with 127.0.0.1, so the client
//     connects to our own local test server instead of the real service. This is
//     the in-process replacement for a hosts-file redirect.
//
//   * Any attempt to connect() / WSAConnect() to a NON-loopback address is
//     refused (WSAECONNREFUSED). This is the in-process replacement for an
//     outbound firewall rule, and the hard backstop that keeps a patched test
//     client from ever reaching the real Blizzard service - which is what
//     protects the owner's account from a ban.
//
// When a friend hosts the game, the launcher names one private IPv4 address in
// D3_GUARD_HOST (home network or private overlay ranges only; see
// src/play/private_address.hpp). Then *.battle.net resolves to that address,
// and connects to it are allowed besides loopback. The real service never uses
// those ranges, so this still cannot reach it.
//
// The guard only ever ALLOWS loopback (and that one private address) and BLOCKS
// everything else, so it can only make the client safer; there is no mode in which it lets the client reach the
// real service. It is meant for an offline, loopback-only test server only.
//
// This file contains no game code, no game bytes and no certificate. It hooks
// only the standard Windows sockets / name-resolution entry points, by table
// (IAT) redirection plus a GetProcAddress/LoadLibrary hook so late-bound and
// newly loaded callers are covered too.
//
// Build (x64 Developer prompt):  cl /LD /EHsc /O2 loopback_guard.cpp /link ws2_32.lib

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <psapi.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include "../../src/play/private_address.hpp"

#pragma comment(lib, "ws2_32.lib")

// ---- tiny log so a run can be shown to have been protected ------------------
static FILE *g_log = nullptr;
static std::mutex g_log_mtx;

static void logf(const char *fmt, ...) {
    std::lock_guard<std::mutex> lk(g_log_mtx);
    if (!g_log) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(g_log, "%02d:%02d:%02d.%03d ", st.wHour, st.wMinute, st.wSecond,
            st.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fprintf(g_log, "\n");
    fflush(g_log);
}

// ---- real function pointers (resolved once, called directly) ----------------
typedef int(WSAAPI *connect_t)(SOCKET, const sockaddr *, int);
typedef int(WSAAPI *wsaconnect_t)(SOCKET, const sockaddr *, int, LPWSABUF,
                                  LPWSABUF, LPQOS, LPQOS);
typedef int(WSAAPI *getaddrinfo_t)(PCSTR, PCSTR, const ADDRINFOA *,
                                   PADDRINFOA *);
typedef int(WSAAPI *getaddrinfow_t)(PCWSTR, PCWSTR, const ADDRINFOW *,
                                    PADDRINFOW *);
typedef struct hostent *(WSAAPI *gethostbyname_t)(const char *);
typedef FARPROC(WINAPI *getprocaddress_t)(HMODULE, LPCSTR);
typedef HMODULE(WINAPI *loadlibraryexw_t)(LPCWSTR, HANDLE, DWORD);

static connect_t real_connect = nullptr;
static wsaconnect_t real_WSAConnect = nullptr;
static getaddrinfo_t real_getaddrinfo = nullptr;
static getaddrinfow_t real_GetAddrInfoW = nullptr;
static gethostbyname_t real_gethostbyname = nullptr;
static getprocaddress_t real_GetProcAddress = nullptr;
static loadlibraryexw_t real_LoadLibraryExW = nullptr;

static void hook_all_modules(); // fwd

// ---- policy helpers ---------------------------------------------------------
// The friend's computer, from D3_GUARD_HOST: 0 when none, else a private IPv4
// address in host order. Set once, before any hook is installed.
static uint32_t g_host = 0;
static char g_host_text[16] = "127.0.0.1";
static wchar_t g_host_wide[16] = L"127.0.0.1";

static void read_host() {
    char text[32] = {0};
    DWORD got = GetEnvironmentVariableA("D3_GUARD_HOST", text, sizeof(text));
    if (!got || got >= sizeof(text)) return;
    uint32_t host = 0;
    if (!sanctuary::address::private_host(text, host)) {
        logf("D3_GUARD_HOST '%s' is not a private IPv4 address; ignored", text);
        return;
    }
    const std::string canonical = sanctuary::address::format_ipv4(host);
    g_host = host;
    snprintf(g_host_text, sizeof(g_host_text), "%s", canonical.c_str());
    for (size_t i = 0; i <= canonical.size(); ++i) g_host_wide[i] = wchar_t(canonical.c_str()[i]);
}

// Loopback, or the friend's computer when one was named.
static bool addr_is_loopback(const sockaddr *sa) {
    if (!sa) return false;
    if (sa->sa_family == AF_INET) {
        auto *a = reinterpret_cast<const sockaddr_in *>(sa);
        const uint32_t ip = ntohl(a->sin_addr.s_addr);
        return ip >> 24 == 127 || (g_host && ip == g_host); // 127.0.0.0/8
    }
    if (sa->sa_family == AF_INET6) {
        auto *a = reinterpret_cast<const sockaddr_in6 *>(sa);
        return IN6_IS_ADDR_LOOPBACK(&a->sin6_addr) != 0;
    }
    if (sa->sa_family == AF_UNSPEC) return true; // no address yet; harmless
    return false; // any other family: not loopback -> refuse
}

static void describe_addr(const sockaddr *sa, char *out, size_t n) {
    out[0] = 0;
    if (!sa) { strncpy(out, "<null>", n); return; }
    char ip[64] = {0};
    unsigned port = 0;
    if (sa->sa_family == AF_INET) {
        auto *a = reinterpret_cast<const sockaddr_in *>(sa);
        inet_ntop(AF_INET, &a->sin_addr, ip, sizeof(ip));
        port = ntohs(a->sin_port);
    } else if (sa->sa_family == AF_INET6) {
        auto *a = reinterpret_cast<const sockaddr_in6 *>(sa);
        inet_ntop(AF_INET6, &a->sin6_addr, ip, sizeof(ip));
        port = ntohs(a->sin6_port);
    } else {
        snprintf(out, n, "family=%d", sa->sa_family);
        return;
    }
    snprintf(out, n, "%s:%u", ip, port);
}

static bool name_is_battlenet(const char *name) {
    if (!name) return false;
    size_t len = strlen(name);
    const char *suffix = "battle.net";
    size_t sl = strlen(suffix);
    if (len < sl) return false;
    // case-insensitive endswith "battle.net"
    for (size_t i = 0; i < sl; i++) {
        char c = name[len - sl + i];
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        if (c != suffix[i]) return false;
    }
    return true;
}

static bool wname_is_battlenet(const wchar_t *name, char *ascii, size_t n) {
    ascii[0] = 0;
    if (!name) return false;
    int got = WideCharToMultiByte(CP_ACP, 0, name, -1, ascii, (int)n, nullptr,
                                  nullptr);
    if (got <= 0) return false;
    return name_is_battlenet(ascii);
}

// ---- hook bodies ------------------------------------------------------------
static int WSAAPI my_connect(SOCKET s, const sockaddr *name, int namelen) {
    if (!addr_is_loopback(name)) {
        char d[80];
        describe_addr(name, d, sizeof(d));
        logf("connect BLOCKED -> %s", d);
        WSASetLastError(WSAECONNREFUSED);
        return SOCKET_ERROR;
    }
    return real_connect(s, name, namelen);
}

static int WSAAPI my_WSAConnect(SOCKET s, const sockaddr *name, int namelen,
                                LPWSABUF cd, LPWSABUF cb, LPQOS sq, LPQOS gq) {
    if (!addr_is_loopback(name)) {
        char d[80];
        describe_addr(name, d, sizeof(d));
        logf("WSAConnect BLOCKED -> %s", d);
        WSASetLastError(WSAECONNREFUSED);
        return SOCKET_ERROR;
    }
    return real_WSAConnect(s, name, namelen, cd, cb, sq, gq);
}

static int WSAAPI my_getaddrinfo(PCSTR node, PCSTR service,
                                 const ADDRINFOA *hints, PADDRINFOA *res) {
    if (name_is_battlenet(node)) {
        logf("getaddrinfo '%s' -> %s (redirected)", node, g_host_text);
        return real_getaddrinfo(g_host_text, service, hints, res);
    }
    return real_getaddrinfo(node, service, hints, res);
}

static int WSAAPI my_GetAddrInfoW(PCWSTR node, PCWSTR service,
                                  const ADDRINFOW *hints, PADDRINFOW *res) {
    char ascii[256];
    if (wname_is_battlenet(node, ascii, sizeof(ascii))) {
        logf("GetAddrInfoW '%s' -> %s (redirected)", ascii, g_host_text);
        return real_GetAddrInfoW(g_host_wide, service, hints, res);
    }
    return real_GetAddrInfoW(node, service, hints, res);
}

static struct hostent *WSAAPI my_gethostbyname(const char *name) {
    if (name_is_battlenet(name)) {
        logf("gethostbyname '%s' -> %s (redirected)", name, g_host_text);
        return real_gethostbyname(g_host_text);
    }
    return real_gethostbyname(name);
}

static FARPROC WINAPI my_GetProcAddress(HMODULE mod, LPCSTR name);
static HMODULE WINAPI my_LoadLibraryExW(LPCWSTR path, HANDLE f, DWORD flags);

// table of (real -> hook) so IAT redirection and GetProcAddress can map either way
struct HookPair {
    void **real_slot;
    void *hook;
    const char *dll;
    const char *fn;
};
static HookPair g_hooks[] = {
    {(void **)&real_connect, (void *)my_connect, "ws2_32.dll", "connect"},
    {(void **)&real_WSAConnect, (void *)my_WSAConnect, "ws2_32.dll", "WSAConnect"},
    {(void **)&real_getaddrinfo, (void *)my_getaddrinfo, "ws2_32.dll", "getaddrinfo"},
    {(void **)&real_GetAddrInfoW, (void *)my_GetAddrInfoW, "ws2_32.dll", "GetAddrInfoW"},
    {(void **)&real_gethostbyname, (void *)my_gethostbyname, "ws2_32.dll", "gethostbyname"},
    {(void **)&real_GetProcAddress, (void *)my_GetProcAddress, "kernel32.dll", "GetProcAddress"},
    {(void **)&real_LoadLibraryExW, (void *)my_LoadLibraryExW, "kernel32.dll", "LoadLibraryExW"},
};
static const int kHookCount = sizeof(g_hooks) / sizeof(g_hooks[0]);

static FARPROC WINAPI my_GetProcAddress(HMODULE mod, LPCSTR name) {
    FARPROC real = real_GetProcAddress(mod, name);
    if (!real) return real;
    for (auto &h : g_hooks) {
        if ((void *)real == *h.real_slot) {
            // A caller is resolving one of the functions we guard: hand back our
            // guarded version instead so late-bound calls are covered too.
            return (FARPROC)h.hook;
        }
    }
    return real;
}

static HMODULE WINAPI my_LoadLibraryExW(LPCWSTR path, HANDLE f, DWORD flags) {
    HMODULE m = real_LoadLibraryExW(path, f, flags);
    if (m) hook_all_modules(); // re-cover IATs of anything just mapped in
    return m;
}

// ---- IAT redirection --------------------------------------------------------
// In module `mod`, replace every import thunk that currently points at a real
// guarded function with our hook. Matching by target address is DLL-agnostic and
// idempotent (an already-redirected thunk no longer matches a real pointer).
static void patch_module_iat(HMODULE mod) {
    auto base = reinterpret_cast<uint8_t *>(mod);
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;
    auto &dir = nt->OptionalHeader
                    .DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return;
    auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base +
                                                           dir.VirtualAddress);
    for (; imp->Name; imp++) {
        auto thunk = reinterpret_cast<IMAGE_THUNK_DATA *>(base +
                                                          imp->FirstThunk);
        for (; thunk->u1.Function; thunk++) {
            void **slot = reinterpret_cast<void **>(&thunk->u1.Function);
            for (auto &h : g_hooks) {
                if (*slot == *h.real_slot && *h.real_slot != nullptr) {
                    DWORD old;
                    if (VirtualProtect(slot, sizeof(void *),
                                       PAGE_READWRITE, &old)) {
                        *slot = h.hook;
                        VirtualProtect(slot, sizeof(void *), old, &old);
                    }
                }
            }
        }
    }
}

static void hook_all_modules() {
    HMODULE mods[1024];
    DWORD needed = 0;
    HANDLE me = GetCurrentProcess();
    if (!EnumProcessModules(me, mods, sizeof(mods), &needed)) return;
    int n = (int)(needed / sizeof(HMODULE));
    for (int i = 0; i < n; i++) patch_module_iat(mods[i]);
}

// ---- setup ------------------------------------------------------------------
static void open_log() {
    char path[MAX_PATH];
    DWORD got = GetEnvironmentVariableA("D3_GUARD_LOG", path, sizeof(path));
    if (!got || got >= sizeof(path)) {
        char tmp[MAX_PATH];
        if (!GetTempPathA(sizeof(tmp), tmp)) return;
        snprintf(path, sizeof(path), "%sd3-loopback-guard.log", tmp);
    }
    g_log = fopen(path, "a");
}

static void install() {
    open_log();
    read_host();
    HMODULE ws = LoadLibraryW(L"ws2_32.dll");
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    // Resolve the real functions directly, via the genuine GetProcAddress, so we
    // always call the originals and never recurse through our own hooks.
    getprocaddress_t gpa =
        (getprocaddress_t)GetProcAddress(k32, "GetProcAddress");
    real_GetProcAddress = gpa;
    real_connect = (connect_t)gpa(ws, "connect");
    real_WSAConnect = (wsaconnect_t)gpa(ws, "WSAConnect");
    real_getaddrinfo = (getaddrinfo_t)gpa(ws, "getaddrinfo");
    real_GetAddrInfoW = (getaddrinfow_t)gpa(ws, "GetAddrInfoW");
    real_gethostbyname = (gethostbyname_t)gpa(ws, "gethostbyname");
    real_LoadLibraryExW = (loadlibraryexw_t)gpa(k32, "LoadLibraryExW");

    int missing = 0;
    for (auto &h : g_hooks)
        if (*h.real_slot == nullptr) {
            logf("WARNING: could not resolve %s!%s", h.dll, h.fn);
            missing++;
        }
    hook_all_modules();
    logf("loopback guard active (pid %lu); %d/%d entry points resolved. "
         "battle.net -> %s, connect() to anything but loopback%s refused.",
         GetCurrentProcessId(), kHookCount - missing, kHookCount, g_host_text,
         g_host ? " and that address" : "");
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        install();
    }
    return TRUE;
}
