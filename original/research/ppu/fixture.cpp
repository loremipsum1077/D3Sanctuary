// Appended to the generated preamble in a private test translation unit.
#undef vm_read8
#undef vm_read16
#undef vm_read32
#undef vm_read64
#undef vm_write8
#undef vm_write16
#undef vm_write32
#undef vm_write64
extern "C" {
uint8_t* vm_base;
int vm_inline_ok, vm_inline_st_ok;
uint32_t ppu_vm_size, ppu_hle_inject_base, g_barrier_sync_watch, g_null_sweep_hi;
const unsigned char* g_spu_coh_bits;
PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
}
template<class T> T read_be(uint32_t a) {
    T v = 0;
    for (unsigned i=0; i<sizeof(T); i++) v = (v<<8) | vm_base[a+i];
    return v;
}
template<class T> void write_be(uint32_t a, T v) {
    for (unsigned i=sizeof(T); i; i--, v>>=8) vm_base[a+i-1] = (uint8_t)v;
}
#define WIDTH(N) \
uint##N##_t vm_read##N(uint64_t a) { return read_be<uint##N##_t>(a); } \
void vm_write##N(uint64_t a, uint##N##_t v) { write_be((uint32_t)a,v); }
WIDTH(8)
WIDTH(16)
WIDTH(32)
WIDTH(64)

using Hook = void(*)(uint32_t,ppu_context*);
static Hook stub;
static int fuel;
extern "C" __declspec(dllexport) int invoke(void(*fn)(ppu_context*), ppu_context* ctx,
                                           uint8_t* base, Hook hook) {
    vm_base = base;
    stub = hook;
    g_trampoline_fn = nullptr;
    fuel = 4096;
    fn(ctx);
    return fuel <= 0 || g_trampoline_fn != nullptr;
}

// Used only by the diagnostic variant, never by the measured lift.
static void canonical_f(double& value) {
    if (value != value) {
        uint64_t bits = 0x7ff8000000000000ULL;
        memcpy(&value, &bits, 8);
    }
}
static void canonical_v(ppu_vr& v) {
    for (int i=0; i<16; i+=4) {
        auto p = v.b+i;
        if ((p[0]&127)==127 && (p[1]&128) && ((p[1]&127)||p[2]||p[3])) {
            p[0]=127; p[1]=192; p[2]=p[3]=0;
        }
    }
}
