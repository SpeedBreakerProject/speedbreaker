// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
//
// gpu/resolve_case.h: the pipelines made for one kind of resolve each. The
// general shader with the kind's values written into its text must store what
// it stores without: guest memory, the cached texture, and for scaled sources
// the pool and the cached scaled texture, word for word, on this machine's
// Vulkan device; in rows (SB_ROWS) and coalesced (COALESCED) too. Before that,
// on the CPU: WithCase leaves no use of a constant it replaces. With no Vulkan
// device only the CPU's part runs, and it says so.
// Arguments: runtime/gpu/renderer.cpp [--time].
//
// --time: how long each form takes for the sizes a race picture has, instead
// (what InRows and the renderer's ScaledCoalesce were chosen by).
//
// Build by hand (needs glslang and a Vulkan loader; macOS: MoltenVK):
//   c++ -std=c++20 -O2 -UNDEBUG -I runtime tests/resolve_case_test.cpp -lglslang \
//       -lglslang-default-resource-limits -lvulkan -o build/resolve_case_test
//   build/resolve_case_test runtime/gpu/renderer.cpp
#include <gpu/resolve_case.h>
#include <gpu/depth24_glsl.h>
#include <gpu/render_scale.h>
#include <gpu/shared_memory_glsl.h>

#include <glslang/Include/glslang_c_interface.h>
#include <glslang/Public/resource_limits_c.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace rc = gpu::resolve_case;

