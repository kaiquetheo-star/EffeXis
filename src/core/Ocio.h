#pragma once

#include <core/Color.h>
#include <core/Lut.h>

#include <string>
#include <vector>


namespace core
{
    // OpenColorIO (OB-COLOR-009e) and the ACES mode of the project. The
    // transforms are baked in 3D LUTs, which the LUT pass of the compositor
    // applies: a config that cannot be read, or a transform that does not
    // exist, gives an error and no LUT, never an exception.

    // False when the program was built without OpenColorIO: every function
    // below then reports it in its error.
    bool ocioAvailable();

    // The built-in config of an ACES version (OpenColorIO 2.4 has ACES 1.3;
    // empty for 2.0, which needs a config file). "ocio://default" is the
    // default of the library.
    std::string acesConfigName(int acesVersion);

    // The config the project uses: the one of the ACES version in the ACES
    // mode, else the chosen one, else "ocio://default".
    std::string ocioConfigOf(const ColorManagement& management);

    // What a config has: its color spaces, displays with their views, and
    // looks. ok is false (with the error) when it cannot be read.
    struct OcioInfo
    {
        bool ok = false;
        std::string error;
        std::vector<std::string> colorSpaces;
        std::vector<std::string> displays;
        std::vector<std::vector<std::string>> views;    // Per display
        std::vector<std::string> looks;
        std::string defaultDisplay;
        std::string defaultView;
    };

    OcioInfo ocioDescribe(const std::string& config);

    // The names of the built-in configs of the library ("cg-config-v2.2.0_..."),
    // without the "ocio://" prefix.
    std::vector<std::string> ocioBuiltinConfigNames();

    // A pixel from a color space to another. False (and why) on an error.
    bool ocioTransformRgb(const std::string& config, const std::string& from, const std::string& to, const float in[3], float out[3], std::string& error);

    // A transform baked in a 3D LUT of size entries per edge, over the domain
    // [0, 1]. An invalid LUT and the reason on an error.
    Lut ocioBakeColorSpace(const std::string& config, const std::string& from, const std::string& to, int size, std::string& error);

    // The look of the Reference Gamut Compression in a config ("" when it has
    // none).
    std::string acesGamutCompressionLook(const OcioInfo& info);

    // The ACES mode (OB-COLOR-009 ACES): the working space (ACEScct or
    // ACEScc), the entry of a clip (its IDT, an OCIO color space) to it, and
    // from it the output transform (ODT) of the project.
    std::string acesWorkingSpace(const ColorManagement& management);
    Lut acesBakeInput(const ColorManagement& management, const std::string& clipInput, int size, std::string& error);
    Lut acesBakeOutput(const ColorManagement& management, int size, std::string& error);

    // The IDT a clip gets from what its media declares (the FFmpeg names of
    // the primaries and the transfer); the default of the project when it
    // declares nothing known.
    // The IDT of a clip that follows the project: its default, else the
    // Rec.709 display space of the config.
    std::string acesDefaultInput(const ColorManagement& management);

    std::string acesInputFromMedia(const ColorManagement& management, const std::string& primaries, const std::string& transfer);
}
