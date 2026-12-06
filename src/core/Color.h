#pragma once

#include <core/Lut.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>


namespace core
{
    using Id = uint64_t;

    // OB-COLOR-009 (phase 1): the color spaces and the transfer functions of
    // the project. The spaces are the public primaries (Rec.709, Rec.2020,
    // P3-D65, sRGB and linear); the gammas are the public transfer functions
    // (ITU-R BT.1886 for the gamma curves, IEC 61966-2-1 for sRGB).
    //
    // ColorSpace::Linear has the primaries of Rec.709 (scene linear, as the
    // "linear sRGB" of most tools). Phase 2 adds the HDR transfer functions:
    // PQ (SMPTE ST 2084, ITU-R BT.2100) and HLG (ITU-R BT.2100).
    enum class ColorSpace : int { Linear, Srgb, Rec709, Rec2020, P3D65 };
    enum class ColorGamma : int { Linear, Gamma22, Gamma24, Gamma26, Srgb, Pq, Hlg };

    // The luminance of the diffuse white of the HDR (ITU-R BT.2408). In the
    // working values of the chain, 1.0 is this white: the white of an SDR
    // picture, and 203 nits in PQ and HLG.
    constexpr float DiffuseWhiteNits = 203.f;

    // The nominal peak of an HLG display (ITU-R BT.2100): the system gamma
    // is 1.2 for it.
    constexpr float HlgPeakNits = 1000.f;

    // What is done to the colors outside the gamut of the output.
    enum class GamutMapping : int { None, Clip, Compress };

    // A color space with its transfer function: a destination of the chain
    // (the timeline, the output or the display).
    struct ColorSpaceGamma
    {
        ColorSpace space = ColorSpace::Rec709;
        ColorGamma gamma = ColorGamma::Gamma24;
    };

    // The color management of the project (OB-COLOR-009): managed or not,
    // and the space and gamma of the timeline, of the output and of the
    // display.
    struct ColorManagement
    {
        bool managed = false;

        // The ACES mode (OB-COLOR-009): the project is managed through an
        // ACES config of OpenColorIO. The working space is ACEScct (or
        // ACEScc), each clip enters by its IDT and the picture leaves by the
        // ODT of the project. The spaces and gammas below are not used then.
        bool aces = false;
        int acesVersion = 13;               // 13 (ACES 1.3) or 20 (ACES 2.0)
        bool acesCc = false;                // ACEScc instead of ACEScct
        std::string acesInput;              // IDT of the clips that follow the project ("" for the default)
        std::string acesDisplay;            // ODT: display and view ("" for the defaults of the config)
        std::string acesView;
        bool acesGamutCompression = false;  // The Reference Gamut Compression, before the grade

        // The OpenColorIO config of the OCIO nodes: a file, or a built-in one
        // ("" for ocio://default). The ACES mode uses the config of its version.
        std::string ocioConfig;

        ColorSpaceGamma timeline;
        ColorSpaceGamma output;
        ColorSpaceGamma display;

        // The tone mapping of the output (OB-COLOR-009d): the peak of the
        // picture (nits) brought to the peak of the output. Off by default.
        bool toneMapping = false;
        float toneInputNits = 1000.f;
        float toneOutputNits = DiffuseWhiteNits;

        GamutMapping gamut = GamutMapping::None;

        // A render with its own output (OB-COLOR-009f): the project keeps its
        // output; the render uses this one.
        bool renderOverride = false;
        ColorSpaceGamma renderOutput;

        // The output of the render, or the one of the project.
        const ColorSpaceGamma& renderTarget() const { return renderOverride ? renderOutput : output; }
    };

    // How the entry of a clip is read (OB-COLOR-009c).
    enum class ColorInputMode : int { Project, Media, Manual };

    struct ClipColorInput
    {
        ColorInputMode mode = ColorInputMode::Project;
        ColorSpaceGamma manual;

        // The ACES mode: the IDT (an OCIO color space) of a manual entry.
        std::string acesSpace;
    };

    // The entry of a clip in the chain: the timeline space of the project, the
    // primaries and the transfer the media declares (a part it does not
    // declare, or this program does not know, follows the project), or the
    // choice of the user.
    ColorSpaceGamma resolveClipInput(const ColorManagement& management, const ClipColorInput& input, const std::string& primaries, const std::string& transfer);

    // One step of the chain, from a space and gamma to another, with the
    // tone and gamut mapping of the output.
    struct ColorTransformSpec
    {
        ColorSpaceGamma from;
        ColorSpaceGamma to;
        bool toneMapping = false;
        float toneInputNits = 1000.f;
        float toneOutputNits = DiffuseWhiteNits;
        GamutMapping gamut = GamutMapping::None;
    };

    // The step of the output: from the timeline to a target, with the tone
    // and gamut mapping of the project.
    ColorTransformSpec outputTransform(const ColorManagement& management, const ColorSpaceGamma& target);

