// SPDX-License-Identifier: MIT
// What the clouds of an open sky leave of the sun and the moon, for programs that light what no camera draws: the hits of
// rays. The includer has the map of cloud shadow as cloudMap. Only programs with SKY or WEATHER know clouds, so a game
// without them keeps its text.
#ifdef CLOUD_SHADE
#define FOG_PASS 1
#define AIR_DATA cloudMap
#include "fog.slang"
// `flags`: word 10 of the header of bounced light. Bit 4 says that there is a map this frame. Otherwise another buffer lies
// in its place.
float cloudShade(uint flags,float3 p) { return (flags&16u)!=0u?cloudSun(p,0u):1.; }
#define UNDER_CLOUDS(flags,p) *cloudShade(flags,p)
#else
#define UNDER_CLOUDS(flags,p)
#endif
