#pragma once

#include <core/Animation.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>


namespace core
{
    // How the value between the points of a 3D LUT is computed
    // (OB-COLOR-002). The project keeps one of them for its nodes.
    enum class LutInterpolation
    {
        Trilinear,
        Tetrahedral
    };


    // A LUT read from a .cube file: a 3D grid, a 1D curve, or both (the 1D
    // first, as the shaper of a 3D). Entries are RGB triplets.
    //
    // A malformed file leaves the LUT invalid, with why in error: nothing
    // here throws (OB-COLOR-001).
    struct Lut
    {
        // Entries per edge of the 3D grid, and of the 1D curve; 0 for none.
        int size3D = 0;
        int size1D = 0;

        // A 1D and a 3D together: the 1D comes first, on each channel (the
        // shaper of the 3D).
        bool shaper = false;

        // The input the LUT takes, per channel (DOMAIN_MIN / DOMAIN_MAX).
        std::array<float, 3> domainMin = { 0.f, 0.f, 0.f };
        std::array<float, 3> domainMax = { 1.f, 1.f, 1.f };

        std::string title;

        // The entries: the 1D first when there is one, then the 3D. In a 3D
        // grid the red changes fastest, then the green, then the blue, as in
        // the file.
        std::vector<float> entries;

        bool valid() const { return size3D >= 2 || size1D >= 2; }

        // The value of the LUT at rgb. The input is scaled by the domain and
        // limited to it; the 1D shaper (when any) comes before the 3D.
        std::array<float, 3> apply(const std::array<float, 3>& rgb, LutInterpolation interpolation) const;

        // The 1D part of the LUT (its shaper, or its own curve) at rgb.
        std::array<float, 3> apply1D(const std::array<float, 3>& rgb) const;

        // The 3D grid at a point of [0, 1], trilinear or tetrahedral.
        std::array<float, 3> apply3D(const std::array<float, 3>& rgb, LutInterpolation interpolation) const;

        // Reads a .cube file's text. False (and why) when it is malformed or
        // truncated; the LUT is left invalid.
        bool readCube(const std::string& text, std::string& error);

        // Where the LUT's entries and its shaper start, in floats of
        // entries: what the shader of the LUT pass reads.
        int shaperOffset() const { return 0; }
        int lutOffset() const { return shaper ? size1D * 3 : 0; }
    };


    // A .cube file, by path; false (and why) when it cannot be read or is
    // malformed.
    Lut lutFromCubeFile(const std::filesystem::path& path, std::string& error);

    // The entries of an identity 3D LUT of size entries per edge (red
    // changing fastest).
    std::vector<float> identityLut3D(int size);

    // The entries of an identity 1D LUT of size entries.
    std::vector<float> identityLut1D(int size);


    // A node of the grade of a clip (OB-COLOR-011): a LUT, then an
    // adjustment. The adjustment holds the values of the parameters of the
    // "color" effect (core/VideoEffects.h), in its order.
    struct ColorNode
    {
        bool enabled = true;

        // The .cube applied by the node; empty for the adjustment alone.
        std::string lut;

        // An OpenColorIO color space transform (OB-COLOR-009e): from a space of
        // the config to another, both empty for none. inverse swaps them.
        std::string ocioFrom;
        std::string ocioTo;
        bool ocioInverse = false;

        std::vector<AnimatedValue> adjustment;
    };

    // A node with its adjustment at the defaults and no LUT.
    ColorNode makeColorNode();

    // Name of a .cube file for the interface, in UTF-8.
    std::string lutFileName(const std::string& path);
}
