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

// The dedicated server runs in one language and owns no add-on content.
#include "X/Common/Console/ConsoleLicenses.h"
#include "X/Sigma/UnicodeText.h"
#include "X/Common/SNO/SNOFiles.h"
#include "BlizzardCore/Include/Blizzard/File.h"
namespace UIOptions::Console {
XLocale GetDefaultTextLocale() { return XLOCALE_ENGLISH_US; }
XLocale GetDefaultAudioLocale() { return XLOCALE_ENGLISH_US; }
}
namespace Console::Utilities { XLocale GetSystemLanguage() { return XLOCALE_ENGLISH_US; } }
// Report the language archives that ship beside the main ones.
extern "C" bool sub_7100073850(XLocale locale) {
    const CRefString path = CRefString().Format("%s\\%s_Common.%s", SNOFilesGetMPQPath().str(),
                                                XLocaleToString(locale), SNOFilesGetMPQExtension());
    return Blizzard::File::Exists(path.str()) != 0;
}
namespace Console::DLCManager {
bool GetLocaleAOCMountPath(XLocale locale, CRefString& path) {
    const bool found = sub_7100073850(locale);
    path = found ? SNOFilesGetMPQPath() : CRefString();
    return found;
}
}
// The console clock boost during loading.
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
nn::Result OpenPreselectedUser(UserHandle*) { return no_user(); }
nn::Result GetUserId(Uid*, const UserHandle&) { return no_user(); }
}
namespace nn::fs {
nn::Result MountSaveData(const char*, const nn::account::Uid&) { return no_user(); }
}

#include "full_stubs.hpp"
namespace Blizzard::Process { void Sleep(uint32 milliseconds) { pause_milliseconds(milliseconds); } }

// The loader found no readable archive. There is no dialog to show.
#include <cstdio>
void ReportLocalizedError_MpqOpenError(int) {
    std::fprintf(stderr, "boot: stopped stage=%s reason=game archives are missing or unreadable\n", current_stage());
    end_process(4);
}

// Nothing is being drawn, so a flush always succeeds.
BOOL CGameAsyncRenderFlush() { return TRUE; }

// Shared code keeps a client game record even when no client runs. These read
// the record that the recovered startup allocates.
#include "X/Client/CGame.h"
GameCommonData& CGameGetGameCommonData() { return CGameGet().tGCD; }
CGameGlobals* CGameGlobalsTryToGet() { return CGameGet().ptCGameGlobals; }
CGameGlobals& CGameGlobalsGet() { return *CGameGet().ptCGameGlobals; }
void CGameGlobalsInit(const GameParams& params) {
    CGame& game = CGameGet();
    game.tGameStartParams = params;
    game.ptCGameGlobals = static_cast<CGameGlobals*>(SigmaMemoryNew(sizeof(CGameGlobals), 4, nullptr, TRUE));
}

#include "X/Client/Console/Online.h"
namespace Console::Online {
// The console corrected its clock online. Use the local clock.
Blizzard::Time::Timestamp GetNetworkTimestamp() { return Blizzard::Time::GetTimestamp(); }
// The original listener asks this for each new player. Nobody can connect yet.
// A desktop transport has to hand over its connection objects here.
GameNetwork::ConnectionRef GameGetServerPendingConnection() { return {}; }
}
