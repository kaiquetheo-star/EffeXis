#pragma once

#include <core/Lut.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>


namespace core
{
    using Id = uint64_t;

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
