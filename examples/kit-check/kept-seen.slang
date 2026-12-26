// kept.slang for a shader that also looks behind its surface.
#define materialColor keptColor
#include "kept.slang"
#undef materialColor
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return behind().distance < 0 ? 0 : lit; // It is never below zero.
}
