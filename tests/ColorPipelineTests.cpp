// Tests of the color pipeline on the GPU (OB-COLOR-009): a test picture made
// here goes off screen through the Compositor (entry, timeline, nodes with a
// LUT, output) and is compared with a reference computed on the CPU. Also the
// round trip of a project file and a missing OpenColorIO config.
//
// Run: ctest, or bin/QuickEditColorTests.exe. Without a Vulkan device the GPU
// cases are skipped with a warning (the others still run).
//
//   QuickEditColorTests --export-project <video> <project.qep>
// writes the project of the export test (tools/test-color.ps1).

#include <render/Compositor.h>
#include <render/FontLibrary.h>

#include <core/Color.h>
#include <core/Lut.h>
#include <core/Ocio.h>
#include <core/Project.h>
#include <media/MediaFile.h>
#include <media/MediaManager.h>
#include <vkutils/Buffer.h>
#include <vkutils/Device.h>
#include <vkutils/Image.h>
#include <vkutils/Instance.h>
#include <vkutils/PipelineCache.h>

#include <OpenColorIO/OpenColorIO.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace OCIO = OCIO_NAMESPACE;
using namespace core;


namespace
{

int failures = 0;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #condition); \
            failures++; \
        } \
    } while (false)

constexpr uint32_t Width = 256;
constexpr uint32_t Height = 128;

using Pixel = std::array<float, 3>;


// The test picture: eight color bars (75% on top, 100% under them), then
// ramps of grey, red, green and blue.
std::vector<uint8_t> testPicture()
{
    static const int bars[8][3] = { { 1, 1, 1 }, { 1, 1, 0 }, { 0, 1, 1 }, { 0, 1, 0 }, { 1, 0, 1 }, { 1, 0, 0 }, { 0, 0, 1 }, { 0, 0, 0 } };

    std::vector<uint8_t> pixels((size_t)Width * Height * 4, 255);

    for (uint32_t y = 0; y < Height; y++) {
        for (uint32_t x = 0; x < Width; x++) {
            uint8_t* p = &pixels[((size_t)y * Width + x) * 4];

            if (y < 64) {
                const int* bar = bars[x * 8 / Width];
                const int level = (y < 32) ? 191 : 255;
                for (int c = 0; c < 3; c++) p[c] = (uint8_t)(bar[c] * level);
            }
            else {
                const int ramp = (int)(y - 64) / 16;
                for (int c = 0; c < 3; c++) p[c] = (uint8_t)((ramp == 0 || ramp - 1 == c) ? x : 0);
            }
        }
    }

    return pixels;
}


// A LUT with a visible but smooth change: a lift of the shadows, a warmer
// red and a little cross talk between the channels.
std::filesystem::path writeTestLut(const std::filesystem::path& folder)
{
    const std::filesystem::path path = folder / "test-look.cube";
    std::ofstream file(path);
    const int size = 33;

    file << "LUT_3D_SIZE " << size << "\n";

    for (int b = 0; b < size; b++) {
        for (int g = 0; g < size; g++) {
            for (int r = 0; r < size; r++) {
                const float x = (float)r / (size - 1);
                const float y = (float)g / (size - 1);
                const float z = (float)b / (size - 1);
                file << std::pow(x, 0.9f) * 0.95f + 0.05f * y << " " << y * 0.96f + 0.02f << " " << std::pow(z, 1.1f) * 0.9f + 0.05f * x << "\n";
            }
        }
    }

    return path;
}


// The Vulkan device of the tests, without a window.
struct Gpu
{
    std::unique_ptr<GPU::Instance> instance;
    std::unique_ptr<GPU::Device> device;
    std::unique_ptr<GPU::PipelineCache> pipelineCache;
    std::unique_ptr<FontLibrary> fonts;
    VkCommandPool pool = VK_NULL_HANDLE;
    std::string name;
    std::string error;

