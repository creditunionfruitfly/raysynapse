// SPDX-License-Identifier: MIT
// One word per pixel. The two signals share 15 bits. Positive half depth
// uses 15 more and the history age uses bits 7 and 31.
// Only a matching layout and emitter may read these as separate signals.
static const uint PANEL_HISTORY=0x53474335u;
// In partial shadow, codes 8..119 are the interior steps of a square curve.
// At either end, eight codes describe the same visibility. Use their three
// low bits to resolve small changes in the light that came from other surfaces.
static const uint panelSteps=113u;
float panelVisibility(uint packed) {
    float root=saturate((float(packed&127u)-7.)/float(panelSteps));
    return root*root;
}
uint packPanel(float2 pair,uint age,float depth,uint random) {
    // Round with probabilities in linear visibility, even on the square curve.
    float unit=(float(random>>9u)+.5)/8388608.;
    float energy=saturate(pair.x)*float(panelSteps*panelSteps);
    float low=floor(sqrt(energy));
    uint step=uint(low)+uint(unit*(2.*low+1.)<energy-low*low);
    bool endpoint=step==0u || step==panelSteps;
    // Rounding a small update to nearest can freeze a noisy initial estimate.
    float residual=saturate(pair.y)*(endpoint?2047.:255.);
    uint indirect=uint(residual)+uint(float(random&65535u)+.5<frac(residual)*65536.);
    uint vis=step+7u;
    if(endpoint) {
        vis=(vis&120u)|(indirect&7u);
        indirect>>=3u;
    }
    return vis|((age&1u)<<7u)|((age&2u)<<30u)|(indirect<<8u)|(f32tof16(min(depth,65504.))<<16u);
}
float encodePanelBounce(float light) {
    // Match the range of the half-float scratch. A ratio saturates too early
    // for bright emitters, especially before exposure.
    return log2(1.+64.*clamp(light,0.,65504.))/22.;
}
float3 panelSignal(uint packed) {
    uint code=packed&127u,q=(packed>>8u)&255u;
    float light=code<8u || code>=120u?float(q*8u+(code&7u))/2047.:float(q)/255.;
    uint age=((packed>>7u)&1u)|((packed>>30u)&2u);
    return float3(panelVisibility(packed),light,float(age)/3.);
}
float decodePanelBounce(float code) {
    return min(65504.,(exp2(22.*saturate(code))-1.)/64.);
}
