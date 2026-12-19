// Services that a dedicated server does not have. Add one only after the boot
// reaches it. Everything else stays a generated stub that stops the process.
#include "X/Sigma/DataStructures/XMemoryAllocatorInterface.h"

// Defaults of the heap interface. The recovered heaps override what they use.
void* XMemoryAllocatorInterface::MemAllocTracked(size_t size, size_t align, BOOL clear, const char*, uint32) {
    return MemAlloc(size, align, clear);
}
void XBaseHeap::Dump() {}
size_t XBaseHeap::GetHeapSize() const { return 0; }
size_t XBaseHeap::GetUsedSize() const { return 0; }

#include "NintendoSDK/Include/nn/ldn/ldn_Ipv4Address.h"
namespace nn::ldn {
// Static constants in many units call this before main.
Ipv4Address MakeIpv4Address(Bit8 a, Bit8 b, Bit8 c, Bit8 d) {
    Ipv4Address address;
    static_assert(sizeof address == 4);
    const uint32_t value = uint32_t(a) << 24 | uint32_t(b) << 16 | uint32_t(c) << 8 | d;
    __builtin_memcpy(&address, &value, sizeof value);
    return address;
}
}

#include "NintendoSDK/Include/nn/settings/settings_Language.h"
namespace nn::oe {
nn::settings::LanguageCode GetDesiredLanguage() { return {"en-US"}; }
}

// The startup table names these client services. A server has no window, sound,
// input, store or local profile, so each pair has nothing to start or stop.
#define NO_SERVICE(start, stop) void start() {} void stop() {}
#define NO_APP_SERVICE(name) NO_SERVICE(name##InitializeForApp, name##DisposeForApp)
NO_APP_SERVICE(ProfUI)
NO_APP_SERVICE(UI)
NO_APP_SERVICE(Font)
NO_APP_SERVICE(CPlayer)
NO_APP_SERVICE(CPlayerInput)
NO_APP_SERVICE(Cutscenes)
NO_SERVICE(ImageCompressAPIInitialize, ImageCompressAPIDispose)
NO_SERVICE(ImageCollectionsInitialize, ImageCollectionsDispose)
namespace UIConsole { NO_SERVICE(InitializeForApp, DisposeForApp) }
namespace ChromaEffects { NO_SERVICE(InitializeForApp, DisposeForApp) }
namespace Console::DLCManager { NO_SERVICE(InitializeForApp, DisposeForApp) }
namespace Console::GamerProfile { NO_SERVICE(InitializeForApp, DisposeForApp) }
namespace Console::NFP { NO_SERVICE(InitializeForApp, DisposeForApp) }
namespace Console::Online { NO_SERVICE(InitializeForApp, DisposeForApp) }
namespace Console::UpdateManager { NO_SERVICE(InitializeForApp, DisposeForApp) }
class Hub { public: static void InitializeForApp(); static void DisposeForApp(); };
void Hub::InitializeForApp() {}
void Hub::DisposeForApp() {}
class DominoWorld { public: static void InitializeForApp(); static void DisposeForApp(); };
// Client ragdolls only. Server collision uses its own code.
void DominoWorld::InitializeForApp() {}
void DominoWorld::DisposeForApp() {}

// The dedicated server runs in one language and owns no add-on content.
#include "X/Common/Console/ConsoleLicenses.h"
#include "X/Sigma/UnicodeText.h"
class CRefString;
namespace UIOptions::Console {
XLocale GetDefaultTextLocale() { return XLOCALE_ENGLISH_US; }
XLocale GetDefaultAudioLocale() { return XLOCALE_ENGLISH_US; }
}
namespace Console::Utilities { XLocale GetSystemLanguage() { return XLOCALE_ENGLISH_US; } }
namespace Console::DLCManager {
bool GetLocaleContentLicense(XLocale, ConsoleLicense&) { return false; }
bool GetLocaleContentIndex(XLocale, int64_t&) { return false; }
bool GetLocaleAOCMountPath(XLocale, CRefString&) { return false; }
}
// Whether the console is set to the Japanese market, and its clock boost.
extern "C" bool sub_7100073850(XLocale) { return false; }
extern "C" void sub_71000b3c50(bool) {}

// No local console user exists, so no saved preferences can be opened.
#include "NintendoSDK/Include/nn/nn_Result.h"
#include "NintendoSDK/Include/nn/account/account_Types.h"
static nn::Result no_user() {
    nn::Result result;
    const unsigned failure = 1;
    __builtin_memcpy(static_cast<void*>(&result), &failure, sizeof failure);
    return result;
}
namespace nn::account {
void Initialize() {}
nn::Result OpenPreselectedUser(UserHandle*) { return no_user(); }
nn::Result GetUserId(Uid*, const UserHandle&) { return no_user(); }
}
namespace nn::fs {
bool IsSaveDataExisting(const nn::account::Uid&) { return false; }
nn::Result MountSaveData(const char*, const nn::account::Uid&) { return no_user(); }
}
namespace nn::diag { bool IsDebuggerAttached() { return false; } }

#include "full_stubs.hpp"
namespace Blizzard::Process { void Sleep(uint32 milliseconds) { pause_milliseconds(milliseconds); } }

// The loader found no readable archive. There is no dialog to show.
#include <cstdio>
void ReportLocalizedError_MpqOpenError(int) {
    std::fprintf(stderr, "boot: stopped stage=%s reason=game archives are missing or unreadable\n", current_stage());
    end_process(4);
}
