#include <core/Color.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <system_error>


namespace core
{

    // The matrix from linear RGB of a color space to CIE XYZ (row major),
    // from its primaries and its white point (all D65 here), as ITU-R BT.2087
    // and SMPTE RP 177 derive it. The Linear space has the primaries of
    // Rec.709. False for an unknown space.
    bool spaceMatrix(ColorSpace space, float out[9])
    {
        double xr, yr, xg, yg, xb, yb;

        switch (space) {
        case ColorSpace::Linear:
        case ColorSpace::Srgb:
        case ColorSpace::Rec709:
            xr = 0.640; yr = 0.330; xg = 0.300; yg = 0.600; xb = 0.150; yb = 0.060;
            break;
        case ColorSpace::Rec2020:
            xr = 0.708; yr = 0.292; xg = 0.170; yg = 0.797; xb = 0.131; yb = 0.046;
            break;
        case ColorSpace::P3D65:
            xr = 0.680; yr = 0.320; xg = 0.265; yg = 0.690; xb = 0.150; yb = 0.060;
            break;
        default:
            return false;
        }

        // The white point D65 (x 0.3127, y 0.3290), with Y = 1.
        const double white[3] = { 0.3127 / 0.3290, 1.0, (1.0 - 0.3127 - 0.3290) / 0.3290 };
        const double p[9] = {
            xr / yr, xg / yg, xb / yb,
            1.0, 1.0, 1.0,
            (1.0 - xr - yr) / yr, (1.0 - xg - yg) / yg, (1.0 - xb - yb) / yb
        };

        // The scale of each primary: the solution of P * s = white (Cramer).
        const auto determinant = [](const double m[9]) {
            return m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
        };

        const double det = determinant(p);

        if (std::fabs(det) < 1e-12) {
            return false;
        }

        double scale[3];

        for (int column = 0; column < 3; column++) {
            double m[9];
            for (int i = 0; i < 9; i++) m[i] = p[i];
            for (int row = 0; row < 3; row++) m[row * 3 + column] = white[row];
            scale[column] = determinant(m) / det;
        }

        for (int row = 0; row < 3; row++) {
            for (int column = 0; column < 3; column++) {
                out[row * 3 + column] = (float)(p[row * 3 + column] * scale[column]);
            }
        }

        return true;
    }

    // The inverse of a 3x3 matrix (Gauss-Jordan with partial pivoting).
    bool matrixInverse(const float in[9], float out[9])
    {
        float a[9];
        float inv[9];
        for (int i = 0; i < 9; i++) {
            a[i] = in[i];
            inv[i] = (i % 4 == 0) ? 1.f : 0.f;
        }

        for (int col = 0; col < 3; col++) {
            int pivot = col;
            for (int row = col + 1; row < 3; row++) {
                if (std::fabs(a[row * 3 + col]) > std::fabs(a[pivot * 3 + col])) pivot = row;
            }

            if (std::fabs(a[pivot * 3 + col]) < 1e-12f) return false;

            if (pivot != col) {
                for (int k = 0; k < 3; k++) {
                    std::swap(a[col * 3 + k], a[pivot * 3 + k]);
                    std::swap(inv[col * 3 + k], inv[pivot * 3 + k]);
                }
            }

            const float scale = a[col * 3 + col];
            for (int k = 0; k < 3; k++) {
                a[col * 3 + k] /= scale;
                inv[col * 3 + k] /= scale;
            }

            for (int row = 0; row < 3; row++) {
                if (row == col) continue;
                const float factor = a[row * 3 + col];
                for (int k = 0; k < 3; k++) {
                    a[row * 3 + k] -= factor * a[col * 3 + k];
                    inv[row * 3 + k] -= factor * inv[col * 3 + k];
                }
            }
        }

        for (int i = 0; i < 9; i++) out[i] = inv[i];
        return true;
    }

    // XYZ = matrix * vector, matrices in row major (row * 3 + column).
    void matrixVector(const float matrix[9], const float in[3], float out[3])
    {
        for (int row = 0; row < 3; row++) {
            out[row] = matrix[row * 3 + 0] * in[0] + matrix[row * 3 + 1] * in[1] + matrix[row * 3 + 2] * in[2];
        }
    }

