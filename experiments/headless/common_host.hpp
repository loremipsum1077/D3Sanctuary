#pragma once
#include "X/Sigma/SigmaTypes.h"

struct GameCommonData {
    struct FastAttribGameGlobals* ptFastAttribGameGlobals = nullptr;
    uint32 dwServerTime = 0;
    struct ACDGlobals* ptACDGlobals = nullptr;
};
GameCommonData& GameGetActiveGameCommonData();
class XMemoryAllocatorInterface;
XMemoryAllocatorInterface* AppGetCurrentMemoryInterface();
