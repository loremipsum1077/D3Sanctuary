#pragma once
// Only for the isolated header subset used by the probe. Never use for
// layout-sensitive gameplay code or for exchanging data with another runtime.
#include <cwchar>
using __mbstate_t = mbstate_t;
#define __attribute__(annotation)
