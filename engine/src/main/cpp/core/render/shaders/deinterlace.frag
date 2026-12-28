#version 450
#extension GL_GOOGLE_include_directive : require

precision highp float;
precision highp int;

// Motion-adaptive de-interlacing that never waits for a future field.
//
// Where the last fields agree the picture is still, and the missing lines are taken from the previous field:
// full vertical detail, no flicker. Where they disagree something moved, and the line is interpolated along
// edges within the newest field. In between, the difference limits how far the two may diverge.

#include "params.glsl"
#include "output.glsl"

layout(constant_id = 0) const bool kFinal = false;

layout(set = 0, binding = 0) uniform highp sampler2D newest;
layout(set = 0, binding = 1) uniform highp sampler2D previous1;  // Opposite parity: has the missing lines.
layout(set = 0, binding = 2) uniform highp sampler2D previous2;  // Same parity as the newest.
layout(set = 0, binding = 3) uniform highp sampler2D previous3;  // Same parity as previous1.

layout(location = 0) out vec4 color;

const vec3 kLuma = vec3(0.25, 0.65, 0.1);

vec4 take(sampler2D from, int x, int line) {
    return texelFetch(from, clamp(ivec2(x, line), ivec2(0), textureSize(from, 0) - 1), 0);
}

float luma(int x, int line) { return dot(take(newest, x, line).rgb, kLuma); }

float difference(vec4 a, vec4 b) {
    vec4 d = abs(a - b);
    return max(max(d.r, d.g), max(d.b, d.a));
}

// Follows the direction in which the lines above and below match best. Straight down wins unless another
// direction is clearly better, because a wrong diagonal looks far worse than a soft one.
vec4 interpolateEdge(int x, int above, int below) {
    int best = 0;
    float bestScore = 1e9;
    for (int k = 0; k < 5; ++k) {
        int d = k == 0 ? 0 : (k == 1 ? -1 : (k == 2 ? 1 : (k == 3 ? -2 : 2)));
        float score = 0.02 * float(abs(d));
        for (int i = -1; i <= 1; ++i) score += abs(luma(x + d + i, above) - luma(x - d + i, below));
        if (score < bestScore) {
            bestScore = score;
            best = d;
        }
    }
    return 0.5 * (take(newest, x + best, above) + take(newest, x - best, below));
}

vec4 deinterlace(ivec2 at) {
    int line = at.y >> 1;
    if ((at.y & 1) == params.field.x) return take(newest, at.x, line);
    int above = params.field.x == 0 ? line : line - 1;
    int below = above + 1;
    vec4 spatial = interpolateEdge(at.x, above, below);
    if (params.field.y < 3) return spatial;  // Not enough history yet to tell movement from stillness.
    vec4 still = take(previous1, at.x, line);
    float moved = difference(still, take(previous3, at.x, line));
    moved = max(moved, difference(take(newest, at.x, above), take(previous2, at.x, above)));
    moved = max(moved, difference(take(newest, at.x, below), take(previous2, at.x, below)));
    return clamp(spatial, still - moved, still + moved);
}

void main() {
    vec4 c = deinterlace(ivec2(gl_FragCoord.xy));
    color = kFinal ? finish(c, gl_FragCoord.xy) : c;
}
