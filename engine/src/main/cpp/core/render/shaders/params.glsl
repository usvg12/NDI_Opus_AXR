// Parameters shared by all passes. Must match PassParams in color_plan.h (std140: vec4s and ivec4s only).

layout(set = 0, binding = 4, std140) uniform Params {
    vec4 toRgb[3];     // Each row: weights of (Y or R, Cb or G, Cr or B), then an offset. Input is codes / max code.
    vec4 gamut[3];     // Linear-light change of primaries, one row each; w: the display's luminance weights.
    vec4 key;          // xy: key colour (Cb, Cr, centred); z, w: distances where alpha is 0 and 1.
    vec4 despill;      // xy: unit vector towards the key colour; z: strength; w: chroma value of grey.
    vec4 tone;         // x: source peak (nits), y: display peak (nits), z: HLG system gamma, w: display gamma.
    vec4 dither;       // x: above 0 to dither; yz: per-frame noise offset; w: highest code of the surface.
    vec4 luma;         // xyz: weights of R, G and B in Y. For keying RGB sources.
    ivec4 picture;     // xy: size in pixels; z: width of one eye (chroma must not cross); w: flags, see below.
    ivec4 field;       // x: parity of the newest field; y: earlier fields available; zw: where to start reading,
                       //    to exchange the two eyes.
} params;

const int kSwapRedAndBlue = 1;
const int kOnBlack = 2;  // Transparent parts of the picture become black.
