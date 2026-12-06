#include <core/Ocio.h>

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>

#ifdef QUICKEDIT_OCIO
#include <OpenColorIO/OpenColorIO.h>
namespace OCIO = OCIO_NAMESPACE;
#endif


namespace core
{

    bool ocioAvailable()
    {
#ifdef QUICKEDIT_OCIO
        return true;
#else
        return false;
#endif
    }


    std::string acesConfigName(int acesVersion)
    {
        // OpenColorIO 2.4 has the ACES 1.3 configs built in; ACES 2.0 comes
        // with a config file the user chooses.
        return (acesVersion == 20) ? std::string() : "ocio://cg-config-v2.2.0_aces-v1.3_ocio-v2.4";
    }


    std::string ocioConfigOf(const ColorManagement& management)
    {
        if (management.aces) {
            return (management.acesVersion == 20) ? management.ocioConfig : acesConfigName(management.acesVersion);
        }

        return management.ocioConfig.empty() ? "ocio://default" : management.ocioConfig;
    }


    std::string acesWorkingSpace(const ColorManagement& management)
    {
        return management.acesCc ? "ACEScc" : "ACEScct";
    }


    std::string acesGamutCompressionLook(const OcioInfo& info)
    {
        for (const std::string& look : info.looks) {
            std::string lower = look;
            std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return (char)std::tolower(c); });

            if (lower.find("gamut compression") != std::string::npos) {
                return look;
            }
        }

        return {};
    }


    // The first of the candidates the config has; the first of them when it
    // has none (the error then says which).
    static std::string pickColorSpace(const ColorManagement& management, const std::vector<std::string>& candidates)
    {
        const OcioInfo info = ocioDescribe(ocioConfigOf(management));

        for (const std::string& candidate : candidates) {
            if (std::find(info.colorSpaces.begin(), info.colorSpaces.end(), candidate) != info.colorSpaces.end()) {
                return candidate;
            }
        }

        return candidates.empty() ? std::string() : candidates.front();
    }


    std::string acesDefaultInput(const ColorManagement& management)
    {
        if (!management.acesInput.empty()) {
            return management.acesInput;
        }

        return pickColorSpace(management, { "Rec.1886 Rec.709 - Display", "Rec.709 - Display" });
    }


    std::string acesInputFromMedia(const ColorManagement& management, const std::string& primaries, const std::string& transfer)
    {
        // The names are the ones of the ACES configs of OpenColorIO. A media
        // that declares nothing known, or that the config has no space for,
        // gets the default of the project.
        std::vector<std::string> candidates;

        if (transfer == "smpte2084") {
            candidates = (primaries == "smpte432") ? std::vector<std::string>{ "ST2084-P3-D65 - Display" } : std::vector<std::string>{ "Rec.2100-PQ - Display" };
        }
        else if (transfer == "arib-std-b67") {
            candidates = { "Rec.2100-HLG - Display" };
        }
        else if (transfer == "iec61966-2-1") {
            candidates = { "sRGB Encoded Rec.709 (sRGB)", "sRGB - Texture" };
        }
        else if (transfer == "linear") {
            candidates = { (primaries == "bt2020") ? "Linear Rec.2020" : (primaries == "smpte432") ? "Linear P3-D65" : "Linear Rec.709 (sRGB)" };
        }
        else if ((transfer == "bt709" || transfer == "smpte170m") && primaries == "smpte432") {
            candidates = { "P3-D65 - Display" };
        }

        if (!candidates.empty()) {
            const OcioInfo info = ocioDescribe(ocioConfigOf(management));

            for (const std::string& candidate : candidates) {
                if (std::find(info.colorSpaces.begin(), info.colorSpaces.end(), candidate) != info.colorSpaces.end()) {
                    return candidate;
                }
            }
        }

        return acesDefaultInput(management);
    }


