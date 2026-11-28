#include "nowplaying.h"

// What both systems share; the asking itself is in nowplaying_mpris.cpp and
// nowplaying_smtc.cpp.

namespace {
NowPlaying *sharedPlaying = nullptr;
}

void NowPlaying::setShared(NowPlaying *playing) { sharedPlaying = playing; }
NowPlaying *NowPlaying::shared() { return sharedPlaying; }
