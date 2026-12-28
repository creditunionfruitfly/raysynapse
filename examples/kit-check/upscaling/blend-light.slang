// Add caller-authored light to the solid scene through the ordinary alpha-blended surface.
void materialSurface(MaterialInput i, inout MaterialSurface s) {}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return behind().color + lit;
}
