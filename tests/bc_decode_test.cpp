// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
//
// The untile pass's BC decode (gpu/bc_decode_glsl.h, for GPUs without
// textureCompressionBC: Mali, most phones): its GLSL, compiled by glslang
// and run on this machine's Vulkan device, against a CPU decoder written
// here from the formats' description (BC1 with its 3-colour + transparent
// mode, BC2's 4-bit alpha, BC3's and BC5's 8-value interpolated channels).
// Every texel of random blocks and of the edge cases (equal endpoints, c0 <
// c1, a0 <= a1 with its 0 and 255 entries, all-ones indices) must match
// exactly. renderer.cpp is read to check its untile shader splices the same
// text and that a BC format is decoded only where the device can't sample
// it. With no Vulkan device it checks the CPU side only and says so.
// Arguments: runtime/gpu/renderer.cpp.
//
// Build by hand (needs glslang and a Vulkan loader; macOS: MoltenVK):
//   c++ -std=c++20 -O2 -UNDEBUG -I runtime tests/bc_decode_test.cpp -lglslang \
//       -lglslang-default-resource-limits -lvulkan -o build/bc_decode_test
//   build/bc_decode_test runtime/gpu/renderer.cpp
#include <gpu/bc_decode_glsl.h>

#include <glslang/Include/glslang_c_interface.h>
#include <glslang/Public/resource_limits_c.h>
#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    int s_failures = 0;

