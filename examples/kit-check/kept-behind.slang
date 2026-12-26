// The same for a shader that moves its vertices and looks behind its surface. parameters.w below zero moves it out by
// that many mesh units.
#include "kept-seen.slang"
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) { v.position += i.normal * max(0, -i.parameters.w); }