    void matrixMultiply(const float a[9], const float b[9], float out[9])
    {
        float result[9];
        for (int row = 0; row < 3; row++) {
            for (int col = 0; col < 3; col++) {
                float value = 0.f;
                for (int k = 0; k < 3; k++) value += a[row * 3 + k] * b[k * 3 + col];
                result[row * 3 + col] = value;
            }
        }
        for (int i = 0; i < 9; i++) out[i] = result[i];
    }

    std::string colorSpaceName(ColorSpace space)
    {
        switch (space) {
        case ColorSpace::Linear: return "linear";
        case ColorSpace::Srgb: return "srgb";
        case ColorSpace::Rec709: return "rec709";
        case ColorSpace::Rec2020: return "rec2020";
        case ColorSpace::P3D65: return "p3d65";
        }
        return "rec709";
    }

    std::string colorGammaName(ColorGamma gamma)
    {
        switch (gamma) {
        case ColorGamma::Linear: return "linear";
        case ColorGamma::Gamma22: return "gamma22";
        case ColorGamma::Gamma24: return "gamma24";
        case ColorGamma::Gamma26: return "gamma26";
        case ColorGamma::Srgb: return "srgb";
        case ColorGamma::Pq: return "pq";
        case ColorGamma::Hlg: return "hlg";
        }
        return "gamma24";
    }

    ColorSpace colorSpaceFromName(const std::string& name)
    {
        if (name == "linear") return ColorSpace::Linear;
        if (name == "srgb") return ColorSpace::Srgb;
        if (name == "rec709") return ColorSpace::Rec709;
        if (name == "rec2020") return ColorSpace::Rec2020;
        if (name == "p3d65") return ColorSpace::P3D65;
        return ColorSpace::Rec709;
    }

    ColorGamma colorGammaFromName(const std::string& name)
    {
        if (name == "linear") return ColorGamma::Linear;
        if (name == "gamma22") return ColorGamma::Gamma22;
        if (name == "gamma24") return ColorGamma::Gamma24;
        if (name == "gamma26") return ColorGamma::Gamma26;
        if (name == "srgb") return ColorGamma::Srgb;
        if (name == "pq") return ColorGamma::Pq;
        if (name == "hlg") return ColorGamma::Hlg;
        return ColorGamma::Gamma24;
    }

    // The exponent of a power law gamma; 1 for the others (not used for them).
    float colorGammaValue(ColorGamma gamma)
    {
        switch (gamma) {
        case ColorGamma::Linear: return 1.f;
        case ColorGamma::Gamma22: return 2.2f;
        case ColorGamma::Gamma24: return 2.4f;
        case ColorGamma::Gamma26: return 2.6f;
        case ColorGamma::Srgb: return 2.4f;
        case ColorGamma::Pq:
        case ColorGamma::Hlg: return 1.f;
        }
        return 2.4f;
    }

    namespace
    {
        // SMPTE ST 2084 (ITU-R BT.2100): the signal to the display light, 1.0
        // being 10000 nits.
        double pqToLight(double signal)
        {
            const double m1 = 2610.0 / 16384.0;
            const double m2 = 2523.0 / 4096.0 * 128.0;
            const double c1 = 3424.0 / 4096.0;
            const double c2 = 2413.0 / 4096.0 * 32.0;
            const double c3 = 2392.0 / 4096.0 * 32.0;

            const double p = std::pow(std::max(signal, 0.0), 1.0 / m2);
            const double numerator = std::max(p - c1, 0.0);
            const double denominator = c2 - c3 * p;
            return std::pow(numerator / denominator, 1.0 / m1);
        }

        double pqFromLight(double light)
        {
            const double m1 = 2610.0 / 16384.0;
            const double m2 = 2523.0 / 4096.0 * 128.0;
            const double c1 = 3424.0 / 4096.0;
            const double c2 = 2413.0 / 4096.0 * 32.0;
            const double c3 = 2392.0 / 4096.0 * 32.0;

            const double y = std::pow(std::max(light, 0.0), m1);
            return std::pow((c1 + c2 * y) / (1.0 + c3 * y), m2);
        }

        // ITU-R BT.2100 HLG: the signal to the scene light, and back.
        constexpr double HlgA = 0.17883277;
        constexpr double HlgB = 0.28466892;      // 1 - 4a
        constexpr double HlgC = 0.55991073;      // 0.5 - a * ln(4a)