static int s_checks = 0, s_failures = 0;
#define CHECK(cond, ...) \
    do { s_checks++; if (!(cond)) { s_failures++; if (s_failures <= 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)

namespace
{
    // ------------------------------------------------------------------
    // The CPU's part.

    rc::Constants Plain(uint32_t width, uint32_t height)
    {
        rc::Constants c{};
        c.width = width;
        c.height = height;
        c.destPitch = 1280;
        c.format = 6;
        c.endian = 2;
        c.expScale = 1.0f;
        c.srcWidth = 1280;
        c.srcHeight = 720;
        c.scaleX = c.scaleY = c.denX = c.denY = 1;
        return c;
    }

    std::string Read(const char* path)
    {
        std::ifstream in(path, std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    // The raw string renderer.cpp defines `macro` as: twice, for Windows and,
    // after that, for the others.
    std::string Macro(const std::string& src, const std::string& macro)
    {
        const std::string start = "#define " + macro + " R\"(";
#ifdef _WIN32
        const size_t at = src.find(start);
#else
        const size_t at = src.rfind(start);
#endif
        CHECK(at != std::string::npos, "renderer.cpp doesn't define %s", macro.c_str());
        return at == std::string::npos ? "" : src.substr(at + start.size(), src.find(")\"", at) - at - start.size());
    }

    // renderer.cpp's kResolveGlsl, its macros put in.
    std::string GeneralShader(const std::string& src)
    {
        size_t at = src.find("const char* kResolveGlsl =");
        CHECK(at != std::string::npos, "renderer.cpp has no kResolveGlsl");
        if (at == std::string::npos)
            return {};
        at = src.find('=', at) + 1;
        const std::pair<std::string, std::string> splices[] = {
            { "GLSL_SHARED_MEMORY_WRITE", GLSL_SHARED_MEMORY_WRITE },
            { "GLSL_SCALE_CODE", GLSL_SCALE_CODE },
            { "GLSL_SWAP_WORD_RESOLVE", Macro(src, "GLSL_SWAP_WORD_RESOLVE") },
            { "GLSL_BPP_LOG2", Macro(src, "GLSL_BPP_LOG2") },
            { "GLSL_DEPTH24_PACK", GLSL_DEPTH24_PACK },
        };
        std::string glsl;
        while (true)
        {
            at = src.find_first_not_of(" \t\r\n", at);
            if (at == std::string::npos || src[at] == ';')
                break;
            if (src.compare(at, 3, "R\"(") == 0)
            {
                const size_t end = src.find(")\"", at + 3);
                glsl += src.substr(at + 3, end - at - 3);
                at = end + 2;
                continue;
            }
            bool found = false;
            for (const auto& [name, text] : splices)
                if (src.compare(at, name.size(), name) == 0)
                {
                    glsl += text;
                    at += name.size();
                    found = true;
                    break;
                }
            CHECK(found, "kResolveGlsl has a part this test doesn't know: %s", src.substr(at, 40).c_str());
            if (!found)
                return {};
        }
        return glsl;
    }

    // renderer.cpp's two places that run a resolve: as many groups as the
    // pipeline it got has.
    void TestDispatches(const std::string& src)
    {
        auto count = [&](const char* text) {
            int n = 0;
            for (size_t at = src.find(text); at != std::string::npos; at = src.find(text, at + 1))
                n++;
            return n;
        };
        CHECK(count("const ResolveForm form = ") == 2 && count("form.wide ? (rc.width + 31) / 32 : (rc.width") == 2 &&
            count("form.wide ? (rc.height + 1) / 2 : (rc.height + 7) / 8, 1);") == 2, "a resolve's dispatch doesn't go by its pipeline's groups");
        CHECK(count("s_resolveCases = gpu::resolve_case::OwnPipelines(std::getenv(\"NFSMW_RESOLVE_CASES\"), android, props.vendorID);") == 1 &&
            count("\"NFSMW_RESOLVE_CASES\"") == 1, "whether a device makes them isn't OwnPipelines' answer");
    }

    void TestWithCase(const std::string& general)
    {
        rc::Case c;
        c.format = 6;
        c.endian = 2;
        c.texWrite = c.hostWrite = 1;
        std::vector<std::pair<std::string, int>> replaced;
        const std::string text = rc::WithCase(general, c, true, &replaced);
        for (const auto& [name, n] : replaced)
        {
            CHECK(n > 0, "kResolveGlsl doesn't use p.%s", name.c_str());
            bool left = false;
            const std::string use = "p." + name;
            for (size_t at = text.find(use); at != std::string::npos; at = text.find(use, at + 1))
                left |= !std::isalnum(static_cast<unsigned char>(text[at + use.size()]));
            CHECK(!left, "a use of p.%s is left", name.c_str());
        }
        CHECK(text.find("p.scaledWrite") == std::string::npos && text.find("p.scale.x") == std::string::npos, "scale or scaledWrite is left");
        CHECK(text.find("p.size.x") != std::string::npos && text.find("p.srcSize") != std::string::npos && text.find("p.slotWords") != std::string::npos,
            "WithCase replaced a constant that says where or how large");
        // What an average divides by stays one too: RADV divides by a constant
        // otherwise (six samples at 3x2: some words a step of a colour apart).
        // (A texel axis's average divides by its scale's own numbers, constants
        // in the general pipeline as well.)
        CHECK(text.find("float samples() { return float(p.scale.r * p.scale.g); }") != std::string::npos, "an average's divisor is written into the shader");
        for (size_t at = text.find("/= "); at != std::string::npos; at = text.find("/= ", at + 1))
            CHECK(text.compare(at, 13, "/= samples();") == 0 || text.compare(at, 20, "/= float(n.x * n.y);") == 0, "an average divides by something else: %s",
                text.substr(at, text.find('\n', at) - at).c_str());
        c.expOne = 0;
        CHECK(rc::WithCase(general, c, true).find("p.expScale") != std::string::npos, "an exponent bias other than none stays a push constant");
        // (What no texture reads makes no kind of its own.)
        rc::Constants a = Plain(64, 64), b = a;
        b.texEndian = 2;
        b.hostConvert = 4;
        CHECK(rc::CaseOf(a) == rc::CaseOf(b), "constants of a texture that isn't there make another case");
        b.texWrite = 1;
        CHECK(rc::CaseOf(a) != rc::CaseOf(b), "a texture makes no other case");
        // In rows: Intel's large copies into both, at 1x, 32 bits a pixel.
        rc::Constants large = Plain(1280, 720);
        large.texWrite = 1;
        CHECK(rc::InRows(large, 2, true, true), "a large copy into memory and a texture isn't in rows on Intel");
        CHECK(!rc::InRows(large, 2, true, false) && !rc::InRows(large, 2, false, true) && !rc::InRows(large, 1, true, true), "in rows elsewhere too");
        for (auto change : { +[](rc::Constants& c) { c.texWrite = 0; }, +[](rc::Constants& c) { c.flags |= 4; }, +[](rc::Constants& c) { c.width = 640; c.height = 360; } })
        {
            rc::Constants c = large;
            change(c);
            CHECK(!rc::InRows(c, 2, true, true), "a small copy, or one with a single destination, is in rows");
        }
        // Which devices make them: every desktop's; on Android ARM's (0x13B5), not Qualcomm's (0x5143), PowerVR's
        // (0x1010), Samsung's (0x144D) or one nobody knows.
        for (uint32_t vendor : { 0x13B5u, 0x5143u, 0x1010u, 0x144Du, 0x8086u, 0x1002u, 0x10DEu, 0x106Bu, 0u })
        {
            CHECK(rc::OwnPipelines(nullptr, false, vendor), "a desktop's GPU of vendor %x has none of its own", vendor);
            CHECK(rc::OwnPipelines(nullptr, true, vendor) == (vendor == 0x13B5u), "Android, vendor %x", vendor);
            for (bool android : { false, true })
                CHECK(rc::OwnPipelines("1", android, vendor) && !rc::OwnPipelines("0", android, vendor), "NFSMW_RESOLVE_CASES decides (%d, %x)", android, vendor);
        }
    }

    // ------------------------------------------------------------------
    // The GPU's part.

    std::vector<uint32_t> Compile(const std::string& source, const std::string& preamble, std::string& log)
    {
        glslang_input_t input{};
        input.language = GLSLANG_SOURCE_GLSL;
        input.stage = GLSLANG_STAGE_COMPUTE;
        input.client = GLSLANG_CLIENT_VULKAN;
        input.client_version = GLSLANG_TARGET_VULKAN_1_1;
        input.target_language = GLSLANG_TARGET_SPV;
        input.target_language_version = GLSLANG_TARGET_SPV_1_3;
        input.code = source.c_str();
        input.default_version = 460;
        input.default_profile = GLSLANG_NO_PROFILE;
        input.messages = glslang_messages_t(GLSLANG_MSG_SPV_RULES_BIT | GLSLANG_MSG_VULKAN_RULES_BIT);
        input.resource = glslang_default_resource();
        std::vector<uint32_t> spirv;
        glslang_shader_t* shader = glslang_shader_create(&input);
        glslang_shader_set_preamble(shader, preamble.c_str());
        if (!glslang_shader_preprocess(shader, &input) || !glslang_shader_parse(shader, &input))
            log = glslang_shader_get_info_log(shader);
        else
        {
            glslang_program_t* program = glslang_program_create();
            glslang_program_add_shader(program, shader);
            if (!glslang_program_link(program, int(GLSLANG_MSG_SPV_RULES_BIT | GLSLANG_MSG_VULKAN_RULES_BIT)))
                log = glslang_program_get_info_log(program);
            else
            {
                glslang_program_SPIRV_generate(program, GLSLANG_STAGE_COMPUTE);
                spirv.resize(glslang_program_SPIRV_get_size(program));
                glslang_program_SPIRV_get(program, spirv.data());
            }
            glslang_program_delete(program);
        }
        glslang_shader_delete(shader);
        return spirv;
    }

    // What the runs have: the comparison small pictures and small memory; the
    // timing what a race picture has, up to 1280x720 at 3x.
    struct Sizes
    {
        uint32_t sourceWidth, sourceHeight;    // the source target (host pixels)
        uint32_t textureWidth, textureHeight;  // the cached texture
        uint32_t scaledWidth, scaledHeight;    // the cached scaled texture
        uint32_t memoryBytes, poolBytes;       // guest memory, the scaled pool
        uint32_t Pages() const { return memoryBytes >> 12; }
    };
    constexpr Sizes kCompared{ 1280, 768, 512, 256, 1024, 576, 2u << 20, 4u << 20 };
    constexpr Sizes kTimed{ 3840, 2160, 1280, 768, 3840, 2160, 8u << 20, 64u << 20 };

    struct Buffer
    {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        VkDeviceSize size = 0;
    };
    struct Image
    {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkImageAspectFlags aspects = VK_IMAGE_ASPECT_COLOR_BIT;
    };

    struct Gpu
    {
        VkInstance instance = VK_NULL_HANDLE;
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        VkQueue queue = VK_NULL_HANDLE;
        uint32_t family = 0;
        VkPhysicalDeviceProperties props{};
        // [1]: the source with a sampler (SB_ONE_READ, below 1x), linear if
        // the device filters its format.
        VkDescriptorSetLayout setLayouts[2] = {};
        VkPipelineLayout layouts[2] = {};
        VkDescriptorPool descriptors = VK_NULL_HANDLE;
        VkDescriptorSet sets[2] = {};
        VkSampler sampler = VK_NULL_HANDLE;
        bool filters = false;
        VkCommandPool commands = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkQueryPool queries = VK_NULL_HANDLE;
        Buffer memory, pool, table, staging;
        Image source, texture, scaledTexture;
        Image timedColour, timedDepth;  // --time: the source in a colour and a depth target's own format
        Sizes sizes = kCompared;

        uint32_t MemoryType(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags also)
        {
            VkPhysicalDeviceMemoryProperties mp;
            vkGetPhysicalDeviceMemoryProperties(physical, &mp);
            for (VkMemoryPropertyFlags flags : { want | also, want })
                for (uint32_t t = 0; t < mp.memoryTypeCount; t++)
                    if ((bits & (1u << t)) && (mp.memoryTypes[t].propertyFlags & flags) == flags)
                        return t;
            return 0;
        }

        bool MakeBuffer(VkDeviceSize size, Buffer& out, VkMemoryPropertyFlags also = VK_MEMORY_PROPERTY_HOST_CACHED_BIT)
        {
            VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
            bci.size = out.size = size;
            bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            if (vkCreateBuffer(device, &bci, nullptr, &out.buffer) != VK_SUCCESS)
                return false;
            VkMemoryRequirements req;
            vkGetBufferMemoryRequirements(device, out.buffer, &req);
            VkMemoryAllocateInfo mai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, MemoryType(req.memoryTypeBits,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, also) };
            return vkAllocateMemory(device, &mai, nullptr, &out.memory) == VK_SUCCESS &&
                vkBindBufferMemory(device, out.buffer, out.memory, 0) == VK_SUCCESS &&
                vkMapMemory(device, out.memory, 0, VK_WHOLE_SIZE, 0, &out.mapped) == VK_SUCCESS;
        }

        bool MakeImage(uint32_t width, uint32_t height, VkFormat format, VkImageUsageFlags usage, Image& out,
            VkImageAspectFlags aspects = VK_IMAGE_ASPECT_COLOR_BIT, VkImageAspectFlags viewed = VK_IMAGE_ASPECT_COLOR_BIT)
        {
            out.aspects = aspects;
            VkImageCreateInfo ici{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
            ici.imageType = VK_IMAGE_TYPE_2D;
            ici.format = format;
            ici.extent = { width, height, 1 };
            ici.mipLevels = ici.arrayLayers = 1;
            ici.samples = VK_SAMPLE_COUNT_1_BIT;
            ici.usage = usage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            if (vkCreateImage(device, &ici, nullptr, &out.image) != VK_SUCCESS)
                return false;
            VkMemoryRequirements req;
            vkGetImageMemoryRequirements(device, out.image, &req);
            VkMemoryAllocateInfo mai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size,
                MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0) };
            if (vkAllocateMemory(device, &mai, nullptr, &out.memory) != VK_SUCCESS || vkBindImageMemory(device, out.image, out.memory, 0) != VK_SUCCESS)
                return false;
            VkImageViewCreateInfo vci{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
            vci.image = out.image;
            vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vci.format = format;
            vci.subresourceRange = { viewed, 0, 1, 0, 1 };
            return vkCreateImageView(device, &vci, nullptr, &out.view) == VK_SUCCESS;
        }

        // `timing`: guest memory and the pool in the GPU's own memory where the
        // CPU can map it, as the game keeps them; else in memory the CPU reads
        // back quickly.
        bool Open(bool timing)
        {
            sizes = timing ? kTimed : kCompared;
            VkApplicationInfo app{ VK_STRUCTURE_TYPE_APPLICATION_INFO };
            app.apiVersion = VK_API_VERSION_1_2;
            VkInstanceCreateInfo ici{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
            ici.pApplicationInfo = &app;
#ifdef __APPLE__
            const char* ext[] = { VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME };
            ici.flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
            ici.enabledExtensionCount = 1;
            ici.ppEnabledExtensionNames = ext;
#endif
            if (vkCreateInstance(&ici, nullptr, &instance) != VK_SUCCESS)
                return false;
            uint32_t n = 1;
            if (vkEnumeratePhysicalDevices(instance, &n, &physical) < 0 || n == 0)
                return false;
            vkGetPhysicalDeviceProperties(physical, &props);
            uint32_t families = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, nullptr);
            std::vector<VkQueueFamilyProperties> fp(families);
            vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, fp.data());
            const VkQueueFlags both = VK_QUEUE_COMPUTE_BIT | VK_QUEUE_GRAPHICS_BIT;
            for (family = 0; family < families && (fp[family].queueFlags & both) != both; family++) {}
            if (family == families)
                return false;
            float priority = 1;
            VkDeviceQueueCreateInfo qci{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, family, 1, &priority };
            VkDeviceCreateInfo dci{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
            dci.queueCreateInfoCount = 1;
            dci.pQueueCreateInfos = &qci;
#ifdef __APPLE__
            const char* dext[] = { "VK_KHR_portability_subset" };
            dci.enabledExtensionCount = 1;
            dci.ppEnabledExtensionNames = dext;
#endif
            if (vkCreateDevice(physical, &dci, nullptr, &device) != VK_SUCCESS)
                return false;
            vkGetDeviceQueue(device, family, 0, &queue);

            VkFormatProperties fm;
            vkGetPhysicalDeviceFormatProperties(physical, timing ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R32G32B32A32_SFLOAT, &fm);
            filters = (fm.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
            VkSamplerCreateInfo sci{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
            sci.magFilter = sci.minFilter = filters ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
            sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            if (vkCreateSampler(device, &sci, nullptr, &sampler) != VK_SUCCESS)
                return false;

            VkDescriptorType types[6] = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE };
            VkPushConstantRange range{ VK_SHADER_STAGE_COMPUTE_BIT, 0, uint32_t(sizeof(rc::Constants)) };
            if (range.size > props.limits.maxPushConstantsSize)
                return false;
            for (int l = 0; l < 2; l++)
            {
                types[1] = l ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                VkDescriptorSetLayoutBinding bindings[6];
                for (uint32_t i = 0; i < 6; i++)
                    bindings[i] = { i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
                VkDescriptorSetLayoutCreateInfo dl{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 6, bindings };
                if (vkCreateDescriptorSetLayout(device, &dl, nullptr, &setLayouts[l]) != VK_SUCCESS)
                    return false;
                VkPipelineLayoutCreateInfo pl{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &setLayouts[l], 1, &range };
                if (vkCreatePipelineLayout(device, &pl, nullptr, &layouts[l]) != VK_SUCCESS)
                    return false;
            }
            VkDescriptorPoolSize ps[4] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 6 }, { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1 },
                { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4 }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 } };
            VkDescriptorPoolCreateInfo dp{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 2, 4, ps };
            VkCommandPoolCreateInfo cpi{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, family };
            VkQueryPoolCreateInfo qpi{ VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, nullptr, 0, VK_QUERY_TYPE_TIMESTAMP, 2, 0 };
            if (vkCreateDescriptorPool(device, &dp, nullptr, &descriptors) != VK_SUCCESS ||
                vkCreateCommandPool(device, &cpi, nullptr, &commands) != VK_SUCCESS || vkCreateQueryPool(device, &qpi, nullptr, &queries) != VK_SUCCESS)
                return false;
            VkDescriptorSetAllocateInfo da{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, descriptors, 2, setLayouts };
            VkCommandBufferAllocateInfo ca{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, commands, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
            if (vkAllocateDescriptorSets(device, &da, sets) != VK_SUCCESS || vkAllocateCommandBuffers(device, &ca, &cmd) != VK_SUCCESS)
                return false;
            const VkMemoryPropertyFlags where = timing ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT : VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
            if (!MakeBuffer(sizes.memoryBytes, memory, where) || !MakeBuffer(sizes.poolBytes, pool, where) || !MakeBuffer(sizes.Pages() * 4, table) ||
                !MakeBuffer(timing ? sizes.poolBytes : sizes.sourceWidth * sizes.sourceHeight * 16, staging) ||
                !MakeImage(kCompared.sourceWidth, kCompared.sourceHeight, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT, source) ||
                !MakeImage(sizes.textureWidth, sizes.textureHeight, VK_FORMAT_R32_UINT, VK_IMAGE_USAGE_STORAGE_BIT, texture) ||
                !MakeImage(sizes.scaledWidth, sizes.scaledHeight, VK_FORMAT_R32_UINT, VK_IMAGE_USAGE_STORAGE_BIT, scaledTexture))
                return false;
            if (timing && (!MakeImage(sizes.sourceWidth, sizes.sourceHeight, VK_FORMAT_R8G8B8A8_UNORM,
                    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, timedColour) ||
                !MakeImage(sizes.sourceWidth, sizes.sourceHeight, VK_FORMAT_D32_SFLOAT_S8_UINT,
                    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, timedDepth,
                    VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, VK_IMAGE_ASPECT_DEPTH_BIT)))
                return false;
            VkDescriptorBufferInfo bi[3] = { { memory.buffer, 0, VK_WHOLE_SIZE }, { pool.buffer, 0, VK_WHOLE_SIZE }, { table.buffer, 0, VK_WHOLE_SIZE } };
            VkDescriptorImageInfo ii[3] = { { sampler, source.view, VK_IMAGE_LAYOUT_GENERAL }, { VK_NULL_HANDLE, texture.view, VK_IMAGE_LAYOUT_GENERAL },
                { VK_NULL_HANDLE, scaledTexture.view, VK_IMAGE_LAYOUT_GENERAL } };
            VkWriteDescriptorSet w[12]{};
            for (uint32_t n = 0; n < 12; n++)
            {
                const uint32_t i = n % 6;
                types[1] = n < 6 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                w[n] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[n / 6], i, 0, 1, types[i], nullptr, nullptr, nullptr };
                if (i == 0 || i == 2 || i == 3)
                    w[n].pBufferInfo = &bi[i == 0 ? 0 : i - 1];
                else
                    w[n].pImageInfo = &ii[i == 1 ? 0 : i - 3];
            }
            vkUpdateDescriptorSets(device, 12, w, 0, nullptr);
            return true;
        }

        void Begin()
        {
            VkCommandBufferBeginInfo begin{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
            vkBeginCommandBuffer(cmd, &begin);
        }
        bool End()
        {
            Barrier();
            vkEndCommandBuffer(cmd);
            VkSubmitInfo si{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
            si.commandBufferCount = 1;
            si.pCommandBuffers = &cmd;
            return vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(queue) == VK_SUCCESS;
        }
        void Barrier()
        {
            VkMemoryBarrier mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT,
                VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_HOST_READ_BIT };
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                0, 1, &mb, 0, nullptr, 0, nullptr);
        }
        void General(const Image& image)
        {
            VkImageMemoryBarrier b{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
            b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = image.image;
            b.subresourceRange = { image.aspects, 0, 1, 0, 1 };
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        }

        // The source: colours in range (each channel a whole step of 8 or 10
        // bits, or between two), out of it, and very small ones.
        bool FillSource()
        {
            std::mt19937 random(20261229);
            auto* p = static_cast<float*>(staging.mapped);
            for (uint32_t i = 0; i < kCompared.sourceWidth * kCompared.sourceHeight * 4; i++)
            {
                const uint32_t r = random();
                switch (r & 7)
                {
                case 0: p[i] = float((r >> 8) & 0xFF) / 255.0f; break;
                case 1: p[i] = (float((r >> 8) & 0xFF) + 0.5f) / 255.0f; break;
                case 2: p[i] = float(int((r >> 8) & 0xFFFF) - 0x8000) / 4096.0f; break;
                case 3: p[i] = float((r >> 8) & 1); break;
                case 4: p[i] = float((r >> 8) & 0x3FF) / 1023.0f; break;
                default: p[i] = float(r >> 8) / 16777215.0f; break;
                }
            }
            Begin();
            for (const Image* image : { &source, &texture, &scaledTexture })
                General(*image);
            Barrier();
            Upload(source, kCompared.sourceWidth, kCompared.sourceHeight, VK_IMAGE_ASPECT_COLOR_BIT);
            return End();
        }

        void Upload(const Image& image, uint32_t width, uint32_t height, VkImageAspectFlags aspect)
        {
            VkBufferImageCopy region{};
            region.imageSubresource = { aspect, 0, 0, 1 };
            region.imageExtent = { width, height, 1 };
            vkCmdCopyBufferToImage(cmd, staging.buffer, image.image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
        }

        // --time's two sources.
        bool FillTimedSources()
        {
            std::mt19937 random(20261229);
            const uint32_t pixels = sizes.sourceWidth * sizes.sourceHeight;
            auto* words = static_cast<uint32_t*>(staging.mapped);
            for (uint32_t i = 0; i < pixels; i++)
                words[i] = random();
            Begin();
            General(timedColour);
            General(timedDepth);
            Barrier();
            Upload(timedColour, sizes.sourceWidth, sizes.sourceHeight, VK_IMAGE_ASPECT_COLOR_BIT);
            if (!End())
                return false;
            auto* depths = static_cast<float*>(staging.mapped);
            for (uint32_t i = 0; i < pixels; i++)
                depths[i] = float(random() >> 8) / 16777216.0f;
            Begin();
            Barrier();
            Upload(timedDepth, sizes.sourceWidth, sizes.sourceHeight, VK_IMAGE_ASPECT_DEPTH_BIT);
            return End();
        }

        void UseSource(const Image& image)
        {
            const VkDescriptorImageInfo ii{ sampler, image.view, VK_IMAGE_LAYOUT_GENERAL };
            for (int l = 0; l < 2; l++)
            {
                const VkWriteDescriptorSet w{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[l], 1, 0, 1,
                    l ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &ii, nullptr, nullptr };
                vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
            }
        }

        // Each page of guest memory its slot in the pool, as far as it reaches.
        void FillTable(uint32_t slotWords)
        {
            auto* slots = static_cast<uint32_t*>(table.mapped);
            for (uint32_t p = 0; p < sizes.Pages(); p++)
                slots[p] = uint64_t(p + 1) * slotWords * 4 <= sizes.poolBytes ? p + 1 : 0;
        }

        struct Pipeline
        {
            VkPipeline handle = VK_NULL_HANDLE;
            int layout = 0;
        };
        Pipeline Make(const std::string& text, const std::string& preamble)
        {
            std::string log;
            const std::vector<uint32_t> spirv = Compile(text, preamble, log);
            CHECK(!spirv.empty(), "a resolve shader doesn't compile: %s", log.c_str());
            if (spirv.empty())
                return {};
            VkShaderModuleCreateInfo sm{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, spirv.size() * 4, spirv.data() };
            VkShaderModule module;
            if (vkCreateShaderModule(device, &sm, nullptr, &module) != VK_SUCCESS)
                return {};
            VkComputePipelineCreateInfo cp{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
            cp.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main" };
            Pipeline pipeline;
            pipeline.layout = preamble.find("SB_ONE_READ") != std::string::npos;
            cp.layout = layouts[pipeline.layout];
            const bool made = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cp, nullptr, &pipeline.handle) == VK_SUCCESS;
            CHECK(made, "vkCreateComputePipelines failed");
            vkDestroyShaderModule(device, module, nullptr);
            return pipeline;
        }

        void Dispatch(const Pipeline& pipeline, const rc::Constants& c, uint32_t bppLog2, bool wide)
        {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline.handle);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layouts[pipeline.layout], 0, 1, &sets[pipeline.layout], 0, nullptr);
            vkCmdPushConstants(cmd, layouts[pipeline.layout], VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(c), &c);
            const uint32_t perWord = bppLog2 >= 2 ? 1 : (4 >> bppLog2);
            vkCmdDispatch(cmd, wide ? (c.width + 31) / 32 : (c.width / perWord + 7) / 8, wide ? (c.height + 1) / 2 : (c.height + 7) / 8, 1);
        }

        // What a resolve leaves: guest memory, the pool, both textures.
        struct Result
        {
            std::vector<uint32_t> memory, pool, texture, scaledTexture;
        };
        bool Run(const Pipeline& pipeline, const rc::Constants& c, uint32_t bppLog2, bool wide, bool scaled, Result& out)
        {
            memset(memory.mapped, 0xCD, memory.size);
            if (scaled)
                memset(pool.mapped, 0xCD, pool.size);
            const VkClearColorValue clear{ .uint32 = { 0xCDCDCDCD, 0, 0, 0 } };
            const VkImageSubresourceRange range{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            Begin();
            vkCmdClearColorImage(cmd, texture.image, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
            vkCmdClearColorImage(cmd, scaledTexture.image, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
            Barrier();
            Dispatch(pipeline, c, bppLog2, wide);
            VkBufferImageCopy regions[2]{};  // (one after the other in the staging buffer)
            const uint32_t textureWords = sizes.textureWidth * sizes.textureHeight, scaledWords = sizes.scaledWidth * sizes.scaledHeight;
            regions[0].imageSubresource = regions[1].imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            regions[0].imageExtent = { sizes.textureWidth, sizes.textureHeight, 1 };
            regions[1].imageExtent = { sizes.scaledWidth, sizes.scaledHeight, 1 };
            regions[1].bufferOffset = textureWords * 4;
            Barrier();
            vkCmdCopyImageToBuffer(cmd, texture.image, VK_IMAGE_LAYOUT_GENERAL, staging.buffer, 1, &regions[0]);
            if (scaled)
                vkCmdCopyImageToBuffer(cmd, scaledTexture.image, VK_IMAGE_LAYOUT_GENERAL, staging.buffer, 1, &regions[1]);
            if (!End())
                return false;
            const auto* words = static_cast<const uint32_t*>(memory.mapped);
            out.memory.assign(words, words + memory.size / 4);
            words = static_cast<const uint32_t*>(staging.mapped);
            out.texture.assign(words, words + textureWords);
            out.pool.clear();
            out.scaledTexture.clear();
            if (!scaled)
                return true;
            out.scaledTexture.assign(words + textureWords, words + textureWords + scaledWords);
            words = static_cast<const uint32_t*>(pool.mapped);
            out.pool.assign(words, words + pool.size / 4);
            return true;
        }

        // Nanoseconds a run: the best of nine batches of about ten milliseconds
        // each (a Mac's GPU changes its clock with the load). Then what a run
        // stored is counted, in words: a timing that compares nothing must at
        // least show that the work was done.
        struct Stored
        {
            uint64_t memory = 0, pool = 0, texture = 0, scaledTexture = 0;
        };
        double Batch(const Pipeline& pipeline, const rc::Constants& c, uint32_t bppLog2, bool wide, int times)
        {
            Begin();
            vkCmdResetQueryPool(cmd, queries, 0, 2);
            vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries, 0);
            for (int t = 0; t < times; t++)
            {
                Dispatch(pipeline, c, bppLog2, wide);
                Barrier();
            }
            vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries, 1);
            if (!End())
                return 0;
            uint64_t at[2] = {};
            vkGetQueryPoolResults(device, queries, 0, 2, sizeof(at), at, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
            return double(at[1] - at[0]) * props.limits.timestampPeriod / times;
        }
        double Time(const Pipeline& pipeline, const rc::Constants& c, uint32_t bppLog2, bool wide, Stored& stored)
        {
            const VkClearColorValue clear{ .uint32 = { 0xCDCDCDCD, 0, 0, 0 } };
            const VkImageSubresourceRange range{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            Begin();
            vkCmdFillBuffer(cmd, memory.buffer, 0, VK_WHOLE_SIZE, 0xCDCDCDCD);
            vkCmdFillBuffer(cmd, pool.buffer, 0, VK_WHOLE_SIZE, 0xCDCDCDCD);
            vkCmdClearColorImage(cmd, texture.image, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
            vkCmdClearColorImage(cmd, scaledTexture.image, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
            if (!End())
                return 0;
            const double once = std::max(1.0, Batch(pipeline, c, bppLog2, wide, 4));
            const int times = std::clamp(int(10e6 / once), 3, 96);
            double best = once;
            for (int r = 0; r < 9; r++)
                best = std::min(best, Batch(pipeline, c, bppLog2, wide, times));
            auto count = [&](uint64_t bytes, auto copy) {
                Begin();
                Barrier();
                copy();
                CHECK(End(), "read back");
                const auto* words = static_cast<const uint32_t*>(staging.mapped);
                uint64_t n = 0;
                for (uint64_t i = 0; i < bytes / 4; i++)
                    n += words[i] != 0xCDCDCDCD;
                return n;
            };
            auto buffer = [&](const Buffer& b) {
                return count(b.size, [&] { const VkBufferCopy all{ 0, 0, b.size }; vkCmdCopyBuffer(cmd, b.buffer, staging.buffer, 1, &all); });
            };
            auto image = [&](const Image& i, uint32_t width, uint32_t height) {
                return count(uint64_t(width) * height * 4, [&] {
                    VkBufferImageCopy region{};
                    region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                    region.imageExtent = { width, height, 1 };
                    vkCmdCopyImageToBuffer(cmd, i.image, VK_IMAGE_LAYOUT_GENERAL, staging.buffer, 1, &region);
                });
            };
            stored = { buffer(memory), buffer(pool), image(texture, sizes.textureWidth, sizes.textureHeight),
                image(scaledTexture, sizes.scaledWidth, sizes.scaledHeight) };
            return best;
        }

        ~Gpu()
        {
            if (device)
                vkDeviceWaitIdle(device);
            for (Buffer* b : { &memory, &pool, &table, &staging })
            {
                if (b->buffer) vkDestroyBuffer(device, b->buffer, nullptr);
                if (b->memory) vkFreeMemory(device, b->memory, nullptr);
            }
            for (Image* i : { &source, &texture, &scaledTexture, &timedColour, &timedDepth })
            {
                if (i->view) vkDestroyImageView(device, i->view, nullptr);
                if (i->image) vkDestroyImage(device, i->image, nullptr);
                if (i->memory) vkFreeMemory(device, i->memory, nullptr);
            }
            if (queries) vkDestroyQueryPool(device, queries, nullptr);
            if (commands) vkDestroyCommandPool(device, commands, nullptr);
            if (descriptors) vkDestroyDescriptorPool(device, descriptors, nullptr);
            if (sampler) vkDestroySampler(device, sampler, nullptr);
            for (int l = 0; l < 2; l++)
            {
                if (layouts[l]) vkDestroyPipelineLayout(device, layouts[l], nullptr);
                if (setLayouts[l]) vkDestroyDescriptorSetLayout(device, setLayouts[l], nullptr);
            }
            if (device) vkDestroyDevice(device, nullptr);
            if (instance) vkDestroyInstance(instance, nullptr);
        }
    };

    uint32_t BppLog2(uint32_t f)
    {
        if (f == 2) return 0;
        if (f == 3 || f == 4 || f == 10 || f == 15 || f == 24 || f == 30) return 1;
        if (f == 26 || f == 32 || f == 34 || f == 37) return 3;
        return 2;
    }

    // Two words of two half floats each that may differ: a value too small for
    // a normal half (under 0.00006) is kept or becomes 0, as the driver likes.
    // (Turnip does one in the general shader and the other with the values written in.)
    bool SameHalves(uint32_t a, uint32_t b, bool swapped)
    {
        auto swap = [](uint32_t v) { return (v >> 24) | ((v >> 8) & 0xFF00) | ((v & 0xFF00) << 8) | (v << 24); };
        if (swapped)  // (8 in 32)
        {
            a = swap(a);
            b = swap(b);
        }
        auto same = [](uint32_t x, uint32_t y) { return x == y || (!(x & 0x7C00) && !(y & 0x7C00)); };
        return same(a >> 16, b >> 16) && same(a & 0xFFFF, b & 0xFFFF);
    }

    // How many words differ; `first` names one of them.
    enum class Words { kExact, kHalves, kHalvesSwapped };
    int Different(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b, std::string& first, Words words = Words::kExact)
    {
        int n = 0;
        for (size_t i = 0; i < a.size() && i < b.size(); i++)
            if (a[i] != b[i] && !(words != Words::kExact && SameHalves(a[i], b[i], words == Words::kHalvesSwapped)) && n++ == 0 && first.empty())
                first = std::format(" (word {}: {:08X}, {:08X})", i, a[i], b[i]);
        return n + (a.size() != b.size());
    }

    struct Kind
    {
        uint32_t format, endian, flags;
        float exp;
        uint32_t texWrite, texEndian, texConvert;
        gpu::RenderScale scale{};
        uint32_t hostWrite = 0;
    };

    // MakeResolvePipeline's defines for a source at this kind's scale, and for
    // threads by the pixel (8x8 a group), in rows, or coalesced.
    enum class Threads { kPlain, kRows, kCoalesced };
    std::string Preamble(const Kind& k, Threads threads)
    {
        const gpu::RenderScale& s = k.scale;
        std::string p = threads == Threads::kCoalesced ? "#define COALESCED\n" : threads == Threads::kRows ? "#define SB_ROWS\n" : "";
        if (s.x.Texel() || s.y.Texel())
            p += std::format("#define SB_FIXED_NUM_X {}u\n#define SB_FIXED_DEN_X {}u\n#define SB_FIXED_NUM_Y {}u\n#define SB_FIXED_DEN_Y {}u\n", s.x.num, s.x.den,
                s.y.num, s.y.den);
        if (s.BelowOne())
            p += "#define SB_ONE_READ\n";
        p += "#define TEX_OFFSET\n";
        if (!s.IsOne())
            p += "#define SCALED_FUSE\n";
        for (auto [axis, name] : { std::pair{ s.x, 'X' }, { s.y, 'Y' } })
            if (axis.Texel())
                p += std::format("#define SB_TEXEL_{} 1\n", name);
            else if (axis.den != 1)
                p += std::format("#define SB_DEN_{} {}u\n", name, axis.den);
        return p;
    }

    std::string Describe(const Kind& k)
    {
        return std::format("format {} endian {} flags {} exp {} texture {}/{}/{} scale {}{}", k.format, k.endian, k.flags, k.exp, k.texWrite, k.texEndian,
            k.texConvert, gpu::ScaleName(k.scale), k.hostWrite ? std::format(" scaled texture {}", k.hostWrite) : "");
    }

    rc::Constants ConstantsOf(const Kind& k, uint32_t width, uint32_t height)
    {
        rc::Constants c = Plain(width, height);
        c.format = k.format;
        c.endian = k.endian;
        c.flags = k.flags;
        c.expScale = k.exp;
        c.destPitch = 320;
        c.destBase = 0x3000;
        c.srcWidth = kCompared.sourceWidth;
        c.srcHeight = kCompared.sourceHeight;
        c.scaleX = k.scale.x.num;
        c.scaleY = k.scale.y.num;
        c.denX = k.scale.x.den;
        c.denY = k.scale.y.den;
        c.texWrite = k.texWrite;
        c.texEndian = k.texEndian;
        c.texConvert = k.texConvert;
        c.texWidth = 300;
        c.texHeight = 200;
        c.slotWords = k.scale.SlotWords();
        c.scaledWrite = !k.scale.IsOne();
        c.hostWrite = k.hostWrite;
        c.hostWidth = 280;
        c.hostHeight = 190;
        c.hostEndian = k.endian;
        c.hostConvert = k.texConvert;
        return c;
    }

    void TestGpu(Gpu& gpu, const std::string& general)
    {
        std::vector<Kind> kinds;
        // Every format, stored into a texture too; every endianness, the
        // texture's the same or another; red and blue swapped or not; with an
        // exponent bias; depth as itself, as its float, and into the texture alone.
        for (uint32_t f : { 6u, 7u, 14u, 25u, 31u, 33u, 36u, 2u, 3u, 4u, 10u, 15u, 24u, 30u, 26u, 32u, 37u })
            kinds.push_back({ f, 2, 1, 1.0f, 1, 2, 0 });
        for (uint32_t e = 0; e < 6; e++)
            for (uint32_t t : { e, (e + 1) % 4 })
                kinds.push_back({ 6, e, e & 1, 1.0f, 1, t, 0 });
        for (uint32_t f : { 6u, 7u, 31u })
            for (float x : { 2.0f, 0.25f })
                kinds.push_back({ f, 2, 1, x, 0, 0, 0 });
        for (uint32_t f : { 22u, 23u })
            for (uint32_t flags : { 2u, 6u })
                kinds.push_back({ f, 2, flags, 1.0f, 1, 2, 4 });
        kinds.push_back({ 22, 2, 2, 1.0f, 0, 0, 0 });
        kinds.push_back({ 6, 0, 1, 1.0f, 0, 0, 0 });
        // Scaled sources: each host pixel into the pool, and into a scaled
        // texture as well or alone, one with an exponent bias. Whole scales,
        // 1.5x (blocks), 0.75x and a Steam Deck's rows (texel axes).
        for (const gpu::RenderScale& s : { gpu::RenderScale::Whole(2, 2), gpu::RenderScale::Whole(3, 3), gpu::RenderScale::Whole(3, 2),
                 gpu::RenderScale{ { 3, 2 }, { 3, 2 } }, gpu::RenderScale{ { 3, 4 }, { 3, 4 } }, gpu::RenderScale{ { 1, 1 }, { 10, 9 } } })
        {
            const uint32_t swapped = 1 | (s.BelowOne() && !gpu.filters ? 8u : 0u);
            for (uint32_t h : { 0u, 1u, 2u })
                kinds.push_back({ 6, 2, swapped, 1.0f, 1, 2, 0, s, h });
            kinds.push_back({ 6, 0, swapped, 2.0f, 0, 0, 0, s, 0 });
            kinds.push_back({ 7, 2, swapped & 8u, 0.25f, 1, 0, 0, s, 1 });
            kinds.push_back({ 22, 2, 2 | (s.BelowOne() ? 8u : 0u), 1.0f, 1, 2, 4, s, 1 });
        }
        CHECK(SameHalves(0x39590000, 0x3959026F, false) && SameHalves(0x00005939, 0x6F025939, true) && !SameHalves(0x39590000, 0x39590400, false) &&
            !SameHalves(0x39590000, 0x39580000, false), "SameHalves lets more pass than values too small for a half");

        gpu.FillTable(gpu::RenderScale::Whole(3, 3).SlotWords());
        static_cast<uint32_t*>(gpu.table.mapped)[5] = 0;  // (and a page without one: its samples go nowhere)

        struct Where { int32_t originX, originY; uint32_t width, height, base; int32_t srcX, srcY; uint32_t texX, texY; };
        const Where places[] = {
            { 0, 0, 256, 128, 0x3000, 0, 0, 0, 0 },
            { 32, 2, 201, 77, 0x4F00, 16, 6, 32, 32 },
            { 64, 34, 96, 47, 0x3100, 300, 200, 0, 0 },
            { 24, 6, 88, 50, 0x3000, 0, 0, 0, 0 },
        };
        // What all are compared with: the general shader, reading a scaled
        // colour's samples again for its 1x word (px()) as it does for every
        // other resolve, instead of summing them up on the way (SB_WHOLE).
        std::string reference = general;
        const char* sums = "#define SB_WHOLE";
        const size_t at = reference.find(sums);
        CHECK(at != std::string::npos, "kResolveGlsl has no SB_WHOLE");
        if (at != std::string::npos)
            reference.erase(at, strlen(sums));
        int rows = 0, coalesced = 0, runs = 0;
        for (const Kind& k : kinds)
        {
            const uint32_t bl = BppLog2(k.format);
            const bool scaled = !k.scale.IsOne();
            const std::string its = rc::WithCase(general, rc::CaseOf(ConstantsOf(k, 64, 64)), scaled);
            const Gpu::Pipeline known = gpu.Make(reference, Preamble(k, Threads::kPlain)), own = gpu.Make(its, Preamble(k, Threads::kPlain));
            const Gpu::Pipeline inRows = bl == 2 && !scaled ? gpu.Make(its, Preamble(k, Threads::kRows)) : Gpu::Pipeline{};
            const Gpu::Pipeline whole = scaled ? gpu.Make(general, Preamble(k, Threads::kPlain)) : Gpu::Pipeline{};
            const Gpu::Pipeline wholeCoalesced = scaled ? gpu.Make(general, Preamble(k, Threads::kCoalesced)) : Gpu::Pipeline{};
            const Gpu::Pipeline ownCoalesced = scaled ? gpu.Make(its, Preamble(k, Threads::kCoalesced)) : Gpu::Pipeline{};
            for (const Where& at : places)
            {
                rc::Constants c = ConstantsOf(k, at.width, at.height);
                c.originX = at.originX;
                c.originY = at.originY;
                c.destBase = at.base;
                c.srcOriginX = k.scale.x.EdgeAt(at.srcX);
                c.srcOriginY = k.scale.y.EdgeAt(at.srcY);
                c.srcGuestX = at.srcX;
                c.srcGuestY = at.srcY;
                c.texX = at.texX;
                c.texY = at.texY;
                // (Whole words, and at 1.5x whole 2x2 blocks: the game's are
                // multiples of 8 pixels.)
                if (bl < 2 || k.scale.x.den == 2)
                    c.width &= ~7u;
                if (k.scale.y.den == 2)
                    c.height &= ~7u;
                Gpu::Result want, got;
                CHECK(known.handle && gpu.Run(known, c, bl, false, scaled, want), "the general shader ran");
                const std::string what = Describe(k) + std::format(" {}x{} at {},{}", c.width, c.height, c.originX, c.originY);
                // (The comparison means something: words were stored, more than one value.)
                auto stored = [](const std::vector<uint32_t>& words) { return std::count_if(words.begin(), words.end(), [](uint32_t w) { return w != 0xCDCDCDCD; }); };
                CHECK(stored((k.flags & 4) ? want.texture : want.memory) > 1000, "%s: the general shader stored next to nothing", what.c_str());
                if (scaled && k.hostWrite != 2)
                    CHECK(stored(want.pool) > 1000, "%s: the general shader stored next to nothing in the pool", what.c_str());
                if (k.hostWrite)
                    CHECK(stored(want.scaledTexture) > 1000, "%s: the general shader stored next to nothing in the scaled texture", what.c_str());
                auto same = [&](const char* name, const Gpu::Pipeline& pipeline, bool wide) {
                    CHECK(pipeline.handle && gpu.Run(pipeline, c, bl, wide, scaled, got), "%s ran", name);
                    std::string first;
                    const bool halves = k.format == 30 || k.format == 31 || k.format == 32;  // (of kinds that swap 8 in 32)
                    const int m = Different(want.memory, got.memory, first, halves ? Words::kHalvesSwapped : Words::kExact),
                        t = Different(want.texture, got.texture, first, halves ? Words::kHalves : Words::kExact),
                        o = Different(want.pool, got.pool, first), h = Different(want.scaledTexture, got.scaledTexture, first);
                    CHECK(m + t + o + h == 0, "%s, %s: %d words of memory, %d of the texture, %d of the pool, %d of the scaled texture differ%s", what.c_str(), name,
                        m, t, o, h, first.c_str());
                    runs++;
                };
                same("its own values", own, false);
                if (bl == 2 && !scaled)
                {
                    same("its own values, in rows", inRows, true);
                    rows++;
                }
                if (scaled)
                {
                    same("the general one", whole, false);
                    same("coalesced", wholeCoalesced, true);
                    same("its own values, coalesced", ownCoalesced, true);
                    coalesced++;
                }
            }
            for (const Gpu::Pipeline& p : { known, own, inRows, whole, wholeCoalesced, ownCoalesced })
                if (p.handle)
                    vkDestroyPipeline(gpu.device, p.handle, nullptr);
        }
        CHECK(rows > 60 && coalesced > 60, "%d resolves ran in rows and %d coalesced", rows, coalesced);
        printf("%s: %zu kinds of resolve, %d runs compared (%d resolves in rows, %d coalesced)\n", gpu.props.deviceName, kinds.size(), runs, rows, coalesced);
    }

    void TimeGpu(Gpu& gpu, const std::string& general)
    {
        auto timed = [&](const Kind& k, uint32_t width, uint32_t height, bool own, Threads threads) {
            rc::Constants c = ConstantsOf(k, width, height);
            c.srcWidth = k.scale.x.Size(1280);
            c.srcHeight = k.scale.y.Size(720);
            c.destPitch = (width + 31) & ~31u;
            c.texWidth = c.hostWidth = 1280;
            c.texHeight = c.hostHeight = 720;
            gpu.UseSource((k.flags & 2) ? gpu.timedDepth : gpu.timedColour);
            gpu.FillTable(k.scale.SlotWords());
            const Gpu::Pipeline pipeline = gpu.Make(own ? rc::WithCase(general, rc::CaseOf(c), !k.scale.IsOne()) : general, Preamble(k, threads));
            Gpu::Stored stored;
            const double ns = gpu.Time(pipeline, c, 2, threads != Threads::kPlain, stored);
            vkDestroyPipeline(gpu.device, pipeline.handle, nullptr);
            // (Nearly: a stored word can look like none.)
            const uint64_t pixels = uint64_t(width) * height * 99 / 100, samples = k.scale.HostPixels(width, height) * 99 / 100;
            CHECK(stored.memory >= ((k.flags & 4) ? 0 : pixels) && stored.texture >= (k.texWrite ? pixels : 0) &&
                stored.pool >= (k.scale.IsOne() || k.hostWrite == 2 ? 0 : samples) && stored.scaledTexture >= (k.hostWrite ? samples : 0),
                "%s: %llu words of memory, %llu of the texture, %llu of the pool, %llu of the scaled texture stored", Describe(k).c_str(),
                (unsigned long long)stored.memory, (unsigned long long)stored.texture, (unsigned long long)stored.pool, (unsigned long long)stored.scaledTexture);
            return ns / 1000;
        };
        struct Job { const char* what; Kind kind; uint32_t width, height; };
        printf("%s: microseconds a resolve, with its barrier\n%-32s %-9s   general  its own  in rows\n", gpu.props.deviceName, "1x", "");
        const Job plain[] = {
            { "colour, memory and texture", { 6, 2, 1, 1.0f, 1, 2, 0 }, 1280, 720 },
            { "colour, memory alone", { 6, 0, 1, 1.0f, 0, 0, 0 }, 1280, 720 },
            { "colour, the texture alone", { 6, 2, 1 | 4, 1.0f, 1, 2, 0 }, 1280, 720 },
            { "depth, memory and texture", { 22, 2, 2, 1.0f, 1, 2, 4 }, 1280, 720 },
            { "depth, memory alone", { 22, 2, 2, 1.0f, 0, 0, 0 }, 1280, 720 },
            { "colour, memory and texture", { 6, 2, 1, 1.0f, 1, 2, 0 }, 640, 360 },
            { "colour, a cube's face", { 6, 2, 1, 1.0f, 1, 2, 0 }, 256, 256 },
            { "colour, glow", { 6, 2, 1, 1.0f, 1, 2, 0 }, 320, 184 },
            { "colour, glow", { 6, 2, 1, 1.0f, 1, 2, 0 }, 160, 96 },
        };
        for (const Job& j : plain)
        {
            printf("%-32s %4ux%-4u  %8.1f %8.1f %8.1f\n", j.what, j.width, j.height, timed(j.kind, j.width, j.height, false, Threads::kPlain),
                timed(j.kind, j.width, j.height, true, Threads::kPlain), timed(j.kind, j.width, j.height, true, Threads::kRows));
            fflush(stdout);
        }
        printf("%-42s   general: plain, coalesced   its own: plain, coalesced\n", "1280x720 at another scale");
        const Job scaledJobs[] = {
            { "colour, held by its texture", { 6, 2, 1, 1.0f, 1, 2, 0, {}, 2 }, 1280, 720 },
            { "colour, pool and textures", { 6, 2, 1, 1.0f, 1, 2, 0, {}, 1 }, 1280, 720 },
            { "colour, pool alone (the front)", { 6, 0, 1, 1.0f, 0, 0, 0, {}, 0 }, 1280, 720 },
            { "depth, pool and its 1x texture", { 22, 2, 2, 1.0f, 1, 2, 4, {}, 0 }, 1280, 720 },
        };
        for (const gpu::RenderScale& scale : { gpu::RenderScale::Whole(2, 2), gpu::RenderScale::Whole(3, 3), gpu::RenderScale{ { 3, 2 }, { 3, 2 } },
                 gpu::RenderScale{ { 3, 4 }, { 3, 4 } }, gpu::RenderScale{ { 1, 1 }, { 10, 9 } } })
            for (Job j : scaledJobs)
            {
                j.kind.scale = scale;
                if (scale.BelowOne() && (j.kind.flags & 2))
                    j.kind.flags |= 8;  // (a depth format isn't filtered)
                double t[4];
                for (int n = 0; n < 4; n++)
                    t[n] = timed(j.kind, j.width, j.height, n >= 2, n % 2 ? Threads::kCoalesced : Threads::kPlain);
                printf("%-9s %-32s          %8.1f %8.1f          %8.1f %8.1f\n", gpu::ScaleName(scale).c_str(), j.what, t[0], t[1], t[2], t[3]);
                fflush(stdout);
            }
    }
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        printf("resolve_case_test <runtime/gpu/renderer.cpp> [--time]\n");
        return 2;
    }
    const bool time = argc > 2 && !strcmp(argv[2], "--time");
    const std::string general = GeneralShader(Read(argv[1]));
    if (!general.empty())
    {
        TestDispatches(Read(argv[1]));
        TestWithCase(general);
        glslang_initialize_process();
        {
            Gpu gpu;
            if (!gpu.Open(time) || !gpu.FillSource() || (time && !gpu.FillTimedSources()))
                printf("no Vulkan device to run the shaders on: the CPU's part only\n");
            else if (time)
                TimeGpu(gpu, general);
            else
                TestGpu(gpu, general);
        }
        glslang_finalize_process();
    }
    printf("%d checks, %d failures\n", s_checks, s_failures);
    return s_failures ? 1 : 0;
}
