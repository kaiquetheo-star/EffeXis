#include <core/Color.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <system_error>


namespace core
{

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
