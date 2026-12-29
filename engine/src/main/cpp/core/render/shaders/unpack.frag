#version 450
#extension GL_GOOGLE_include_directive : require

precision highp float;
precision highp int;

// Turns the sender's samples into RGB at the source's own resolution: chroma up-sampling, colour conversion,
// keying, and tone mapping if the surface cannot take HDR.

#include "params.glsl"
#include "color.glsl"
#include "output.glsl"

const int kPacked422 = 0;      // One RGBA8 texel holds Cb Y0 Cr Y1.
const int kSemiPlanar422 = 1;  // Y; CbCr at half width.
const int kSemiPlanar420 = 2;  // Y; CbCr at half width and height.
const int kPlanar420 = 3;      // Y; Cb; Cr.
const int kRgba = 4;
const int kPlanar444 = 5;      // Y; Cb; Cr, all at full size.

const int kAlphaOpaque = 0;
const int kAlphaPlane = 1;     // The last plane: 1 (packed), 2 (semi-planar) or 3 (planar).
const int kAlphaTexel = 2;     // The fourth component of an RGBA texel.

const int kToneNone = 0;       // The surface takes the signal as it is.
const int kToneGamma = 1;      // SDR with a different display gamma.
const int kToneGamut = 2;      // SDR with different primaries.
const int kToneHlgToPq = 3;
const int kTonePqToSdr = 4;
const int kToneHlgToSdr = 5;

layout(constant_id = 0) const int kLayout = 0;
layout(constant_id = 1) const int kAlpha = 0;
layout(constant_id = 2) const int kTone = 0;
layout(constant_id = 3) const bool kKey = false;
layout(constant_id = 4) const bool kFinal = false;
layout(constant_id = 5) const bool kSixteenBit = false;

layout(set = 0, binding = 0) uniform highp usampler2D plane0;
layout(set = 0, binding = 1) uniform highp usampler2D plane1;
layout(set = 0, binding = 2) uniform highp usampler2D plane2;
layout(set = 0, binding = 3) uniform highp usampler2D plane3;

layout(location = 0) out vec4 color;

const float kUnit = kSixteenBit ? 1.0 / 65535.0 : 1.0 / 255.0;

vec2 chromaAt(int x, int y) {
    if (kLayout == kPacked422) return vec2(texelFetch(plane0, ivec2(x, y), 0).rb);
    if (kLayout == kPlanar420 || kLayout == kPlanar444) {
        return vec2(texelFetch(plane1, ivec2(x, y), 0).r, texelFetch(plane2, ivec2(x, y), 0).r);
    }
    return vec2(texelFetch(plane1, ivec2(x, y), 0).rg);
}

// 4:2:2 chroma is sited on the even pixels. Odd ones get a four-tap cubic between their neighbours, kept
// within those neighbours so that a sharp edge does not ring. `eye` stops one eye bleeding into the other.
vec2 chromaRow(ivec2 at, int row) {
    int here = at.x >> 1;
    if ((at.x & 1) == 0) return chromaAt(here, row);
    int first = params.picture.z > 0 ? at.x / params.picture.z * (params.picture.z >> 1) : 0;
    int last = params.picture.z > 0 ? first + (params.picture.z >> 1) - 1 : (params.picture.x >> 1) - 1;
    vec2 a = chromaAt(max(here - 1, first), row);
    vec2 b = chromaAt(here, row);
    vec2 c = chromaAt(min(here + 1, last), row);
    vec2 d = chromaAt(min(here + 2, last), row);
    return clamp((9.0 * (b + c) - (a + d)) * 0.0625, min(b, c), max(b, c));
}

vec2 chroma(ivec2 at) {
    if (kLayout == kPlanar444) return chromaAt(at.x, at.y);
    if (kLayout != kSemiPlanar420 && kLayout != kPlanar420) return chromaRow(at, at.y);
    // 4:2:0 chroma lies between pairs of lines: three quarters of the nearer row and a quarter of the other.
    int near = at.y >> 1;
    int far = clamp(near + ((at.y & 1) == 0 ? -1 : 1), 0, (params.picture.y >> 1) - 1);
    return mix(chromaRow(at, near), chromaRow(at, far), 0.25);
}