#define CHECK(cond, ...)                                                    \
    do                                                                      \
    {                                                                       \
        if (!(cond))                                                        \
        {                                                                   \
            s_failures++;                                                   \
            fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
            fprintf(stderr, __VA_ARGS__);                                   \
            fprintf(stderr, "\n");                                          \
        }                                                                   \
    } while (0)

    // ---- The CPU decoder: from the bytes, as the formats describe them.
    struct Rgba
    {
        int r, g, b, a;
    };

    int Widen(int v, int bits)
    {
        int max = (1 << bits) - 1;
        return (v * 255 + max / 2) / max;  // = bit replication for 5 and 6 bits
    }

    void DecodeColorBlock(const uint8_t* blk, bool bc1, Rgba out[16])
    {
        int c0 = blk[0] | blk[1] << 8, c1 = blk[2] | blk[3] << 8;
        Rgba p[4];
        p[0] = { Widen(c0 >> 11, 5), Widen((c0 >> 5) & 63, 6), Widen(c0 & 31, 5), 255 };
        p[1] = { Widen(c1 >> 11, 5), Widen((c1 >> 5) & 63, 6), Widen(c1 & 31, 5), 255 };
        if (!bc1 || c0 > c1)
        {
            p[2] = { (2 * p[0].r + p[1].r) / 3, (2 * p[0].g + p[1].g) / 3, (2 * p[0].b + p[1].b) / 3, 255 };
            p[3] = { (p[0].r + 2 * p[1].r) / 3, (p[0].g + 2 * p[1].g) / 3, (p[0].b + 2 * p[1].b) / 3, 255 };
        }
        else
        {
            p[2] = { (p[0].r + p[1].r) / 2, (p[0].g + p[1].g) / 2, (p[0].b + p[1].b) / 2, 255 };
            p[3] = { 0, 0, 0, 0 };
        }
        for (int i = 0; i < 16; i++)
            out[i] = p[(blk[4 + i / 4] >> (2 * (i % 4))) & 3];
    }

    void DecodeBc4(const uint8_t* blk, int out[16])
    {
        int a0 = blk[0], a1 = blk[1], v[8] = { a0, a1 };
        if (a0 > a1)
            for (int k = 1; k <= 6; k++)
                v[k + 1] = ((7 - k) * a0 + k * a1) / 7;
        else
        {
            for (int k = 1; k <= 4; k++)
                v[k + 1] = ((5 - k) * a0 + k * a1) / 5;
            v[6] = 0;
            v[7] = 255;
        }
        uint64_t bits = 0;
        for (int k = 0; k < 6; k++)
            bits |= uint64_t(blk[2 + k]) << (8 * k);
        for (int i = 0; i < 16; i++)
            out[i] = v[(bits >> (3 * i)) & 7];
    }

    // kind 5 BC1, 6 BC2, 7 BC3 -> RGBA8 words; 8 BC5 -> RG8 (low 16 bits).
    void CpuDecode(uint32_t kind, const uint8_t* blk, uint32_t out[16])
    {
        Rgba c[16];
        int a[16], g[16];
        switch (kind)
        {
        case 5:
            DecodeColorBlock(blk, true, c);
            break;
        case 6:
            DecodeColorBlock(blk + 8, false, c);
            for (int i = 0; i < 16; i++)
                c[i].a = ((blk[i / 2] >> (4 * (i % 2))) & 15) * 17;
            break;
        case 7:
            DecodeColorBlock(blk + 8, false, c);
            DecodeBc4(blk, a);
            for (int i = 0; i < 16; i++)
                c[i].a = a[i];
            break;
        case 8:
            DecodeBc4(blk, a);
            DecodeBc4(blk + 8, g);
            for (int i = 0; i < 16; i++)
                out[i] = uint32_t(a[i]) | uint32_t(g[i]) << 8;
            return;
        }
        for (int i = 0; i < 16; i++)
            out[i] = uint32_t(c[i].r) | uint32_t(c[i].g) << 8 | uint32_t(c[i].b) << 16 | uint32_t(c[i].a) << 24;
    }

    // Blocks of 16 bytes (BC1 uses the first 8): random, then edge cases.
    std::vector<uint8_t> MakeBlocks(uint32_t kind, uint32_t count)
    {
        std::mt19937 rng(1234 + kind);
        std::vector<uint8_t> b(size_t(count) * 16);
        for (uint8_t& v : b)
            v = uint8_t(rng());
        auto set16 = [&](uint32_t block, int at, int v) { b[block * 16 + at] = uint8_t(v); b[block * 16 + at + 1] = uint8_t(v >> 8); };
        int colorAt = kind == 5 ? 0 : 8;
        // Equal colour endpoints (BC1: 3-colour mode), c0 < c1, c0 > c1 at
        // the extremes, every index 3.
        set16(0, colorAt, 0x1234), set16(0, colorAt + 2, 0x1234);
        set16(1, colorAt, 0x0001), set16(1, colorAt + 2, 0xFFFF);
        set16(2, colorAt, 0xFFFF), set16(2, colorAt + 2, 0x0000);
        for (int k = 0; k < 4; k++)
            b[3 * 16 + colorAt + 4 + k] = 0xFF, b[1 * 16 + colorAt + 4 + k] = 0xFF;
        if (kind == 7 || kind == 8)
        {
            // BC4: a0 == a1, a0 < a1 (0 and 255 entries), a0 > a1, all indices 7.
            b[4 * 16] = 77, b[4 * 16 + 1] = 77;
            b[5 * 16] = 10, b[5 * 16 + 1] = 200;
            b[6 * 16] = 255, b[6 * 16 + 1] = 0;
            for (int k = 2; k < 8; k++)
                b[7 * 16 + k] = 0xFF, b[5 * 16 + k] = 0xFF;
            if (kind == 8)
                b[8 * 16 + 8] = 3, b[8 * 16 + 9] = 250;
        }
        return b;
    }

    std::string Read(const char* path)
    {
        std::ifstream in(path, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }

    // ---- The GPU side.
    const char* kShader = R"(#version 460
layout(local_size_x = 64) in;
layout(std430, binding = 0) readonly buffer Blocks { uvec4 blocks[]; };
layout(std430, binding = 1) writeonly buffer Texels { uint texels[]; };
layout(push_constant) uniform P { uint kind, count; } p;
)" GLSL_BC_DECODE R"(
void main()
{
    uint b = gl_GlobalInvocationID.x;
    if (b >= p.count) return;
    for (uint i = 0u; i < 16u; i++)
        texels[b * 16u + i] = bcTexel(p.kind, blocks[b], i);
}
)";

    std::vector<uint32_t> Compile(std::string& log)
    {
        glslang_initialize_process();
        glslang_input_t input{};
        input.language = GLSLANG_SOURCE_GLSL;
        input.stage = GLSLANG_STAGE_COMPUTE;
        input.client = GLSLANG_CLIENT_VULKAN;
        input.client_version = GLSLANG_TARGET_VULKAN_1_2;
        input.target_language = GLSLANG_TARGET_SPV;
        input.target_language_version = GLSLANG_TARGET_SPV_1_5;
        input.code = kShader;
        input.default_version = 460;
        input.default_profile = GLSLANG_NO_PROFILE;
        input.messages = glslang_messages_t(GLSLANG_MSG_SPV_RULES_BIT | GLSLANG_MSG_VULKAN_RULES_BIT);
        input.resource = glslang_default_resource();
        std::vector<uint32_t> spirv;
        glslang_shader_t* shader = glslang_shader_create(&input);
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
        glslang_finalize_process();
        return spirv;
    }

    struct Gpu
    {
        VkInstance instance = VK_NULL_HANDLE;
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        VkQueue queue = VK_NULL_HANDLE;
        uint32_t family = 0;
        VkPhysicalDeviceProperties props{};
        bool bc = false;

        bool Open()
        {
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
            VkPhysicalDeviceFeatures features{};
            vkGetPhysicalDeviceFeatures(physical, &features);
            bc = features.textureCompressionBC;
            uint32_t families = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, nullptr);
            std::vector<VkQueueFamilyProperties> fp(families);
            vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, fp.data());
            for (family = 0; family < families && !(fp[family].queueFlags & VK_QUEUE_COMPUTE_BIT); family++) {}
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
            return true;
        }

        struct Buffer
        {
            VkBuffer buffer = VK_NULL_HANDLE;
            VkDeviceMemory memory = VK_NULL_HANDLE;
            void* mapped = nullptr;
        };

        bool MakeBuffer(VkDeviceSize size, Buffer& out)
        {
            VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
            bci.size = size;
            bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
            if (vkCreateBuffer(device, &bci, nullptr, &out.buffer) != VK_SUCCESS)
                return false;
            VkMemoryRequirements req;
            vkGetBufferMemoryRequirements(device, out.buffer, &req);
            VkPhysicalDeviceMemoryProperties mp;
            vkGetPhysicalDeviceMemoryProperties(physical, &mp);
            uint32_t type = 0;
            const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            for (; type < mp.memoryTypeCount; type++)
                if ((req.memoryTypeBits & (1u << type)) && (mp.memoryTypes[type].propertyFlags & want) == want)
                    break;
            if (type == mp.memoryTypeCount)
                return false;
            VkMemoryAllocateInfo mai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, type };
            return vkAllocateMemory(device, &mai, nullptr, &out.memory) == VK_SUCCESS &&
                vkBindBufferMemory(device, out.buffer, out.memory, 0) == VK_SUCCESS &&
                vkMapMemory(device, out.memory, 0, VK_WHOLE_SIZE, 0, &out.mapped) == VK_SUCCESS;
        }

        // Decodes `count` blocks of `kind` with the shader: 16 words a block.
        bool Run(const std::vector<uint32_t>& spirv, uint32_t kind, const std::vector<uint8_t>& blocks, uint32_t count,
            std::vector<uint32_t>& texels)
        {
            Buffer in, out;
            if (!MakeBuffer(blocks.size(), in) || !MakeBuffer(VkDeviceSize(count) * 64, out))
                return false;
            memcpy(in.mapped, blocks.data(), blocks.size());
            memset(out.mapped, 0xCD, size_t(count) * 64);
            VkDescriptorSetLayoutBinding bindings[2] = {
                { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
                { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            };
            VkDescriptorSetLayoutCreateInfo dl{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 2, bindings };
            VkDescriptorSetLayout setLayout;
            vkCreateDescriptorSetLayout(device, &dl, nullptr, &setLayout);
            VkPushConstantRange range{ VK_SHADER_STAGE_COMPUTE_BIT, 0, 8 };
            VkPipelineLayoutCreateInfo pl{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &setLayout, 1, &range };
            VkPipelineLayout layout;
            vkCreatePipelineLayout(device, &pl, nullptr, &layout);
            VkShaderModuleCreateInfo sm{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, spirv.size() * 4, spirv.data() };
            VkShaderModule module;
            if (vkCreateShaderModule(device, &sm, nullptr, &module) != VK_SUCCESS)
                return false;
            VkComputePipelineCreateInfo cp{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
            cp.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main" };
            cp.layout = layout;
            VkPipeline pipeline;
            if (vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cp, nullptr, &pipeline) != VK_SUCCESS)
                return false;
            VkDescriptorPoolSize ps{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 };
            VkDescriptorPoolCreateInfo dp{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1, 1, &ps };
            VkDescriptorPool pool;
            vkCreateDescriptorPool(device, &dp, nullptr, &pool);
            VkDescriptorSetAllocateInfo da{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool, 1, &setLayout };
            VkDescriptorSet set;
            vkAllocateDescriptorSets(device, &da, &set);
            VkDescriptorBufferInfo bi[2] = { { in.buffer, 0, VK_WHOLE_SIZE }, { out.buffer, 0, VK_WHOLE_SIZE } };
            VkWriteDescriptorSet w[2] = {
                { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bi[0], nullptr },
                { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bi[1], nullptr },
            };
            vkUpdateDescriptorSets(device, 2, w, 0, nullptr);
            VkCommandPoolCreateInfo cpi{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, 0, family };
            VkCommandPool cmdPool;
            vkCreateCommandPool(device, &cpi, nullptr, &cmdPool);
            VkCommandBufferAllocateInfo cai{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
            VkCommandBuffer cmd;
            vkAllocateCommandBuffers(device, &cai, &cmd);
            VkCommandBufferBeginInfo begin{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
            vkBeginCommandBuffer(cmd, &begin);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
            uint32_t pc[2] = { kind, count };
            vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 8, pc);
            vkCmdDispatch(cmd, (count + 63) / 64, 1, 1);
            VkMemoryBarrier mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT };
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
            vkEndCommandBuffer(cmd);
            VkSubmitInfo si{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
            si.commandBufferCount = 1;
            si.pCommandBuffers = &cmd;
            bool ok = vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(queue) == VK_SUCCESS;
            texels.assign(static_cast<uint32_t*>(out.mapped), static_cast<uint32_t*>(out.mapped) + size_t(count) * 16);
            vkDestroyCommandPool(device, cmdPool, nullptr);
            vkDestroyDescriptorPool(device, pool, nullptr);
            vkDestroyPipeline(device, pipeline, nullptr);
            vkDestroyShaderModule(device, module, nullptr);
            vkDestroyPipelineLayout(device, layout, nullptr);
            vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
            for (Buffer* b : { &in, &out })
            {
                vkDestroyBuffer(device, b->buffer, nullptr);
                vkFreeMemory(device, b->memory, nullptr);
            }
            return ok;
        }

        ~Gpu()
        {
            if (device)
                vkDestroyDevice(device, nullptr);
            if (instance)
                vkDestroyInstance(instance, nullptr);
        }
    };
}

int main(int argc, char** argv)
{
    // renderer.cpp: the untile shader takes this text, and BC formats are
    // decoded only where the device can't sample them.
    if (argc > 1)
    {
        std::string renderer = Read(argv[1]);
        // The untile shader's text in renderer.cpp, as written (its macro
        // parts, shared_memory_glsl.h's and the swap, hold neither place).
        size_t from = renderer.find("const char* kUntileGlsl = R\"(");
        size_t to = from == std::string::npos ? from : renderer.find("\n)\";", from);
        CHECK(from != std::string::npos && to != std::string::npos, "renderer.cpp has kUntileGlsl");
        if (from != std::string::npos && to != std::string::npos)
        {
            std::string untile = renderer.substr(from, to + 1 - from);
            auto count = [&](const char* what) {
                int n = 0;
                for (size_t at = untile.find(what); at != std::string::npos; at = untile.find(what, at + 1))
                    n++;
                return n;
            };
            CHECK(count(gpu::kBcSpliceMain) == 1, "kUntileGlsl has its main() once (%d)", count(gpu::kBcSpliceMain));
            CHECK(count(gpu::kBcSpliceRow) == 1, "kUntileGlsl has the staging row's line once (%d)", count(gpu::kBcSpliceRow));
            std::string spliced = gpu::SpliceBcDecode(untile);
            CHECK(!spliced.empty() && spliced.find("bcTexel(p.convert, w, j * 4u + i)") > spliced.find("uint bcTexel(uint kind") &&
                    spliced.find("uint bcTexel(uint kind") < spliced.find(gpu::kBcSpliceMain),
                "SpliceBcDecode puts the functions before main() and the block decode in it");
        }
        CHECK(renderer.find("gpu::SpliceBcDecode(kUntileGlsl)") != std::string::npos, "CreateUntilePipeline splices the decode in");
        CHECK(renderer.find("(s_bcDecodeEnv != 1 && BcSampled(fi.vk))") != std::string::npos, "BC is decoded only where it can't be sampled");
        CHECK(renderer.find("BcDecode(fi);") != std::string::npos, "the texture path applies BcDecode");
        CHECK(gpu::SpliceBcDecode("void main()\n{\n}\n").empty(), "SpliceBcDecode refuses a shader without its two places");
    }

    // The CPU decoder on hand-made blocks (so it is itself checked).
    {
        uint8_t blk[16] = { 0x00, 0xF8, 0x1F, 0x00, 0xE4, 0xE4, 0xE4, 0xE4 };  // c0 red > c1 blue, indices 0,1,2,3
        uint32_t t[16];
        CpuDecode(5, blk, t);
        CHECK(t[0] == 0xFF0000FFu && t[1] == 0xFFFF0000u, "BC1 endpoints %08X %08X", t[0], t[1]);
        CHECK(t[2] == 0xFF5500AAu && t[3] == 0xFFAA0055u, "BC1 thirds %08X %08X", t[2], t[3]);
        uint8_t three[8] = { 0x1F, 0x00, 0x00, 0xF8, 0xE4, 0xE4, 0xE4, 0xE4 };  // c0 blue < c1 red: 3 colours + transparent
        CpuDecode(5, three, t);
        CHECK(t[2] == 0xFF7F007Fu && t[3] == 0u, "BC1 3-colour %08X %08X", t[2], t[3]);
        uint8_t bc4[16] = { 10, 200, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };  // a0 < a1, index 7: 255
        int a[16];
        DecodeBc4(bc4, a);
        CHECK(a[0] == 255 && a[15] == 255, "BC4 index 7 with a0 <= a1 is 255: %d", a[0]);
    }

    std::string log;
    std::vector<uint32_t> spirv = Compile(log);
    CHECK(!spirv.empty(), "the BC decode GLSL compiles: %s", log.c_str());

    Gpu gpu;
    if (spirv.empty() || !gpu.Open())
    {
        printf("bc_decode_test: no Vulkan device here: CPU checks only\n");
    }
    else
    {
        printf("bc_decode_test: %s (textureCompressionBC %d)\n", gpu.props.deviceName, int(gpu.bc));
        const uint32_t count = 64 * 64;  // a 256x256 texture's blocks, per format
        const char* names[] = { "BC1", "BC2", "BC3", "BC5" };
        for (uint32_t kind = 5; kind <= 8; kind++)
        {
            std::vector<uint8_t> blocks = MakeBlocks(kind, count);
            std::vector<uint32_t> texels;
            bool ran = gpu.Run(spirv, kind, blocks, count, texels);
            CHECK(ran, "%s: the decode ran", names[kind - 5]);
            if (!ran)
                continue;
            uint32_t mismatches = 0;
            for (uint32_t b = 0; b < count; b++)
            {
                uint32_t want[16];
                CpuDecode(kind, &blocks[size_t(b) * 16], want);
                for (int i = 0; i < 16; i++)
                {
                    uint32_t got = texels[size_t(b) * 16 + i];
                    if (kind == 8)
                        got &= 0xFFFF;
                    if (got != want[i] && mismatches++ < 5)
                        fprintf(stderr, "FAIL %s block %u texel %d: GPU %08X, CPU %08X\n", names[kind - 5], b, i, got, want[i]);
                }
            }
            if (mismatches)
                s_failures++;
            printf("%s: %u texels, %u differ from the CPU decoder\n", names[kind - 5], count * 16, mismatches);
        }
    }
    if (s_failures)
    {
        fprintf(stderr, "bc_decode_test: %d failure(s)\n", s_failures);
        return 1;
    }
    printf("bc_decode_test: OK\n");
    return 0;
}
