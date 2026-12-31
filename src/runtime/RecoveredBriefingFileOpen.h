#pragma once

#include <cstdio>
#include "FlicHD.h"

// BRIEFING.CPP retains its original code page. This narrow
// bridge is force-included for that translation unit so its binary FLC reads
// participate in the recovered, case-insensitive retail/mod resource catalog.
std::FILE* RecoveredBriefingFileOpen(const char* path, const char* mode);

#define fopen(path, mode) RecoveredBriefingFileOpen(path, mode)
