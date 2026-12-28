// The last thing done to every pixel before it reaches the surface.

// Interleaved gradient noise: cheap, and its error is spread so evenly that it cannot be seen.
float gradientNoise(vec2 at) { return fract(52.9829189 * fract(dot(at, vec2(0.06711056, 0.00583715)))); }

// `c` has premultiplied alpha; SceneCore blends surfaces with straight alpha.
vec4 finish(vec4 c, vec2 at) {
    if ((params.picture.w & kOnBlack) != 0) c.a = 1.0;
    if (c.a <= 0.0) return vec4(0.0);
    c.rgb = clamp(c.rgb / min(c.a, 1.0), 0.0, 1.0);
    vec3 threshold = vec3(0.5);
    if (params.dither.x > 0.0) {
        // Different noise for each component and each frame, so that no pattern has time to register.
        threshold = vec3(gradientNoise(at + params.dither.yz), gradientNoise(at + params.dither.zy + 47.0),
                         gradientNoise(at - params.dither.yz + 113.0));
    }
    // Round here rather than leave it to the hardware, which Vulkan allows to truncate. A value that is
    // already an exact code comes out the same whichever way it converts.
    c.rgb = floor(c.rgb * params.dither.w + threshold) / params.dither.w;
    c.a = floor(min(c.a, 1.0) * params.dither.w + 0.5) / params.dither.w;
    return min(c, 1.0);
}
