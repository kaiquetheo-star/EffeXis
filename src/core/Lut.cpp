#include <core/Lut.h>

#include <core/VideoEffects.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string_view>


namespace core
{

namespace {

// The entries of a 3D LUT per edge, at most: a bigger one is refused
// (an error, not a program that grows without limit).
constexpr int MaxSize3D = 129;
constexpr int MaxSize1D = 65536;


std::string_view trim(std::string_view text)
{
    const size_t first = text.find_first_not_of(" \t\r\n");

    if (first == std::string_view::npos) {
        return {};
    }

    const size_t last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}


// A number of a line of the file, when it is one.
bool number(std::string_view token, float& value)
{
    const std::string text(token);
    char* end = nullptr;
    value = std::strtof(text.c_str(), &end);

    return end == text.c_str() + text.size() && std::isfinite(value);
}


// The tokens of a line, the comment removed.
std::vector<std::string> tokensOf(std::string_view line)
{
    if (const size_t hash = line.find('#'); hash != std::string_view::npos) {
        line = line.substr(0, hash);
    }

    std::vector<std::string> tokens;
    std::string_view text = trim(line);

    while (!text.empty()) {
        const size_t space = text.find_first_of(" \t");
        tokens.emplace_back(text.substr(0, space));
        text = (space == std::string_view::npos) ? std::string_view() : trim(text.substr(space));
    }

    return tokens;
}


float component(const std::array<float, 3>& rgb, int index) { return rgb[(size_t)index]; }

} // namespace


std::array<float, 3> Lut::apply1D(const std::array<float, 3>& rgb) const
{
    if (size1D < 2) {
        return rgb;
    }

    const int n = size1D;
    std::array<float, 3> out = {};

    for (int channel = 0; channel < 3; channel++) {
        const float x = std::clamp(component(rgb, channel), 0.f, 1.f) * (float)(n - 1);
        int index = std::clamp((int)std::floor(x), 0, n - 2);
        const float f = x - (float)index;

        const size_t entry = 3 * (size_t)index + (size_t)channel;
        out[(size_t)channel] = entries[entry] * (1.f - f) + entries[entry + 3] * f;
    }

    return out;
}


std::array<float, 3> Lut::apply3D(const std::array<float, 3>& rgb, LutInterpolation interpolation) const
{
    if (size3D < 2) {
        return rgb;
    }

    const int n = size3D;
    const int last = n - 1;

    int corner[3];
    float f[3];

    for (int channel = 0; channel < 3; channel++) {
        const float x = std::clamp(component(rgb, channel), 0.f, 1.f) * (float)last;
        corner[channel] = std::clamp((int)std::floor(x), 0, last - 1);
        f[channel] = x - (float)corner[channel];
    }

    const size_t base = (size_t)lutOffset();

    // The value at a point of the grid, red fastest, then green, then blue.
    const auto at = [&](int r, int g, int b) {
        const size_t entry = base + 3 * (((size_t)b * n + g) * n + r);
        return std::array<float, 3>{ entries[entry], entries[entry + 1], entries[entry + 2] };
    };

    std::array<float, 3> out = {};

    if (interpolation == LutInterpolation::Trilinear) {
        for (int dr = 0; dr <= 1; dr++) {
            for (int dg = 0; dg <= 1; dg++) {
                for (int db = 0; db <= 1; db++) {
                    const float weight = (dr ? f[0] : 1.f - f[0]) * (dg ? f[1] : 1.f - f[1]) * (db ? f[2] : 1.f - f[2]);
                    const std::array<float, 3> value = at(corner[0] + dr, corner[1] + dg, corner[2] + db);

                    for (int channel = 0; channel < 3; channel++) {
                        out[(size_t)channel] += weight * value[(size_t)channel];
                    }
                }
            }
        }

        return out;
    }

    // Tetrahedral: the cube is cut in the six tetrahedra along the grey
    // axis, and the one that holds the point weighs its four corners
    // (Kasson et al., 1995).
    const float fr = f[0];
    const float fg = f[1];
    const float fb = f[2];

    int offsets[4][3];
    float weights[4];

    if (fr > fg) {
        if (fg > fb) {
            // red > green > blue
            const int o[4][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 1, 1, 1 } };
            std::copy(&o[0][0], &o[0][0] + 12, &offsets[0][0]);
            weights[0] = 1.f - fr;
            weights[1] = fr - fg;
            weights[2] = fg - fb;
            weights[3] = fb;
        }
        else if (fr > fb) {
            // red > blue > green
            const int o[4][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 0, 1 }, { 1, 1, 1 } };
            std::copy(&o[0][0], &o[0][0] + 12, &offsets[0][0]);
            weights[0] = 1.f - fr;
            weights[1] = fr - fb;
            weights[2] = fb - fg;
            weights[3] = fg;
        }
        else {
            // blue > red > green
            const int o[4][3] = { { 0, 0, 0 }, { 0, 0, 1 }, { 1, 0, 1 }, { 1, 1, 1 } };
            std::copy(&o[0][0], &o[0][0] + 12, &offsets[0][0]);
            weights[0] = 1.f - fb;
            weights[1] = fb - fr;
            weights[2] = fr - fg;
            weights[3] = fg;
        }
    }
    else {
        if (fb > fg) {
            // blue > green > red
            const int o[4][3] = { { 0, 0, 0 }, { 0, 0, 1 }, { 0, 1, 1 }, { 1, 1, 1 } };
            std::copy(&o[0][0], &o[0][0] + 12, &offsets[0][0]);
            weights[0] = 1.f - fb;
            weights[1] = fb - fg;
            weights[2] = fg - fr;
            weights[3] = fr;
        }
        else if (fb > fr) {
            // green > blue > red
            const int o[4][3] = { { 0, 0, 0 }, { 0, 1, 0 }, { 0, 1, 1 }, { 1, 1, 1 } };
            std::copy(&o[0][0], &o[0][0] + 12, &offsets[0][0]);
            weights[0] = 1.f - fg;
            weights[1] = fg - fb;
            weights[2] = fb - fr;
            weights[3] = fr;
        }
        else {
            // green > red > blue
            const int o[4][3] = { { 0, 0, 0 }, { 0, 1, 0 }, { 1, 1, 0 }, { 1, 1, 1 } };
            std::copy(&o[0][0], &o[0][0] + 12, &offsets[0][0]);
            weights[0] = 1.f - fg;
            weights[1] = fg - fr;
            weights[2] = fr - fb;
            weights[3] = fb;
        }
    }

    for (int i = 0; i < 4; i++) {
        const std::array<float, 3> value = at(corner[0] + offsets[i][0], corner[1] + offsets[i][1], corner[2] + offsets[i][2]);

        for (int channel = 0; channel < 3; channel++) {
            out[(size_t)channel] += weights[i] * value[(size_t)channel];
        }
    }

    return out;
}