        double hlgToScene(double signal)
        {
            signal = std::max(signal, 0.0);
            return (signal <= 0.5) ? signal * signal / 3.0 : (std::exp((signal - HlgC) / HlgA) + HlgB) / 12.0;
        }

        double hlgFromScene(double scene)
        {
            scene = std::max(scene, 0.0);
            return (scene <= 1.0 / 12.0) ? std::sqrt(3.0 * scene) : HlgA * std::log(12.0 * scene - HlgB) + HlgC;
        }

        float powerDecode(float exponent, float value)
        {
            return (float)std::pow(std::max(value, 0.f), exponent);
        }

        float srgbDecode(float value)
        {
            const float sign = value < 0.f ? -1.f : 1.f;
            const float v = std::fabs(value);
            return sign * ((v <= 0.04045f) ? v / 12.92f : (float)std::pow((v + 0.055f) / 1.055f, 2.4f));
        }

        float srgbEncode(float linear)
        {
            const float sign = linear < 0.f ? -1.f : 1.f;
            const float v = std::fabs(linear);
            return sign * ((v <= 0.0031308f) ? 12.92f * v : 1.055f * (float)std::pow(v, 1.f / 2.4f) - 0.055f);
        }
    }

    void colorLuma(ColorSpace space, float out[3])
    {
        float matrix[9];

        if (!spaceMatrix(space, matrix)) {
            out[0] = 0.2126f; out[1] = 0.7152f; out[2] = 0.0722f;
            return;
        }

        out[0] = matrix[3];
        out[1] = matrix[4];
        out[2] = matrix[5];
    }

    void transferDecode(ColorGamma gamma, ColorSpace space, const float in[3], float out[3])
    {
        switch (gamma) {
        case ColorGamma::Linear:
            for (int i = 0; i < 3; i++) out[i] = in[i];
            return;
        case ColorGamma::Gamma22:
        case ColorGamma::Gamma24:
        case ColorGamma::Gamma26:
            for (int i = 0; i < 3; i++) out[i] = powerDecode(colorGammaValue(gamma), in[i]);
            return;
        case ColorGamma::Srgb:
            for (int i = 0; i < 3; i++) out[i] = srgbDecode(in[i]);
            return;
        case ColorGamma::Pq:
            for (int i = 0; i < 3; i++) out[i] = (float)(pqToLight(in[i]) * 10000.0 / DiffuseWhiteNits);
            return;
        case ColorGamma::Hlg: {
            // The inverse OETF to the scene light, then the OOTF of the
            // BT.2100 system (gamma 1.2 for a 1000 nit display) to the
            // display light.
            float weights[3];
            colorLuma(space, weights);

            double scene[3];
            for (int i = 0; i < 3; i++) scene[i] = hlgToScene(in[i]);

            const double luminance = weights[0] * scene[0] + weights[1] * scene[1] + weights[2] * scene[2];
            const double factor = HlgPeakNits * std::pow(std::max(luminance, 0.0), 0.2) / DiffuseWhiteNits;

            for (int i = 0; i < 3; i++) out[i] = (float)(scene[i] * factor);
            return;
        }
        }

        for (int i = 0; i < 3; i++) out[i] = in[i];
    }

    void transferEncode(ColorGamma gamma, ColorSpace space, const float in[3], float out[3])
    {
        switch (gamma) {
        case ColorGamma::Linear:
            for (int i = 0; i < 3; i++) out[i] = in[i];
            return;
        case ColorGamma::Gamma22:
        case ColorGamma::Gamma24:
        case ColorGamma::Gamma26:
            for (int i = 0; i < 3; i++) out[i] = powerDecode(1.f / colorGammaValue(gamma), in[i]);
            return;
        case ColorGamma::Srgb:
            for (int i = 0; i < 3; i++) out[i] = srgbEncode(in[i]);
            return;
        case ColorGamma::Pq:
            for (int i = 0; i < 3; i++) out[i] = (float)pqFromLight((double)std::max(in[i], 0.f) * DiffuseWhiteNits / 10000.0);
            return;
        case ColorGamma::Hlg: {
            // The display light to the scene light (the inverse OOTF), then
            // the OETF.
            float weights[3];
            colorLuma(space, weights);

            double display[3];
            for (int i = 0; i < 3; i++) display[i] = std::max((double)in[i], 0.0) * DiffuseWhiteNits / HlgPeakNits;

            const double luminance = weights[0] * display[0] + weights[1] * display[1] + weights[2] * display[2];

            // Ys^1.2 = luminance of the display, so Ys^-0.2 = luminance^(-1/6).
            const double factor = (luminance > 1e-12) ? std::pow(luminance, -1.0 / 6.0) : 0.0;

            for (int i = 0; i < 3; i++) out[i] = (float)hlgFromScene(display[i] * factor);
            return;
        }
        }

        for (int i = 0; i < 3; i++) out[i] = in[i];
    }