    bool create(const std::filesystem::path& folder)
    {
        try {
            instance = std::make_unique<GPU::Instance>();

            const std::vector<VkQueueFlags> queues = { VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT };
            const std::vector<const char*> extensions = { VK_KHR_16BIT_STORAGE_EXTENSION_NAME };
            const VkPhysicalDevice physical = instance->findDevice(queues, extensions);

            if (physical == VK_NULL_HANDLE) {
                error = "no suitable Vulkan device";
                return false;
            }

            VkPhysicalDeviceProperties properties;
            vkGetPhysicalDeviceProperties(physical, &properties);
            name = properties.deviceName;

            // Every feature the device has.
            static VkPhysicalDeviceVulkan13Features features13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
            static VkPhysicalDeviceVulkan12Features features12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &features13 };
            static VkPhysicalDeviceVulkan11Features features11 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &features12 };
            static VkPhysicalDeviceFeatures2 features = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &features11 };
            vkGetPhysicalDeviceFeatures2(physical, &features);
            features.features.robustBufferAccess = VK_FALSE;

            device = std::make_unique<GPU::Device>(instance->instance(), physical, queues, extensions, &features);
            pipelineCache = std::make_unique<GPU::PipelineCache>(*device, folder / "pipeline-cache.bin");

            std::ifstream font("C:/Windows/Fonts/arial.ttf", std::ios::binary);
            std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(font)), std::istreambuf_iterator<char>());
            fonts = std::make_unique<FontLibrary>(bytes, false);

            VkCommandPoolCreateInfo poolInfo = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
            poolInfo.queueFamilyIndex = device->queueFamilyIdx(0);

            if (vkCreateCommandPool(device->device(), &poolInfo, nullptr, &pool) != VK_SUCCESS) {
                error = "no command pool";
                return false;
            }
        }
        catch (const std::exception& e) {
            error = e.what();
            return false;
        }

        return true;
    }

    ~Gpu()
    {
        if (pool) vkDestroyCommandPool(device->device(), pool, nullptr);
        fonts.reset();
        pipelineCache.reset();
        device.reset();
        instance.reset();
    }

    void submit(const std::function<void(VkCommandBuffer)>& record)
    {
        VkCommandBufferAllocateInfo allocate = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        allocate.commandPool = pool;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;

        VkCommandBuffer commandBuffer;
        vkAllocateCommandBuffers(device->device(), &allocate, &commandBuffer);

        VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        vkBeginCommandBuffer(commandBuffer, &begin);
        record(commandBuffer);
        vkEndCommandBuffer(commandBuffer);

        VkSubmitInfo info = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        info.commandBufferCount = 1;
        info.pCommandBuffers = &commandBuffer;
        vkQueueSubmit(device->queue(0), 1, &info, VK_NULL_HANDLE);
        vkQueueWaitIdle(device->queue(0));
        vkFreeCommandBuffers(device->device(), pool, 1, &commandBuffer);
    }
};


