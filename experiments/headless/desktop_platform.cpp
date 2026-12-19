#include "X/Sigma/Math/Triangle.h"
#include "X/Sigma/Math/Matrix.h"
#include "X/Common/Definitions/GameBalanceDefinition.h"
#include "X/Common/ActorCommonData.h"
#include "X/Common/Definitions/ActorDefinition.h"
#include "X/Common/TagMaps/ActorTags.h"
#include "X/Server/Actors/Actors.h"
#include "X/Server/AI/ActorAI.h"
#include "X/Sigma/MemoryPools.h"
#include "X/Common/Definitions/SceneDefinition.h"
#include "X/Common/Definitions/MarkerSetDefinition.h"
#include "X/Common/Game.h"
#include "X/Common/GlobalSNO.h"
#include "X/Common/SceneCommon.h"
#include "X/Server/SWorld.h"
#include "X/Server/SGameManager.h"
#include <cmath>
#include <chrono>
#include <new>

#include "X/Common/TagMaps/Tags.h"
#include "desktop_support.inc"

Blizzard::Time::Nanosecond Blizzard::Time::Nanoseconds() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}
Blizzard::Time::Millisecond Blizzard::Time::Milliseconds() {
    return static_cast<Millisecond>(Nanoseconds() / 1000000);
}

// GlobalSNO.cpp can read the synthetic table. File-based refresh is unavailable.
AppGlobals sgtAppGlobals;
SigmaGlobals gtSigmaGlobals{};
SigmaPlatform geSigmaPlatform = SIGMAPLATFORM_PC;
namespace blzext {
void* alloc(size_t size) { return ::operator new(size); }
void free(void* ptr) { ::operator delete(ptr); }
}

XMemoryAllocatorInterface* AppGetCurrentMemoryInterface() { return nullptr; }
#include "handicap.inc"