    // ITU-R BT.2390 (EETF): the knee and the spline in the PQ domain, for a
    // source of peak inputNits to a target of peak outputNits.
    float toneMapNits(float nits, float inputNits, float outputNits)
    {
        if (inputNits <= 0.f || outputNits <= 0.f || outputNits >= inputNits || nits <= 0.f) {
            return nits;
        }

        const double sourcePeak = pqFromLight(inputNits / 10000.0);
        const double targetPeak = pqFromLight(outputNits / 10000.0);

        if (sourcePeak <= 0.0) {
            return nits;
        }

        const double maxLum = targetPeak / sourcePeak;
        const double knee = 1.5 * maxLum - 0.5;

        double e1 = pqFromLight((double)nits / 10000.0) / sourcePeak;
        double e2 = e1;

        if (e1 >= knee && knee < 1.0) {
            const double t = (e1 - knee) / (1.0 - knee);
            const double t2 = t * t;
            const double t3 = t2 * t;
            e2 = (2.0 * t3 - 3.0 * t2 + 1.0) * knee + (t3 - 2.0 * t2 + t) * (1.0 - knee) + (-2.0 * t3 + 3.0 * t2) * maxLum;
        }

        return (float)(pqToLight(e2 * sourcePeak) * 10000.0);
    }

    namespace
    {
        void toneMapRgb(float inputNits, float outputNits, float rgb[3])
        {
            // The peak of the channels carries the mapping: the colors keep
            // their ratio.
            const float peak = std::max({ rgb[0], rgb[1], rgb[2] });

            if (peak <= 0.f) {
                return;
            }

            const float mapped = toneMapNits(peak * DiffuseWhiteNits, inputNits, outputNits) / DiffuseWhiteNits;
            const float ratio = mapped / peak;

            for (int i = 0; i < 3; i++) rgb[i] *= ratio;
        }

        void gamutMapRgb(GamutMapping mode, ColorSpace space, float rgb[3])
        {
            if (mode == GamutMapping::None) {
                return;
            }

            const float lowest = std::min({ rgb[0], rgb[1], rgb[2] });

            if (lowest >= 0.f) {
                return;
            }

            if (mode == GamutMapping::Compress) {
                // The saturation lowered, toward the grey of the same
                // luminance, until the lowest channel is at 0.
                float weights[3];
                colorLuma(space, weights);
                const float luminance = weights[0] * rgb[0] + weights[1] * rgb[1] + weights[2] * rgb[2];

                if (luminance > 0.f) {
                    const float factor = luminance / (luminance - lowest);

                    for (int i = 0; i < 3; i++) rgb[i] = luminance + (rgb[i] - luminance) * factor;
                }
            }

            for (int i = 0; i < 3; i++) rgb[i] = std::max(rgb[i], 0.f);
        }
    }

    bool colorTransformPixel(const ColorTransformSpec& spec, const float in[3], float out[3])
    {
        float matrix[9];

        if (!colorTransformMatrix(spec.from.space, spec.to.space, matrix)) {
            return false;
        }

        float linear[3];
        transferDecode(spec.from.gamma, spec.from.space, in, linear);

        float rgb[3];
        matrixVector(matrix, linear, rgb);

        if (spec.toneMapping) {
            toneMapRgb(spec.toneInputNits, spec.toneOutputNits, rgb);
        }

        gamutMapRgb(spec.gamut, spec.to.space, rgb);

        transferEncode(spec.to.gamma, spec.to.space, rgb, out);
        return true;
    }

