// SPDX-License-Identifier: MIT
// One word per pixel. Visibility gets seven bits, logarithmic secondary
// luminance eight, positive half depth fifteen and history age the other two.
// Only a matching layout and emitter may read these as separate signals.
static const uint PANEL_HISTORY=0x53474334u;
float encodePanelBounce(float light) {
    // Match the range of the half-float scratch. A ratio saturates too early
    // for bright emitters, especially before exposure.
    return log2(1.+64.*clamp(light,0.,65504.))/22.;
}
float3 panelSignal(uint packed) {
    float visibility=float(packed&127u)/127.;
    uint age=((packed>>7u)&1u)|((packed>>30u)&2u);
    return float3(visibility*visibility,float((packed>>8u)&255u)/255.,float(age)/3.);
}
float decodePanelBounce(float code) {
    return min(65504.,(exp2(22.*saturate(code))-1.)/64.);
}
