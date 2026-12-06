#version 460

// A step of the color chain (OB-COLOR-009): the picture from the transfer
// function and primaries of its source to those of its destination, with the
// tone and gamut mapping of the output. The math is the one of core/Color.cpp
// (colorTransformPixel), the reference of the tests: public formulas only
// (ITU-R BT.2087, BT.2100, BT.2390, SMPTE ST 2084, IEC 61966-2-1).
//
// In the working values, 1.0 is the diffuse white (203 nits, ITU-R BT.2408).

layout(set = 0, binding = 0) uniform sampler2D source;

layout(push_constant) uniform Parameters
{
    float m00, m01, m02;        // Row 0 of the matrix, linear to linear
    float m10, m11, m12;        // Row 1
    float m20, m21, m22;        // Row 2
    float sourceCurve;          // 0 linear, 1 g2.2, 2 g2.4, 3 g2.6, 4 sRGB, 5 PQ, 6 HLG
    float destCurve;
    float sourceLumaR, sourceLumaG, sourceLumaB;    // Luminance weights of the source primaries
    float destLumaR, destLumaG, destLumaB;
    float toneMapping;          // 1 to map the tones
    float toneInputNits;
    float toneOutputNits;
    float gamutMode;            // 0 none, 1 clip, 2 compress
} parameters;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

const float DiffuseWhite = 203.0;
const float HlgPeak = 1000.0;


float powerExponent(int curve)
{
    return curve == 1 ? 2.2 : (curve == 2 ? 2.4 : 2.6);
}

// SMPTE ST 2084: signal to display light (1.0 is 10000 nits), and back.
vec3 pqToLight(vec3 signal)
{
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 4096.0 * 128.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 4096.0 * 32.0;
    const float c3 = 2392.0 / 4096.0 * 32.0;

    const vec3 p = pow(max(signal, vec3(0.0)), vec3(1.0 / m2));
    return pow(max(p - c1, vec3(0.0)) / (c2 - c3 * p), vec3(1.0 / m1));
}

vec3 pqFromLight(vec3 light)
{
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 4096.0 * 128.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 4096.0 * 32.0;
    const float c3 = 2392.0 / 4096.0 * 32.0;

    const vec3 y = pow(max(light, vec3(0.0)), vec3(m1));
    return pow((c1 + c2 * y) / (1.0 + c3 * y), vec3(m2));
}

float pqFromLightScalar(float light)
{
    return pqFromLight(vec3(light)).x;
}

float pqToLightScalar(float signal)
{
    return pqToLight(vec3(signal)).x;
}

// ITU-R BT.2100 HLG.
const float HlgA = 0.17883277;
const float HlgB = 0.28466892;
const float HlgC = 0.55991073;

vec3 hlgToScene(vec3 signal)
{
    const vec3 s = max(signal, vec3(0.0));
    const vec3 low = s * s / 3.0;
    const vec3 high = (exp((s - HlgC) / HlgA) + HlgB) / 12.0;
    return mix(high, low, lessThanEqual(s, vec3(0.5)));
}

vec3 hlgFromScene(vec3 scene)
{
    const vec3 e = max(scene, vec3(0.0));
    const vec3 low = sqrt(3.0 * e);
    const vec3 high = HlgA * log(max(12.0 * e - HlgB, vec3(1e-9))) + HlgC;
    return mix(high, low, lessThanEqual(e, vec3(1.0 / 12.0)));
}

vec3 srgbToLinear(vec3 value)
{
    const vec3 v = abs(value);
    const vec3 linear = mix(pow((v + 0.055) / 1.055, vec3(2.4)), v / 12.92, lessThanEqual(v, vec3(0.04045)));
    return sign(value) * linear;
}

vec3 srgbFromLinear(vec3 linear)
{
    const vec3 v = abs(linear);
    const vec3 encoded = mix(1.055 * pow(v, vec3(1.0 / 2.4)) - 0.055, 12.92 * v, lessThanEqual(v, vec3(0.0031308)));
    return sign(linear) * encoded;
}

vec3 decodeCurve(int curve, vec3 value, vec3 luma)
{
    if (curve == 0) {
        return value;
    }

    if (curve == 4) {
        return srgbToLinear(value);
    }

    if (curve == 5) {
        return pqToLight(value) * (10000.0 / DiffuseWhite);
    }

    if (curve == 6) {
        // The inverse OETF, then the OOTF of the BT.2100 system (gamma 1.2).
        const vec3 scene = hlgToScene(value);
        const float y = max(dot(luma, scene), 0.0);
        return scene * (HlgPeak * pow(y, 0.2) / DiffuseWhite);
    }

    return pow(max(value, vec3(0.0)), vec3(powerExponent(curve)));
}