std::array<float, 3> Lut::apply(const std::array<float, 3>& rgb, LutInterpolation interpolation) const
{
    // The input in [0, 1] of the LUT.
    std::array<float, 3> p = {};

    for (int channel = 0; channel < 3; channel++) {
        const float range = domainMax[(size_t)channel] - domainMin[(size_t)channel];
        const float value = (range != 0.f) ? (component(rgb, channel) - domainMin[(size_t)channel]) / range : 0.f;
        p[(size_t)channel] = std::clamp(value, 0.f, 1.f);
    }

    if (shaper && size1D >= 2) {
        p = apply1D(p);
    }

    if (size3D >= 2) {
        return apply3D(p, interpolation);
    }

    if (size1D >= 2) {
        return apply1D(p);
    }

    return p;
}


bool Lut::readCube(const std::string& text, std::string& error)
{
    size3D = 0;
    size1D = 0;
    shaper = false;
    domainMin = { 0.f, 0.f, 0.f };
    domainMax = { 1.f, 1.f, 1.f };
    title.clear();
    entries.clear();
    error.clear();

    std::vector<float> data;
    bool has3D = false;
    bool has1D = false;

    // A file saved with a UTF-8 byte order mark.
    std::string body = text;

    if (body.compare(0, 3, "\xEF\xBB\xBF") == 0) {
        body.erase(0, 3);
    }

    std::istringstream stream(body);
    std::string line;
    int lineNumber = 0;

    const auto fail = [&](const std::string& why) {
        error = "line " + std::to_string(lineNumber) + ": " + why;
        entries.clear();
        size1D = 0;
        size3D = 0;
        return false;
    };

    while (std::getline(stream, line)) {
        lineNumber++;

        const std::vector<std::string> tokens = tokensOf(line);

        if (tokens.empty()) {
            continue;
        }

        const std::string& first = tokens[0];

        if (first == "TITLE") {
            // The rest of the line, in quotes.
            if (const size_t quote = line.find('"'); quote != std::string::npos) {
                const size_t end = line.find('"', quote + 1);
                title = (end != std::string::npos) ? line.substr(quote + 1, end - quote - 1) : line.substr(quote + 1);
            }

            continue;
        }

        if (first == "LUT_1D_SIZE" || first == "LUT_3D_SIZE") {
            if (tokens.size() != 2) {
                return fail("missing size");
            }

            float value = 0.f;

            if (!number(tokens[1], value) || value != std::floor(value)) {
                return fail("bad size");
            }

            const int size = (int)value;

            if (first == "LUT_1D_SIZE") {
                if (size < 2 || size > MaxSize1D) {
                    return fail("1D size out of range");
                }

                size1D = size;
                has1D = true;
            }
            else {
                if (size < 2 || size > MaxSize3D) {
                    return fail("3D size out of range");
                }

                size3D = size;
                has3D = true;
            }

            continue;
        }

        if (first == "DOMAIN_MIN" || first == "DOMAIN_MAX" || first == "LUT_3D_INPUT_RANGE") {
            const bool range = (first == "LUT_3D_INPUT_RANGE");
            const size_t expected = range ? 2 : 3;

            if (tokens.size() != expected + 1) {
                return fail("bad domain");
            }

            float values[2] = { 0.f, 1.f };

            for (size_t i = 0; i < expected; i++) {
                if (!number(tokens[i + 1], values[i])) {
                    return fail("bad domain");
                }
            }

            for (int channel = 0; channel < 3; channel++) {
                if (range) {
                    domainMin[(size_t)channel] = values[0];
                    domainMax[(size_t)channel] = values[1];
                }
                else if (first == "DOMAIN_MIN") {
                    domainMin[(size_t)channel] = values[channel];
                }
                else {
                    domainMax[(size_t)channel] = values[channel];
                }
            }

            continue;
        }

        // A point of the LUT: three values.
        if (tokens.size() == 3) {
            float rgb[3] = {};

            for (int i = 0; i < 3; i++) {
                if (!number(tokens[(size_t)i], rgb[i])) {
                    return fail("bad value");
                }
            }

            data.insert(data.end(), { rgb[0], rgb[1], rgb[2] });
            continue;
        }

        return fail("unexpected \"" + first + "\"");
    }

    error.clear();

    if (!has1D && !has3D) {
        error = "no LUT_1D_SIZE nor LUT_3D_SIZE";
        return false;
    }

    for (int channel = 0; channel < 3; channel++) {
        if (!(domainMax[(size_t)channel] > domainMin[(size_t)channel])) {
            error = "bad domain";
            return false;
        }
    }

    // The 1D comes before the 3D in the file; the two together: the 1D is
    // the shaper of the 3D.
    const bool both = has1D && has3D;
    const size_t expected = (has1D ? (size_t)size1D * 3 : 0) + (has3D ? (size_t)size3D * (size_t)size3D * (size_t)size3D * 3 : 0);

    if (data.size() < expected) {
        size1D = 0;
        size3D = 0;
        error = "truncated: " + std::to_string(data.size() / 3) + " of " + std::to_string(expected / 3) + " points";
        return false;
    }

    if (data.size() > expected) {
        size1D = 0;
        size3D = 0;
        error = "too many points: " + std::to_string(data.size() / 3) + " for " + std::to_string(expected / 3);
        return false;
    }

    data.resize(expected);
    entries = std::move(data);
    shaper = both;

    if (!has3D) {
        // The 1D curve alone.
        size3D = 0;
    }

    return true;
}