    // Luminance weights of the primaries of a space (they add to 1).
    void colorLuma(ColorSpace space, float out[3]);

    // A value of a transfer function to the working linear (1.0 is the diffuse
    // white), and back. HLG is the display light of the BT.2100 system.
    void transferDecode(ColorGamma gamma, ColorSpace space, const float in[3], float out[3]);
    void transferEncode(ColorGamma gamma, ColorSpace space, const float in[3], float out[3]);

    // The ITU-R BT.2390 tone mapping of a luminance in nits.
    float toneMapNits(float nits, float inputNits, float outputNits);

    // One pixel through a step of the chain; false for an unknown space.
    bool colorTransformPixel(const ColorTransformSpec& spec, const float in[3], float out[3]);

    // The names of the modes, for the project files.
    std::string colorInputModeName(ColorInputMode mode);
    ColorInputMode colorInputModeFromName(const std::string& name);
    std::string gamutMappingName(GamutMapping mode);
    GamutMapping gamutMappingFromName(const std::string& name);

    // The names of the spaces and of the gammas, for the project files and
    // the interface.
    std::string colorSpaceName(ColorSpace space);
    std::string colorGammaName(ColorGamma gamma);
    ColorSpace colorSpaceFromName(const std::string& name);
    ColorGamma colorGammaFromName(const std::string& name);
    float colorGammaValue(ColorGamma gamma);

    // The transform from a space and gamma to another, for a picture in
    // linear: false when a space is unknown. With the management of the
    // project, it is the identity for the not managed mode (OB-COLOR-009).
    bool colorTransform(const ColorManagement& management, ColorSpace from, ColorGamma fromGamma, ColorSpace to, ColorGamma toGamma, const float in[3], float out[3]);

    // The matrix from the source color space to the destination one, linear
    // to linear: the identity when they are the same space (or one of them is
    // linear).
    bool colorTransformMatrix(ColorSpace from, ColorSpace to, float out[9]);

    // One grade replaced by another (OB-COLOR-006): the nodes of the source
    // take the place of the ones of the destination.
    void applyGrade(std::vector<ColorNode>& destination, const std::vector<ColorNode>& source);

    // One grade added after another: the nodes of the source go at the end of
    // the chain of the destination, in their order.
    void appendGrade(std::vector<ColorNode>& destination, const std::vector<ColorNode>& source);

    // The .cube files of a folder and of its subfolders, in path order, the
    // extension in any case; other files are left out (OB-COLOR-004). A
    // folder that does not exist or cannot be read gives an error and no
    // files: never an exception.
    std::vector<std::string> scanLutFolder(const std::filesystem::path& folder, std::string& error);

    // The pictures of a still, next to the project file.
    enum class StillPicture { Graded, Plain, Thumbnail };

    // The folder of the stills of a project file: "<name>.stills" next to it.
    std::filesystem::path stillsFolder(const std::filesystem::path& projectFile);

    // The name of one of the pictures of a still: "still-12.png",
    // "still-12-plain.png", "still-12-small.png".
    std::string stillFileName(Id id, StillPicture picture);

    // A still's picture as the project keeps it: relative to the project
    // folder.
    std::string stillRelativePath(const std::filesystem::path& projectFile, Id id, StillPicture picture);

    // The full path of a picture the project keeps: written from its folder
    // when relative; as it is when absolute (a still before the project was
    // saved). Empty for an empty name.
    std::filesystem::path stillFullPath(const std::filesystem::path& projectDir, const std::string& relative);

    // The size of the small picture of a still shown in the gallery: the
    // frame's shape, its height down to 720 when the frame is taller than
    // that (OB-COLOR-007).
    void stillThumbnailSize(int width, int height, int& thumbnailWidth, int& thumbnailHeight);

    // A still of the gallery (OB-COLOR-007): the frame at the playhead, its
    // pictures and its grade. The pictures stay in files next to the project;
    // the project keeps their paths and the size of the frame.
    struct Still
    {
        Id id = 0;
        std::string name;

        // The grade of the frame: applied from here, to a clip.
        std::vector<ColorNode> colorNodes;

        // The size of the frame, and its pictures (relative to the project
        // folder): with the grade, without it, and the small one.
        int width = 0;
        int height = 0;
        std::string picture;
        std::string plain;
        std::string thumbnail;
        int thumbnailWidth = 0;
        int thumbnailHeight = 0;
    };

    // The bytes of a file: empty when it is missing or cannot be read; never
    // an exception.
    std::vector<uint8_t> readFileBytes(const std::filesystem::path& path);

    // The bytes written to a file, its folder made first when needed. False
    // when it cannot be written; never an exception for a missing file.
    bool writeFileBytes(const std::filesystem::path& path, const std::vector<uint8_t>& bytes);
}
