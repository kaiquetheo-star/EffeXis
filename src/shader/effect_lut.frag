#version 460

// Applies a LUT to the picture (OB-COLOR-001, OB-COLOR-002): a 3D grid, a 1D
// curve, or a 1D shaper before the 3D grid. The entries come in a buffer (the
// floats of core/Lut.h, entries in RGB: the 1D first when there is a shaper,
// then the 3D, the red changing fastest).
//
// The 3D grid is read here, point by point, trilinear or tetrahedral, so that
// it does not depend on the filtering of the sampler and matches the CPU
// reference of core/Lut.cpp.

layout(set = 0, binding = 0) uniform sampler2D source;

layout(set = 0, binding = 1) readonly buffer LutEntries
{
    float entries[];
};

layout(push_constant) uniform Parameters
{
    vec4 inputScale;    // 1 / (domain max - min), per channel
    vec4 inputOffset;   // -min / (domain max - min), per channel
    vec4 sizes;         // x: entries per edge of the 3D (0: none), y: entries of the 1D (0: none), z: entries of the shaper (0: none), w: interpolation (0 trilinear, 1 tetrahedral)
    vec4 offsets;       // x: first float of the LUT, y: first float of the shaper
    vec4 limits;        // x: 1 to limit the input to [0, 1]
} parameters;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;


// The value of the grid at a point, red fastest, then green, then blue.
vec3 entry3D(int size, int first, ivec3 point)
{
    const int index = first + 3 * ((point.z * size + point.y) * size + point.x);
    return vec3(entries[index], entries[index + 1], entries[index + 2]);
}


vec3 lut1D(int size, int first, vec3 rgb)
{
    if (size < 2) {
        return rgb;
    }

    const vec3 x = clamp(rgb, 0.0, 1.0) * float(size - 1);
    const ivec3 index = clamp(ivec3(floor(x)), ivec3(0), ivec3(size - 2));
    const vec3 f = x - vec3(index);

    // Each channel reads its own entry of the curve.
    const vec3 before = vec3(entries[first + 3 * index.x], entries[first + 3 * index.y + 1], entries[first + 3 * index.z + 2]);
    const vec3 after = vec3(entries[first + 3 * index.x + 3], entries[first + 3 * index.y + 4], entries[first + 3 * index.z + 5]);

    return mix(before, after, f);
}


vec3 lut3DTetrahedral(int size, int first, vec3 rgb)
{
    const int last = size - 1;

    const vec3 x = clamp(rgb, 0.0, 1.0) * float(last);
    const ivec3 corner = clamp(ivec3(floor(x)), ivec3(0), ivec3(last - 1));
    const vec3 f = x - vec3(corner);

    // The cube is cut in six tetrahedra along the grey axis; the one that
    // holds the point weighs its four corners (Kasson et al., 1995).
    ivec3 a;
    ivec3 b;
    ivec3 c;
    ivec3 d;
    vec4 w;

    if (f.r > f.g) {
        if (f.g > f.b) {
            // red > green > blue
            a = ivec3(0, 0, 0); b = ivec3(1, 0, 0); c = ivec3(1, 1, 0); d = ivec3(1, 1, 1);
            w = vec4(1.0 - f.r, f.r - f.g, f.g - f.b, f.b);
        }
        else if (f.r > f.b) {
            // red > blue > green
            a = ivec3(0, 0, 0); b = ivec3(1, 0, 0); c = ivec3(1, 0, 1); d = ivec3(1, 1, 1);
            w = vec4(1.0 - f.r, f.r - f.b, f.b - f.g, f.g);
        }
        else {
            // blue > red > green
            a = ivec3(0, 0, 0); b = ivec3(0, 0, 1); c = ivec3(1, 0, 1); d = ivec3(1, 1, 1);
            w = vec4(1.0 - f.b, f.b - f.r, f.r - f.g, f.g);
        }
    }
    else {
        if (f.b > f.g) {
            // blue > green > red
            a = ivec3(0, 0, 0); b = ivec3(0, 0, 1); c = ivec3(0, 1, 1); d = ivec3(1, 1, 1);
            w = vec4(1.0 - f.b, f.b - f.g, f.g - f.r, f.r);
        }
        else if (f.b > f.r) {
            // green > blue > red
            a = ivec3(0, 0, 0); b = ivec3(0, 1, 0); c = ivec3(0, 1, 1); d = ivec3(1, 1, 1);
            w = vec4(1.0 - f.g, f.g - f.b, f.b - f.r, f.r);
        }
        else {
            // green > red > blue
            a = ivec3(0, 0, 0); b = ivec3(0, 1, 0); c = ivec3(1, 1, 0); d = ivec3(1, 1, 1);
            w = vec4(1.0 - f.g, f.g - f.r, f.r - f.b, f.b);
        }
    }

    return w.x * entry3D(size, first, corner + a)
        + w.y * entry3D(size, first, corner + b)
        + w.z * entry3D(size, first, corner + c)
        + w.w * entry3D(size, first, corner + d);
}


vec3 lut3DTrilinear(int size, int first, vec3 rgb)
{
    const int last = size - 1;

    const vec3 x = clamp(rgb, 0.0, 1.0) * float(last);
    const ivec3 corner = clamp(ivec3(floor(x)), ivec3(0), ivec3(last - 1));
    const vec3 f = x - vec3(corner);

    const vec3 low = vec3(1.0) - f;

    const vec3 c000 = entry3D(size, first, corner + ivec3(0, 0, 0));
    const vec3 c100 = entry3D(size, first, corner + ivec3(1, 0, 0));
    const vec3 c010 = entry3D(size, first, corner + ivec3(0, 1, 0));
    const vec3 c110 = entry3D(size, first, corner + ivec3(1, 1, 0));
    const vec3 c001 = entry3D(size, first, corner + ivec3(0, 0, 1));
    const vec3 c101 = entry3D(size, first, corner + ivec3(1, 0, 1));
    const vec3 c011 = entry3D(size, first, corner + ivec3(0, 1, 1));
    const vec3 c111 = entry3D(size, first, corner + ivec3(1, 1, 1));

    const vec3 lowRed = mix(c000, c100, f.r);
    const vec3 highRed = mix(c010, c110, f.r);
    const vec3 lowRedBlue = mix(c001, c101, f.r);
    const vec3 highRedBlue = mix(c011, c111, f.r);

    const vec3 lowGreen = mix(lowRed, highRed, f.g);
    const vec3 highGreen = mix(lowRedBlue, highRedBlue, f.g);

    return mix(lowGreen, highGreen, f.b);
}


void main()
{
    const vec4 sourceColor = texture(source, inUV);

    vec3 rgb = sourceColor.rgb * parameters.inputScale.rgb + parameters.inputOffset.rgb;

    if (parameters.limits.x > 0.5) {
        rgb = clamp(rgb, 0.0, 1.0);
    }

    const int shaperSize = int(parameters.sizes.z + 0.5);

    if (shaperSize >= 2) {
        rgb = lut1D(shaperSize, int(parameters.offsets.y + 0.5), rgb);
    }

    const int size3D = int(parameters.sizes.x + 0.5);
    const int size1D = int(parameters.sizes.y + 0.5);
    const int first = int(parameters.offsets.x + 0.5);

    if (size3D >= 2) {
        rgb = (parameters.sizes.w > 0.5) ? lut3DTetrahedral(size3D, first, rgb) : lut3DTrilinear(size3D, first, rgb);
    }
    else if (size1D >= 2) {
        rgb = lut1D(size1D, first, rgb);
    }

    outColor = vec4(clamp(rgb, 0.0, 1.0), sourceColor.a);
}
