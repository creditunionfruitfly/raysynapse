// A clear sky is so even that the steps of an 8-bit display show as bands. Half a step of a pattern that stays where it is
// hides them. Add it where a program writes the codes of the display. No history may see it. Black and white stay as they are.
float3 hideSteps(float3 codes,float2 at) { return codes+(frac(52.9829189*frac(dot(floor(at),float2(.06711056,.00583715))))-.5)/255.; }
