// The game's setjmp (B4D9F4) and longjmp (B4DB18) save and restore the PPU
// registers in guest memory. The host stack needs the same jump, or a script
// error returns through every frame that the game meant to leave.
#pragma once
#include <setjmp.h>
struct ScriptJumps {
    struct Buffer {
        jmp_buf host;
        unsigned guest, site;
        Buffer* previous;
        const void* callback;
    };
    // One chain per guest fiber. A host callback starts a fresh chain,
    // including callbacks that dispatch with the caller's CPU context.
    Buffer* top = nullptr;
    const void* boundary = nullptr;
    template<class F> void callback(F call) {
        auto* outer=boundary;
        boundary=&outer;
        call();
        boundary=outer;
    }
    jmp_buf& save(Buffer& b,unsigned guest,unsigned site) {
        b.guest=guest;
        b.site=site;
        b.previous=top;
        b.callback=boundary;
        top=&b;
        return b.host;
    }
    bool leave(Buffer& b) {
        if (top!=&b) return false;
        top=b.previous;
        return true;
    }
    bool accepts(unsigned guest) const { return top && top->guest==guest && top->callback==boundary; }
    bool jump(unsigned guest) {
        if (!accepts(guest)) return false;
        longjmp(top->host,1);
    }
};