#ifdef QUICKEDIT_OCIO

    namespace
    {
        struct LoadedConfig
        {
            OCIO::ConstConfigRcPtr config;
            std::string error;
        };

        std::mutex configMutex;
        std::map<std::string, std::shared_ptr<LoadedConfig>> configs;

        // A config by name ("ocio://..." or a file), read once: the error
        // stays with it when it cannot be read.
        std::shared_ptr<LoadedConfig> loadConfig(const std::string& name)
        {
            std::scoped_lock lock(configMutex);

            auto found = configs.find(name);

            if (found != configs.end()) {
                return found->second;
            }

            auto loaded = std::make_shared<LoadedConfig>();

            if (name.empty()) {
                loaded->error = "No OpenColorIO config chosen (the ACES 2.0 mode needs the config file of ACES 2.0)";
                configs[name] = loaded;
                return loaded;
            }

            try {
                loaded->config = OCIO::Config::CreateFromFile(name.c_str());
            }
            catch (const std::exception& e) {
                loaded->error = e.what();
            }
            catch (...) {
                loaded->error = "OpenColorIO failed to read the config";
            }

            if (!loaded->config && loaded->error.empty()) {
                loaded->error = "OpenColorIO failed to read the config";
            }

            configs[name] = loaded;
            return loaded;
        }

        // The 3D LUT of a processor, over [0, 1], the red changing fastest.
        Lut bake(const OCIO::ConstProcessorRcPtr& processor, int size, std::string& error)
        {
            Lut lut;

            try {
                OCIO::ConstCPUProcessorRcPtr cpu = processor->getOptimizedCPUProcessor(OCIO::BIT_DEPTH_F32, OCIO::BIT_DEPTH_F32, OCIO::OPTIMIZATION_DEFAULT);

                size = std::clamp(size, 2, 129);
                const size_t count = (size_t)size * size * size;

                std::vector<float> data(count * 3);

                for (int b = 0; b < size; b++) {
                    for (int g = 0; g < size; g++) {
                        for (int r = 0; r < size; r++) {
                            const size_t index = ((size_t)b * size * size + (size_t)g * size + (size_t)r) * 3;
                            data[index + 0] = (float)r / (float)(size - 1);
                            data[index + 1] = (float)g / (float)(size - 1);
                            data[index + 2] = (float)b / (float)(size - 1);
                        }
                    }
                }

                OCIO::PackedImageDesc image(data.data(), (long)count, 1, 3);
                cpu->apply(image);

                lut.size3D = size;
                lut.entries = std::move(data);
            }
            catch (const std::exception& e) {
                error = e.what();
                return Lut();
            }
            catch (...) {
                error = "OpenColorIO failed to build the transform";
                return Lut();
            }

            return lut;
        }

        bool hasColorSpace(const OCIO::ConstConfigRcPtr& config, const std::string& name)
        {
            return !name.empty() && config->getColorSpace(name.c_str()) != nullptr;
        }
    }


    std::vector<std::string> ocioBuiltinConfigNames()
    {
        std::vector<std::string> names;

        try {
            const OCIO::BuiltinConfigRegistry& registry = OCIO::BuiltinConfigRegistry::Get();

            for (size_t i = 0; i < registry.getNumBuiltinConfigs(); i++) {
                names.push_back(registry.getBuiltinConfigName(i));
            }
        }
        catch (const std::exception&) {
        }

        return names;
    }


    OcioInfo ocioDescribe(const std::string& name)
    {
        OcioInfo info;
        const auto loaded = loadConfig(name);

        if (!loaded->config) {
            info.error = loaded->error;
            return info;
        }

        try {
            const OCIO::ConstConfigRcPtr& config = loaded->config;

            for (int i = 0; i < config->getNumColorSpaces(); i++) {
                info.colorSpaces.push_back(config->getColorSpaceNameByIndex(i));
            }

            for (int i = 0; i < config->getNumDisplays(); i++) {
                const std::string display = config->getDisplay(i);
                info.displays.push_back(display);

                std::vector<std::string> views;
                for (int v = 0; v < config->getNumViews(display.c_str()); v++) {
                    views.push_back(config->getView(display.c_str(), v));
                }
                info.views.push_back(std::move(views));
            }

            for (int i = 0; i < config->getNumLooks(); i++) {
                info.looks.push_back(config->getLookNameByIndex(i));
            }

            info.defaultDisplay = config->getDefaultDisplay();
            info.defaultView = config->getDefaultView(info.defaultDisplay.c_str());
            info.ok = true;
        }
        catch (const std::exception& e) {
            info.error = e.what();
        }

        return info;
    }


    bool ocioTransformRgb(const std::string& name, const std::string& from, const std::string& to, const float in[3], float out[3], std::string& error)
    {
        const auto loaded = loadConfig(name);

        if (!loaded->config) {
            error = loaded->error;
            return false;
        }

        try {
            OCIO::ConstProcessorRcPtr processor = loaded->config->getProcessor(from.c_str(), to.c_str());
            OCIO::ConstCPUProcessorRcPtr cpu = processor->getDefaultCPUProcessor();

            float rgb[3] = { in[0], in[1], in[2] };
            cpu->applyRGB(rgb);
            out[0] = rgb[0];
            out[1] = rgb[1];
            out[2] = rgb[2];
            return true;
        }
        catch (const std::exception& e) {
            error = e.what();
            return false;
        }
    }


    Lut ocioBakeColorSpace(const std::string& name, const std::string& from, const std::string& to, int size, std::string& error)
    {
        const auto loaded = loadConfig(name);

        if (!loaded->config) {
            error = loaded->error;
            return Lut();
        }

        try {
            return bake(loaded->config->getProcessor(from.c_str(), to.c_str()), size, error);
        }
        catch (const std::exception& e) {
            error = e.what();
            return Lut();
        }
    }


    Lut acesBakeInput(const ColorManagement& management, const std::string& clipInput, int size, std::string& error)
    {
        const std::string name = ocioConfigOf(management);
        const auto loaded = loadConfig(name);

        if (!loaded->config) {
            error = loaded->error;
            return Lut();
        }

        try {
            const OCIO::ConstConfigRcPtr& config = loaded->config;
            const std::string working = acesWorkingSpace(management);
            const std::string input = clipInput.empty() ? acesDefaultInput(management) : clipInput;

            if (!hasColorSpace(config, input)) {
                error = "The ACES config has no color space \"" + input + "\"";
                return Lut();
            }

            if (!hasColorSpace(config, working)) {
                error = "The ACES config has no color space \"" + working + "\"";
                return Lut();
            }

            // The entry of the clip (IDT) to the working space; the Reference
            // Gamut Compression, when asked, in ACES2065-1 on the way.
            OCIO::GroupTransformRcPtr group = OCIO::GroupTransform::Create();

            std::string look;
            if (management.acesGamutCompression) {
                look = acesGamutCompressionLook(ocioDescribe(name));
            }

            if (!look.empty() && hasColorSpace(config, "ACES2065-1")) {
                OCIO::ColorSpaceTransformRcPtr toAces = OCIO::ColorSpaceTransform::Create();
                toAces->setSrc(input.c_str());
                toAces->setDst("ACES2065-1");
                group->appendTransform(toAces);

                OCIO::LookTransformRcPtr compression = OCIO::LookTransform::Create();
                compression->setSrc("ACES2065-1");
                compression->setDst("ACES2065-1");
                compression->setLooks(look.c_str());
                group->appendTransform(compression);

                OCIO::ColorSpaceTransformRcPtr toWorking = OCIO::ColorSpaceTransform::Create();
                toWorking->setSrc("ACES2065-1");
                toWorking->setDst(working.c_str());
                group->appendTransform(toWorking);
            }
            else {
                OCIO::ColorSpaceTransformRcPtr direct = OCIO::ColorSpaceTransform::Create();
                direct->setSrc(input.c_str());
                direct->setDst(working.c_str());
                group->appendTransform(direct);
            }

            return bake(config->getProcessor(group), size, error);
        }
        catch (const std::exception& e) {
            error = e.what();
            return Lut();
        }
    }


    Lut acesBakeOutput(const ColorManagement& management, int size, std::string& error)
    {
        const std::string name = ocioConfigOf(management);
        const auto loaded = loadConfig(name);

        if (!loaded->config) {
            error = loaded->error;
            return Lut();
        }

        try {
            const OCIO::ConstConfigRcPtr& config = loaded->config;
            const std::string working = acesWorkingSpace(management);

            std::string display = management.acesDisplay;
            std::string view = management.acesView;

            if (display.empty()) display = config->getDefaultDisplay();
            if (view.empty()) view = config->getDefaultView(display.c_str());

            OCIO::DisplayViewTransformRcPtr transform = OCIO::DisplayViewTransform::Create();
            transform->setSrc(working.c_str());
            transform->setDisplay(display.c_str());
            transform->setView(view.c_str());

            return bake(config->getProcessor(transform), size, error);
        }
        catch (const std::exception& e) {
            error = e.what();
            return Lut();
        }
    }

#else

    namespace
    {
        const char* const WithoutOcio = "This build of EffeXis has no OpenColorIO";
    }

    std::vector<std::string> ocioBuiltinConfigNames()
    {
        return {};
    }

    OcioInfo ocioDescribe(const std::string&)
    {
        OcioInfo info;
        info.error = WithoutOcio;
        return info;
    }

    bool ocioTransformRgb(const std::string&, const std::string&, const std::string&, const float[3], float[3], std::string& error)
    {
        error = WithoutOcio;
        return false;
    }

    Lut ocioBakeColorSpace(const std::string&, const std::string&, const std::string&, int, std::string& error)
    {
        error = WithoutOcio;
        return Lut();
    }

    Lut acesBakeInput(const ColorManagement&, const std::string&, int, std::string& error)
    {
        error = WithoutOcio;
        return Lut();
    }

    Lut acesBakeOutput(const ColorManagement&, int, std::string& error)
    {
        error = WithoutOcio;
        return Lut();
    }

#endif

}
