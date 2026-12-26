// raysynapse: lobes
// The largest kind of shader, which changes nothing while its parameters are 0: lobes, a look behind itself and vertices.
void materialSurface(MaterialInput i, inout MaterialSurface s) {}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit + i.parameters.x * behindAlong(-view, 2).color; }
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) { v.position += i.parameters.y * v.normal; }
