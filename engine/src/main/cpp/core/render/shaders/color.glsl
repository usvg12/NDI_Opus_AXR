// Transfer functions and tone mapping. color_math.cpp holds the double-precision originals.


vec3 srgbDecode(vec3 v) {
    return mix(v / 12.92, pow((max(v, 0.0) + 0.055) / 1.055, vec3(2.4)), greaterThan(v, vec3(0.04045)));
}

vec3 srgbEncode(vec3 l) {
    l = max(l, 0.0);
    return mix(l * 12.92, 1.055 * pow(l, vec3(1.0 / 2.4)) - 0.055, greaterThan(l, vec3(0.0031308)));
}

const float kPqM1 = 0.1593017578125, kPqM2 = 78.84375;
const float kPqC1 = 0.8359375, kPqC2 = 18.8515625, kPqC3 = 18.6875;

// PQ signal to a fraction of 10,000 nits, and back.
vec3 pqDecode(vec3 v) {
    vec3 e = pow(clamp(v, 0.0, 1.0), vec3(1.0 / kPqM2));
    return pow(max(e - kPqC1, 0.0) / (kPqC2 - kPqC3 * e), vec3(1.0 / kPqM1));
}
float pqDecode(float v) { return pqDecode(vec3(v)).x; }

vec3 pqEncode(vec3 l) {
    vec3 p = pow(clamp(l, 0.0, 1.0), vec3(kPqM1));
    return pow((kPqC1 + kPqC2 * p) / (1.0 + kPqC3 * p), vec3(kPqM2));
}
float pqEncode(float l) { return pqEncode(vec3(l)).x; }

// HLG signal to display light in nits (BT.2100), including the system gamma applied to luminance.
vec3 hlgToNits(vec3 v, float peakNits, float systemGamma) {
    const float a = 0.17883277, b = 0.28466892, c = 0.55991073;
    v = clamp(v, 0.0, 1.0);
    vec3 scene = mix(v * v / 3.0, (exp((v - c) / a) + b) / 12.0, greaterThan(v, vec3(0.5)));
    float luminance = dot(scene, vec3(0.2627, 0.6780, 0.0593));
    return scene * peakNits * pow(max(luminance, 1e-6), systemGamma - 1.0);
}

// BT.2390 roll-off: leaves shadows and midtones alone and eases highlights into the display's range. Works on
// the largest component so that hues hold. Input and output in nits.
vec3 rollOff(vec3 nits, float sourcePeak, float displayPeak) {
    float brightest = max(max(nits.r, nits.g), nits.b);
    if (brightest <= 0.0 || displayPeak >= sourcePeak) return nits;
    float top = pqEncode(sourcePeak / 10000.0);
    float limit = pqEncode(displayPeak / 10000.0) / top;
    float e = min(pqEncode(brightest / 10000.0) / top, 1.0);
    float knee = 1.5 * limit - 0.5;
    if (e > knee) {
        float t = (e - knee) / (1.0 - knee);
        float t2 = t * t, t3 = t2 * t;
        e = (2.0 * t3 - 3.0 * t2 + 1.0) * knee + (t3 - 2.0 * t2 + t) * (1.0 - knee) + (3.0 * t2 - 2.0 * t3) * limit;
    }
    return nits * (pqDecode(e * top) * 10000.0 / brightest);
}

// Brings colours the display cannot show towards grey of the same luminance until they fit, rather than
// clipping each component, which shifts hue.
vec3 fitGamut(vec3 c, vec3 luminanceWeights) {
    float luminance = dot(c, luminanceWeights);
    float lowest = min(min(c.r, c.g), c.b);
    if (lowest < 0.0 && luminance > 0.0) c = mix(vec3(luminance), c, luminance / (luminance - lowest));
    return max(c, 0.0);
}