Lut lutFromCubeFile(const std::filesystem::path& path, std::string& error)
{
    std::ifstream file(path, std::ios::binary);

    if (!file) {
        error = "file not found";
        return {};
    }

    std::stringstream buffer;
    buffer << file.rdbuf();

    Lut lut;
    lut.readCube(buffer.str(), error);
    return lut;
}


std::vector<float> identityLut3D(int size)
{
    const int n = std::max(2, size);
    std::vector<float> entries((size_t)n * (size_t)n * (size_t)n * 3, 0.f);

    for (int b = 0; b < n; b++) {
        for (int g = 0; g < n; g++) {
            for (int r = 0; r < n; r++) {
                const size_t entry = 3 * (((size_t)b * n + g) * n + r);
                entries[entry] = (float)r / (float)(n - 1);
                entries[entry + 1] = (float)g / (float)(n - 1);
                entries[entry + 2] = (float)b / (float)(n - 1);
            }
        }
    }

    return entries;
}


std::vector<float> identityLut1D(int size)
{
    const int n = std::max(2, size);
    std::vector<float> entries((size_t)n * 3, 0.f);

    for (int i = 0; i < n; i++) {
        const float value = (float)i / (float)(n - 1);
        entries[3 * (size_t)i] = value;
        entries[3 * (size_t)i + 1] = value;
        entries[3 * (size_t)i + 2] = value;
    }

    return entries;
}


ColorNode makeColorNode()
{
    ColorNode node;

    if (const VideoEffectInfo* info = videoEffectInfo("color")) {
        for (const VideoEffectParameter& parameter : info->parameters) {
            node.adjustment.emplace_back(parameter.defaultValue);
        }
    }

    return node;
}


std::string lutFileName(const std::string& path)
{
    if (path.empty()) {
        return {};
    }

    const std::u8string name = std::filesystem::path(path).filename().u8string();
    return std::string(name.begin(), name.end());
}

} // namespace core