vec3 convert(vec3 samples) {
    return vec3(dot(params.toRgb[0].xyz, samples), dot(params.toRgb[1].xyz, samples), dot(params.toRgb[2].xyz, samples)) +
           vec3(params.toRgb[0].w, params.toRgb[1].w, params.toRgb[2].w);
}

vec3 changeGamut(vec3 linear) {
    vec3 c = vec3(dot(params.gamut[0].xyz, linear), dot(params.gamut[1].xyz, linear), dot(params.gamut[2].xyz, linear));
    return fitGamut(c, vec3(params.gamut[0].w, params.gamut[1].w, params.gamut[2].w));
}

vec3 tone(vec3 v) {
    if (kTone == kToneGamma) return srgbEncode(pow(v, vec3(params.tone.w)));
    if (kTone == kToneGamut) return srgbEncode(changeGamut(srgbDecode(v)));
    if (kTone == kToneHlgToPq) return pqEncode(hlgToNits(v, params.tone.x, params.tone.z) / 10000.0);
    if (kTone == kTonePqToSdr || kTone == kToneHlgToSdr) {
        vec3 nits = kTone == kTonePqToSdr ? pqDecode(v) * 10000.0 : hlgToNits(v, params.tone.x, params.tone.z);
        return srgbEncode(changeGamut(rollOff(nits, params.tone.x, params.tone.y) / params.tone.y));
    }
    return v;
}

void main() {
    ivec2 at = (ivec2(gl_FragCoord.xy) + params.field.zw) % params.picture.xy;
    vec3 samples;
    float alpha = 1.0;
    if (kLayout == kRgba) {
        vec4 texel = vec4(texelFetch(plane0, at, 0)) * kUnit;
        samples = (params.picture.w & kSwapRedAndBlue) != 0 ? texel.bgr : texel.rgb;
        if (kAlpha == kAlphaTexel) alpha = texel.a;
    } else {
        float luma;
        if (kLayout == kPacked422) {
            uvec4 pair = texelFetch(plane0, ivec2(at.x >> 1, at.y), 0);
            luma = float((at.x & 1) == 0 ? pair.g : pair.a);
        } else {
            luma = float(texelFetch(plane0, at, 0).r);
        }
        samples = vec3(luma, chroma(at)) * kUnit;
        if (kAlpha == kAlphaPlane) {
            if (kLayout == kPacked422) alpha = float(texelFetch(plane1, at, 0).r) * kUnit;
            else if (kLayout == kPlanar444) alpha = float(texelFetch(plane3, at, 0).r) * kUnit;
            else alpha = float(texelFetch(plane2, at, 0).r) * kUnit;
        }
    }

    if (kKey) {
        if (kLayout == kRgba) {  // It is the chroma that tells what to remove. `toRgb` expects this as well.
            float luma = dot(params.luma.xyz, samples);
            samples = vec3(luma, 0.5 * (samples.b - luma) / (1.0 - params.luma.z), 0.5 * (samples.r - luma) / (1.0 - params.luma.x));
        }
        // Distance from the key colour in the chroma plane decides how much of the pixel is background.
        vec2 c = samples.yz - params.despill.w;
        alpha *= smoothstep(params.key.z, params.key.w, distance(c, params.key.xy));
        // What is left of the key's colour is light spilled onto the subject: take it out.
        float spill = max(dot(c, params.despill.xy), 0.0);
        samples.yz -= params.despill.xy * spill * params.despill.z;
    }

    vec4 result = vec4(tone(clamp(convert(samples), 0.0, 1.0)), alpha);
    result.rgb *= result.a;  // Premultiplied from here on, so that scaling does not pull in hidden colours.
    color = kFinal ? finish(result, gl_FragCoord.xy) : result;
}