vec3 encodeCurve(int curve, vec3 linear, vec3 luma)
{
    if (curve == 0) {
        return linear;
    }

    if (curve == 4) {
        return srgbFromLinear(linear);
    }

    if (curve == 5) {
        return pqFromLight(linear * (DiffuseWhite / 10000.0));
    }

    if (curve == 6) {
        const vec3 display = max(linear, vec3(0.0)) * (DiffuseWhite / HlgPeak);
        const float y = dot(luma, display);
        const float factor = y > 1e-12 ? pow(y, -1.0 / 6.0) : 0.0;
        return hlgFromScene(display * factor);
    }

    return pow(max(linear, vec3(0.0)), vec3(1.0 / powerExponent(curve)));
}

// ITU-R BT.2390: the knee and the spline in the PQ domain.
float toneMapNits(float nits, float inputNits, float outputNits)
{
    if (inputNits <= 0.0 || outputNits <= 0.0 || outputNits >= inputNits || nits <= 0.0) {
        return nits;
    }

    const float sourcePeak = pqFromLightScalar(inputNits / 10000.0);
    const float targetPeak = pqFromLightScalar(outputNits / 10000.0);
    const float maxLum = targetPeak / sourcePeak;
    const float knee = 1.5 * maxLum - 0.5;

    const float e1 = pqFromLightScalar(nits / 10000.0) / sourcePeak;
    float e2 = e1;

    if (e1 >= knee && knee < 1.0) {
        const float t = (e1 - knee) / (1.0 - knee);
        const float t2 = t * t;
        const float t3 = t2 * t;
        e2 = (2.0 * t3 - 3.0 * t2 + 1.0) * knee + (t3 - 2.0 * t2 + t) * (1.0 - knee) + (-2.0 * t3 + 3.0 * t2) * maxLum;
    }

    return pqToLightScalar(e2 * sourcePeak) * 10000.0;
}


void main()
{
    const vec4 sourceColor = texture(source, inUV);

    const int sourceCurve = int(parameters.sourceCurve + 0.5);
    const int destCurve = int(parameters.destCurve + 0.5);
    const vec3 sourceLuma = vec3(parameters.sourceLumaR, parameters.sourceLumaG, parameters.sourceLumaB);
    const vec3 destLuma = vec3(parameters.destLumaR, parameters.destLumaG, parameters.destLumaB);

    // The source transfer function: from encoded to linear.
    const vec3 decoded = decodeCurve(sourceCurve, sourceColor.rgb, sourceLuma);

    // The matrix of the color spaces: linear to linear.
    vec3 linear = vec3(
        parameters.m00 * decoded.x + parameters.m01 * decoded.y + parameters.m02 * decoded.z,
        parameters.m10 * decoded.x + parameters.m11 * decoded.y + parameters.m12 * decoded.z,
        parameters.m20 * decoded.x + parameters.m21 * decoded.y + parameters.m22 * decoded.z
    );

    // The tone mapping: the peak channel carries it, the ratios are kept.
    if (parameters.toneMapping > 0.5) {
        const float peak = max(linear.x, max(linear.y, linear.z));

        if (peak > 0.0) {
            const float mapped = toneMapNits(peak * DiffuseWhite, parameters.toneInputNits, parameters.toneOutputNits) / DiffuseWhite;
            linear *= mapped / peak;
        }
    }

    // The gamut mapping of the output.
    const int gamutMode = int(parameters.gamutMode + 0.5);
    const float lowest = min(linear.x, min(linear.y, linear.z));

    if (gamutMode > 0 && lowest < 0.0) {
        if (gamutMode == 2) {
            const float luminance = dot(destLuma, linear);

            if (luminance > 0.0) {
                linear = vec3(luminance) + (linear - vec3(luminance)) * (luminance / (luminance - lowest));
            }
        }

        linear = max(linear, vec3(0.0));
    }

    // The destination transfer function: from linear to encoded. The
    // encoded values of a curve stay in [0, 1]; a linear destination keeps
    // the values over 1 (the HDR).
    vec3 converted = encodeCurve(destCurve, linear, destLuma);
    converted = (destCurve == 0) ? max(converted, vec3(0.0)) : clamp(converted, vec3(0.0), vec3(1.0));

    outColor = vec4(converted, sourceColor.a);
}