// The picture of a project with one clip, through the compositor of a render.
std::vector<uint8_t> render(Gpu& gpu, Project& project, Id clipId)
{
    const std::vector<uint8_t> pixels = testPicture();
    const GPU::Device& device = *gpu.device;

    GPU::Buffer upload("Test picture", device, pixels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    upload.bind();
    std::memcpy(upload.mappedMemory(), pixels.data(), pixels.size());

    GPU::Buffer readback("Test result", device, pixels.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    readback.bind();

    GPU::Image source("Test source", device, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_FORMAT_R8G8B8A8_UNORM, Width, Height);

    Compositor compositor(device, *gpu.pipelineCache, *gpu.fonts, false);
    compositor.setLutInterpolation(project.lutInterpolation());
    compositor.setColorManagement(project.colorManagement());
    compositor.setClipInput([&](const Clip& clip) { return project.clipColorInput(clip); });
    compositor.setClipAcesInput([&](const Clip& clip) { return project.clipAcesInput(clip); });

    gpu.submit([&](VkCommandBuffer commandBuffer) {
        compositor.beginFrame();

        VkBufferImageCopy region = {};
        region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        region.imageExtent = { Width, Height, 1 };

        source.cmdBarrierTransition(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdCopyBufferToImage(commandBuffer, upload.buffer(), source.image(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        source.cmdBarrierTransition(commandBuffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

        Compositor::Layer layer = { project.findClip(clipId), 0, &source, Width, Height };
        compositor.cmdComposite(commandBuffer, Width, Height, { layer }, Width, Height);

        GPU::Image& output = *compositor.output();
        output.cmdBarrierTransition(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        vkCmdCopyImageToBuffer(commandBuffer, output.image(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer(), 1, &region);

        VkMemoryBarrier barrier = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
    });

    return std::vector<uint8_t>(readback.mappedMemory(), readback.mappedMemory() + pixels.size());
}


Pixel clamp01(Pixel p)
{
    for (float& v : p) v = std::clamp(v, 0.f, 1.f);
    return p;
}


// Renders the project and compares every pixel with the reference of the
// input pixel.
void compare(Gpu& gpu, const char* name, Project& project, Id clipId, int tolerance, const std::function<Pixel(const Pixel&)>& reference)
{
    const std::vector<uint8_t> input = testPicture();
    const std::vector<uint8_t> result = render(gpu, project, clipId);

    int largest = 0;
    double sum = 0.0;
    size_t over = 0;
    size_t failed = 0;
    size_t changed = 0;
    size_t worst = 0;

    for (size_t i = 0; i < (size_t)Width * Height; i++) {
        const Pixel in = { input[i * 4] / 255.f, input[i * 4 + 1] / 255.f, input[i * 4 + 2] / 255.f };
        const Pixel expected = clamp01(reference(in));
        int pixelError = 0;
        bool outside = false;

        for (int c = 0; c < 3; c++) {
            const int value = (int)std::lround(expected[c] * 255.f);
            const int error = std::abs(value - (int)result[i * 4 + c]);

            // Near black (both under 4/255) one code more is allowed: there
            // a gamma 2.4 output turns the rounding of the 16 bit float
            // stages (about 1e-5 of linear light) into 3 codes.
            const bool nearBlack = tolerance > 0 && value <= 4 && result[i * 4 + c] <= 4;
            outside = outside || error > (nearBlack ? tolerance + 1 : tolerance);

            pixelError = std::max(pixelError, error);
            sum += error;
            if (result[i * 4 + c] != input[i * 4 + c]) changed++;
        }

        if (pixelError > largest) {
            largest = pixelError;
        }

        if (pixelError > tolerance) over++;

        if (outside) {
            if (!failed) worst = i;
            failed++;
        }
    }

    std::printf("[GPU x CPU] %-36s max %d/255, mean %.3f/255, pixels over %d/255: %zu of %u, out of tolerance: %zu (channels changed by the chain: %zu)\n",
        name, largest, sum / (Width * Height * 3.0), tolerance, over, Width * Height, failed, changed);

    if (failed) {
        const Pixel expected = clamp01(reference({ input[worst * 4] / 255.f, input[worst * 4 + 1] / 255.f, input[worst * 4 + 2] / 255.f }));
        std::printf("    worst pixel (%zu, %zu): input %d %d %d, GPU %d %d %d, CPU %.2f %.2f %.2f\n", worst % Width, worst / Width,
            input[worst * 4], input[worst * 4 + 1], input[worst * 4 + 2], result[worst * 4], result[worst * 4 + 1], result[worst * 4 + 2],
            expected[0] * 255.f, expected[1] * 255.f, expected[2] * 255.f);
        failures++;
    }
}


// A project with one clip of the size of the test picture.
Id makeProject(Project& project)
{
    const Id media = project.importMedia("C:/media/test.mp4");
    return project.addClip(media, project.sequence().videoTracks[0].id, 0);
}


void testGpu(Gpu& gpu, const std::filesystem::path& folder)
{
    const std::filesystem::path lutPath = writeTestLut(folder);

    std::string error;
    const Lut lut = lutFromCubeFile(lutPath, error);
    CHECK(lut.valid());

    const auto addLutNode = [&](Project& project, Id clipId) {
        ColorNode node = makeColorNode();
        const std::u8string text = lutPath.u8string();
        node.lut.assign(text.begin(), text.end());
        project.findClip(clipId)->colorNodes.push_back(node);
    };

    const auto applyLut = [&](const Pixel& p) {
        return lut.apply(clamp01(p), LutInterpolation::Tetrahedral);
    };

    // Not managed, no node: the output is the input, exactly.
    {
        Project project;
        const Id clip = makeProject(project);
        compare(gpu, "not managed", project, clip, 0, [](const Pixel& p) { return p; });
    }

    // Managed: Rec.709 (2.4) timeline, a LUT node, sRGB output.
    {
        Project project;
        const Id clip = makeProject(project);
        addLutNode(project, clip);

        ColorManagement management;
        management.managed = true;
        management.output = { ColorSpace::Srgb, ColorGamma::Srgb };
        project.setColorManagement(management);

        compare(gpu, "managed Rec.709 -> sRGB", project, clip, 2, [&](const Pixel& p) {
            const Pixel graded = clamp01(applyLut(p));
            Pixel out;
            colorTransformPixel(outputTransform(management, management.output), graded.data(), out.data());
            return out;
        });
    }

    // Managed HDR: the clip enters as Rec.709, the timeline is Rec.2020 PQ,
    // the output Rec.709 with tone mapping and gamut compression.
    {
        Project project;
        const Id clip = makeProject(project);
        addLutNode(project, clip);
        project.findClip(clip)->colorInput.mode = ColorInputMode::Manual;
        project.findClip(clip)->colorInput.manual = { ColorSpace::Rec709, ColorGamma::Gamma24 };

        ColorManagement management;
        management.managed = true;
        management.timeline = { ColorSpace::Rec2020, ColorGamma::Pq };
        management.output = { ColorSpace::Rec709, ColorGamma::Gamma24 };
        management.toneMapping = true;
        management.toneInputNits = 1000.f;
        management.toneOutputNits = 203.f;
        management.gamut = GamutMapping::Compress;
        project.setColorManagement(management);

        compare(gpu, "Rec.2020 PQ with tone mapping", project, clip, 2, [&](const Pixel& p) {
            ColorTransformSpec entry;
            entry.from = { ColorSpace::Rec709, ColorGamma::Gamma24 };
            entry.to = management.timeline;
            Pixel timeline;
            colorTransformPixel(entry, p.data(), timeline.data());
            const Pixel graded = clamp01(applyLut(timeline));
            Pixel out;
            colorTransformPixel(outputTransform(management, management.output), graded.data(), out.data());
            return out;
        });
    }

    // ACES: the IDT, a LUT node in ACEScct, the ODT. The reference runs the
    // processors of OpenColorIO directly, without the baked LUTs.
    {
        Project project;
        const Id clip = makeProject(project);
        addLutNode(project, clip);

        ColorManagement management;
        management.managed = true;
        management.aces = true;
        project.setColorManagement(management);

        const std::string configName = ocioConfigOf(management);
        OCIO::ConstConfigRcPtr config = OCIO::Config::CreateFromFile(configName.c_str());
        OCIO::ConstCPUProcessorRcPtr idt = config->getProcessor(acesDefaultInput(management).c_str(), "ACEScct")->getDefaultCPUProcessor();

        OCIO::DisplayViewTransformRcPtr view = OCIO::DisplayViewTransform::Create();
        view->setSrc("ACEScct");
        view->setDisplay(config->getDefaultDisplay());
        view->setView(config->getDefaultView(config->getDefaultDisplay()));
        OCIO::ConstCPUProcessorRcPtr odt = config->getProcessor(view)->getDefaultCPUProcessor();

        compare(gpu, "ACEScct with IDT and ODT", project, clip, 2, [&](const Pixel& p) {
            Pixel cct = p;
            idt->applyRGB(cct.data());
            Pixel graded = clamp01(applyLut(cct));
            odt->applyRGB(graded.data());
            return graded;
        });
    }

    // A node of OpenColorIO with ocio://default.
    {
        Project project;
        const Id clip = makeProject(project);

        const char* from = "Gamma 2.2 Encoded Rec.709";
        const char* to = "sRGB Encoded Rec.709 (sRGB)";

        ColorNode node = makeColorNode();
        node.ocioFrom = from;
        node.ocioTo = to;
        project.findClip(clip)->colorNodes.push_back(node);

        OCIO::ConstConfigRcPtr config = OCIO::Config::CreateFromFile("ocio://default");
        OCIO::ConstCPUProcessorRcPtr processor = config->getProcessor(from, to)->getDefaultCPUProcessor();

        compare(gpu, "OCIO node (ocio://default)", project, clip, 2, [&](const Pixel& p) {
            Pixel out = p;
            processor->applyRGB(out.data());
            return out;
        });
    }
}


// A project file written, read again: the color settings come back.
void testProjectFile(const std::filesystem::path& folder)
{
    const int before = failures;
    const std::filesystem::path path = folder / "color.qep";

    Project project;
    const Id clipId = makeProject(project);
    Clip* clip = project.findClip(clipId);
    clip->colorInput.mode = ColorInputMode::Manual;
    clip->colorInput.manual = { ColorSpace::P3D65, ColorGamma::Hlg };
    clip->colorInput.acesSpace = "ACEScg";

    ColorNode node = makeColorNode();
    node.ocioFrom = "ACEScg";
    node.ocioTo = "ACEScct";
    node.ocioInverse = true;
    clip->colorNodes.push_back(node);

    ColorManagement management;
    management.managed = true;
    management.aces = true;
    management.acesCc = true;
    management.acesInput = "ACEScg";
    management.acesDisplay = "sRGB - Display";
    management.acesView = "ACES 1.0 - SDR Video";
    management.acesGamutCompression = true;
    management.timeline = { ColorSpace::Rec2020, ColorGamma::Pq };
    management.toneMapping = true;
    management.gamut = GamutMapping::Clip;
    management.renderOverride = true;
    management.renderOutput = { ColorSpace::Rec2020, ColorGamma::Hlg };
    project.setColorManagement(management);

    project.save(path);

    Project loaded;
    loaded.load(path);
    const ColorManagement restored = loaded.colorManagement();

    CHECK(restored.managed && restored.aces && restored.acesCc);
    CHECK(restored.acesInput == management.acesInput);
    CHECK(restored.acesDisplay == management.acesDisplay && restored.acesView == management.acesView);
    CHECK(restored.acesGamutCompression);
    CHECK(restored.timeline.space == ColorSpace::Rec2020 && restored.timeline.gamma == ColorGamma::Pq);
    CHECK(restored.toneMapping && restored.gamut == GamutMapping::Clip);
    CHECK(restored.renderOverride);
    CHECK(restored.renderOutput.space == ColorSpace::Rec2020 && restored.renderOutput.gamma == ColorGamma::Hlg);

    const Clip* restoredClip = loaded.findClip(clipId);
    CHECK(restoredClip != nullptr);

    if (restoredClip) {
        CHECK(restoredClip->colorInput.mode == ColorInputMode::Manual);
        CHECK(restoredClip->colorInput.manual.space == ColorSpace::P3D65 && restoredClip->colorInput.manual.gamma == ColorGamma::Hlg);
        CHECK(restoredClip->colorInput.acesSpace == "ACEScg");
        CHECK(restoredClip->colorNodes.size() == 1);

        if (restoredClip->colorNodes.size() == 1) {
            CHECK(restoredClip->colorNodes[0].ocioFrom == "ACEScg" && restoredClip->colorNodes[0].ocioTo == "ACEScct");
            CHECK(restoredClip->colorNodes[0].ocioInverse);
        }
    }

    std::printf("[project] color settings after save and load: %s\n", failures == before ? "equal" : "DIFFERENT");
}


// An .ocio config that does not exist: an error, never an exception.
void testMissingConfig()
{
    const int before = failures;
    const std::string missing = "C:/EffeXisTests/does-not-exist/config.ocio";

    try {
        const OcioInfo info = ocioDescribe(missing);
        CHECK(!info.ok && !info.error.empty());

        std::string error;
        CHECK(!ocioBakeColorSpace(missing, "a", "b", 17, error).valid());
        CHECK(!error.empty());

        ColorManagement management;
        management.managed = true;
        management.aces = true;
        management.acesVersion = 20;
        management.ocioConfig = missing;

        std::string inputError;
        std::string outputError;
        CHECK(!acesBakeInput(management, "", 17, inputError).valid() && !inputError.empty());
        CHECK(!acesBakeOutput(management, 17, outputError).valid() && !outputError.empty());

        std::printf("[error] missing .ocio config: no exception, message \"%s\"\n", info.error.c_str());
    }
    catch (const std::exception& e) {
        std::printf("[error] missing .ocio config threw: %s\n", e.what());
        failures++;
    }

    if (failures != before) std::printf("[error] missing .ocio config: FAILED\n");
}


// The project of the export test: a clip of the video, managed, with an
// output of its own for the render (Rec.2020 PQ).
int writeExportProject(const std::filesystem::path& video, const std::filesystem::path& file)
{
    try {
        Project project;
        const Id media = project.importMedia(video);
        media::MediaManager::applyProbe(*project.findMedia(media), media::probe(video));

        if (project.addClip(media, project.sequence().videoTracks[0].id, 0) == InvalidId) {
            std::printf("Could not add the clip\n");
            return 1;
        }

        Sequence& sequence = project.sequence();
        sequence.width = project.findMedia(media)->width;
        sequence.height = project.findMedia(media)->height;

        ColorManagement management;
        management.managed = true;
        management.renderOverride = true;
        management.renderOutput = { ColorSpace::Rec2020, ColorGamma::Pq };
        project.setColorManagement(management);

        project.save(file);
    }
    catch (const std::exception& e) {
        std::printf("%s\n", e.what());
        return 1;
    }

    return 0;
}

} // namespace


int main(int argc, char* argv[])
{
    if (argc == 4 && std::string(argv[1]) == "--export-project") {
        return writeExportProject(argv[2], argv[3]);
    }

    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "EffeXisColorTests";
    std::filesystem::create_directories(folder);

    testProjectFile(folder);
    testMissingConfig();

    bool skipped = false;

    {
        Gpu gpu;

        if (!gpu.create(folder)) {
            std::printf("WARNING: GPU tests SKIPPED, no usable Vulkan device (%s)\n", gpu.error.c_str());
            skipped = true;
        }
        else {
            std::printf("GPU: %s\n", gpu.name.c_str());

            try {
                testGpu(gpu, folder);
            }
            catch (const std::exception& e) {
                std::printf("GPU tests: %s\n", e.what());
                failures++;
            }
        }
    }

    if (failures) {
        std::printf("%d color pipeline checks failed\n", failures);
        return 1;
    }

    std::printf(skipped ? "Color tests passed, GPU cases skipped\n" : "All color pipeline tests passed\n");
    return 0;
}
