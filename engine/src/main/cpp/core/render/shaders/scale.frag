#version 450
#extension GL_GOOGLE_include_directive : require

precision highp float;
precision highp int;

// One axis of a separable resampler. The weights were worked out on the CPU, once per size. Row 0 of the table
// holds the first source texel, the limits to stay within, and which taps are nearest; the rows after it hold
// four weights each. See scaler.h.

#include "params.glsl"
#include "output.glsl"

layout(constant_id = 0) const int kTaps = 8;         // A multiple of four.
layout(constant_id = 1) const bool kVertical = false;
layout(constant_id = 2) const bool kSquare = false;  // Work in (roughly) linear light on the way in...
layout(constant_id = 3) const bool kRoot = false;    // ...and undo it on the way out.
layout(constant_id = 4) const bool kFinal = false;

layout(set = 0, binding = 0) uniform highp sampler2D source;
layout(set = 0, binding = 1) uniform highp sampler2D weights;

layout(location = 0) out vec4 color;

void main() {
    ivec2 at = ivec2(gl_FragCoord.xy);
    int along = kVertical ? at.y : at.x;
    ivec4 span = ivec4(texelFetch(weights, ivec2(along, 0), 0));
    int nearestFirst = span.w >> 8, nearestLast = span.w & 255;

    vec4 sum = vec4(0.0), low = vec4(1e9), high = vec4(-1e9);
    for (int group = 0; group < kTaps / 4; ++group) {
        vec4 w = texelFetch(weights, ivec2(along, 1 + group), 0);
        for (int k = 0; k < 4; ++k) {
            int tap = group * 4 + k;
            int position = clamp(span.x + tap, span.y, span.z);
            vec4 s = texelFetch(source, kVertical ? ivec2(at.x, position) : ivec2(position, at.y), 0);
            if (kSquare) s.rgb *= s.rgb;
            sum += s * w[k];
            if (tap >= nearestFirst && tap <= nearestLast) {
                low = min(low, s);
                high = max(high, s);
            }
        }
    }
    // Sharp kernels overshoot at hard edges. Pulling most of the way back to the range of the nearest texels
    // removes the halo and keeps the sharpness.
    sum = mix(sum, clamp(sum, low, high), 0.8);
    sum = max(sum, 0.0);
    if (kRoot) sum.rgb = sqrt(sum.rgb);
    color = kFinal ? finish(sum, gl_FragCoord.xy) : sum;
}