    ColorTransformSpec outputTransform(const ColorManagement& management, const ColorSpaceGamma& target)
    {
        ColorTransformSpec spec;
        spec.from = management.timeline;
        spec.to = target;
        spec.toneMapping = management.toneMapping;
        spec.toneInputNits = management.toneInputNits;
        spec.toneOutputNits = management.toneOutputNits;
        spec.gamut = management.gamut;
        return spec;
    }

    bool colorTransform(const ColorManagement& management, ColorSpace from, ColorGamma fromGamma, ColorSpace to, ColorGamma toGamma, const float in[3], float out[3])
    {
        // The not managed mode keeps the picture as it is (OB-COLOR-009).
        if (!management.managed) {
            out[0] = in[0];
            out[1] = in[1];
            out[2] = in[2];
            return true;
        }

        ColorTransformSpec spec;
        spec.from = { from, fromGamma };
        spec.to = { to, toGamma };
        return colorTransformPixel(spec, in, out);
    }

    std::string colorInputModeName(ColorInputMode mode)
    {
        switch (mode) {
        case ColorInputMode::Project: return "project";
        case ColorInputMode::Media: return "media";
        case ColorInputMode::Manual: return "manual";
        }
        return "project";
    }

    ColorInputMode colorInputModeFromName(const std::string& name)
    {
        if (name == "media") return ColorInputMode::Media;
        if (name == "manual") return ColorInputMode::Manual;
        return ColorInputMode::Project;
    }

    std::string gamutMappingName(GamutMapping mode)
    {
        switch (mode) {
        case GamutMapping::None: return "none";
        case GamutMapping::Clip: return "clip";
        case GamutMapping::Compress: return "compress";
        }
        return "none";
    }

    GamutMapping gamutMappingFromName(const std::string& name)
    {
        if (name == "clip") return GamutMapping::Clip;
        if (name == "compress") return GamutMapping::Compress;
        return GamutMapping::None;
    }

    // The names are the ones FFmpeg gives to color_primaries and color_trc.
    ColorSpaceGamma resolveClipInput(const ColorManagement& management, const ClipColorInput& input, const std::string& primaries, const std::string& transfer)
    {
        if (input.mode == ColorInputMode::Manual) {
            return input.manual;
        }

        ColorSpaceGamma result = management.timeline;

        if (input.mode != ColorInputMode::Media) {
            return result;
        }

        if (primaries == "bt709") result.space = ColorSpace::Rec709;
        else if (primaries == "bt2020") result.space = ColorSpace::Rec2020;
        else if (primaries == "smpte432") result.space = ColorSpace::P3D65;

        if (transfer == "bt709" || transfer == "smpte170m" || transfer == "bt2020-10" || transfer == "bt2020-12") result.gamma = ColorGamma::Gamma24;
        else if (transfer == "iec61966-2-1") result.gamma = ColorGamma::Srgb;
        else if (transfer == "gamma22") result.gamma = ColorGamma::Gamma22;
        else if (transfer == "linear") result.gamma = ColorGamma::Linear;
        else if (transfer == "smpte2084") result.gamma = ColorGamma::Pq;
        else if (transfer == "arib-std-b67") result.gamma = ColorGamma::Hlg;

        return result;
    }

    bool colorTransformMatrix(ColorSpace from, ColorSpace to, float out[9])
    {
        if (from == to) {
            for (int i = 0; i < 9; i++) out[i] = (i % 4 == 0) ? 1.f : 0.f;
            return true;
        }

        float fromMatrix[9];
        float toMatrix[9];

        if (!spaceMatrix(from, fromMatrix) || !spaceMatrix(to, toMatrix)) {
            return false;
        }

        float inverse[9];
        if (!matrixInverse(toMatrix, inverse)) {
            return false;
        }

        // Product: the inverse of the destination times the source.
        for (int row = 0; row < 3; row++) {
            for (int col = 0; col < 3; col++) {
                float value = 0.f;
                for (int k = 0; k < 3; k++) value += inverse[row * 3 + k] * fromMatrix[k * 3 + col];
                out[row * 3 + col] = value;
            }
        }

        return true;
    }

    void applyGrade(std::vector<ColorNode>& destination, const std::vector<ColorNode>& source)
{
    destination = source;
}


void appendGrade(std::vector<ColorNode>& destination, const std::vector<ColorNode>& source)
{
    destination.insert(destination.end(), source.begin(), source.end());
}


std::vector<std::string> scanLutFolder(const std::filesystem::path& folder, std::string& error)
{
    error.clear();

    std::vector<std::string> files;

    std::error_code code;

    if (folder.empty()) {
        error = "no folder";
        return files;
    }

    if (!std::filesystem::is_directory(folder, code) || code) {
        error = "the folder does not exist or cannot be read";
        return files;
    }

    // Subfolders too; a folder without permission is passed over instead of
    // stopping the scan.
    std::filesystem::recursive_directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, code);
    const std::filesystem::recursive_directory_iterator end;

    if (code) {
        error = "the folder cannot be read";
        return files;
    }

    while (it != end) {
        const std::filesystem::directory_entry& entry = *it;

        std::error_code entryCode;
        const bool regular = entry.is_regular_file(entryCode);

        if (!entryCode && regular) {
            std::string extension;
            const std::u8string wide = entry.path().extension().u8string();
            extension.assign(wide.begin(), wide.end());
            std::ranges::transform(extension, extension.begin(), [](char c) { return (char)std::tolower((unsigned char)c); });

            if (extension == ".cube") {
                const std::u8string path = entry.path().u8string();
                files.emplace_back(path.begin(), path.end());
            }
        }

        it.increment(code);

        if (code) {
            // A part of the folder went unread: the files found so far stand.
            code.clear();
        }
    }

    std::sort(files.begin(), files.end());
    return files;
}


std::filesystem::path stillsFolder(const std::filesystem::path& projectFile)
{
    std::filesystem::path folder = projectFile;
    folder.replace_extension();
    folder += ".stills";
    return folder;
}


std::string stillFileName(Id id, StillPicture picture)
{
    std::string name = "still-" + std::to_string(id);

    switch (picture) {
        case StillPicture::Plain: name += "-plain"; break;
        case StillPicture::Thumbnail: name += "-small"; break;
        case StillPicture::Graded: break;
    }

    return name + ".png";
}


std::string stillRelativePath(const std::filesystem::path& projectFile, Id id, StillPicture picture)
{
    const std::filesystem::path file = stillsFolder(projectFile) / stillFileName(id, picture);

    // Relative to the project folder: the folder name, then the file.
    const std::u8string path = (file.filename().empty() ? file : file.parent_path().filename() / file.filename()).u8string();
    return std::string(path.begin(), path.end());
}


std::filesystem::path stillFullPath(const std::filesystem::path& projectDir, const std::string& relative)
{
    if (relative.empty()) {
        return {};
    }

    const std::filesystem::path path = std::filesystem::u8path(relative);
    return path.is_absolute() ? path : projectDir / path;
}


void stillThumbnailSize(int width, int height, int& thumbnailWidth, int& thumbnailHeight)
{
    width = std::max(1, width);
    height = std::max(1, height);

    thumbnailHeight = std::min(height, 720);
    thumbnailWidth = std::max(1, (int)std::lround((double)width * thumbnailHeight / height));
}


std::vector<uint8_t> readFileBytes(const std::filesystem::path& path)
{
    std::vector<uint8_t> bytes;

    std::error_code code;
    const std::uintmax_t size = std::filesystem::file_size(path, code);

    if (path.empty() || code) {
        return bytes;
    }

    std::ifstream file(path, std::ios::binary);

    if (!file) {
        return bytes;
    }

    bytes.resize((size_t)size);

    if (size > 0) {
        file.read((char*)bytes.data(), (std::streamsize)size);

        if (!file) {
            bytes.clear();
        }
    }

    return bytes;
}


bool writeFileBytes(const std::filesystem::path& path, const std::vector<uint8_t>& bytes)
{
    if (path.empty()) {
        return false;
    }

    std::error_code code;

    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path(), code);

        if (code) {
            return false;
        }
    }

    std::ofstream file(path, std::ios::binary | std::ios::trunc);

    if (!file) {
        return false;
    }

    if (!bytes.empty()) {
        file.write((const char*)bytes.data(), (std::streamsize)bytes.size());
    }

    return (bool)file;
}

} // namespace core
