#include "sharpen.h"

#ifdef MW2_HAVE_VULKAN
#include "util.h"
#include "../../env.h"
#include "../../log.h"

#include <algorithm>
#include <atomic>
#include <iterator>
#include <mutex>
#include <vector>

namespace
{
#include "shaders/easu_shaders.inc"
#include "shaders/sharpen_shaders.inc"

    // At least the presenter's frames in flight: each has its own descriptor set.
    constexpr uint32_t kSlots = 4;
    // The most passes a frame goes through: smoothed, enlarged, sharpened.
    constexpr uint32_t kPasses = 3;
    // The sharpening after the enlargement where MW2_SHARPEN says nothing: a
    // quarter of a stop from the filter's most (exp2(-2 * (1 - 0.88))).
    constexpr uint32_t kFsrSharpen = 88;

    // shaders/sharpen.frag's push constants.
    struct Push
    {
        float place[4];
        float params[4];
    };

    // The percent asked for. Unread until the first frame, which takes the
    // environment's.
    constexpr uint32_t kUnread = UINT32_MAX;
    std::atomic<uint32_t> g_percent{ kUnread };

    struct View
    {
        VkImage image;
        VkImageView view;
    };

    // An image between two passes, of the target's format.
    struct Between
    {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkExtent2D extent{};
    };

    struct State
    {
        VkDevice device = VK_NULL_HANDLE;
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
        VkPipelineLayout layout = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;   // sharpen.frag: RCAS, or the edge smoothing
        VkPipeline enlarge = VK_NULL_HANDLE;    // easu.frag
        VkSampler sampler = VK_NULL_HANDLE;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet sets[kSlots * kPasses]{};
        PFN_vkCmdBeginRenderingKHR beginRendering = nullptr;
        PFN_vkCmdEndRenderingKHR endRendering = nullptr;
        std::vector<View> frames, targets;
        Between smoothed, enlarged;
        std::vector<Between> retired;   // of another size, a frame in flight's still
        uint32_t said = 0;   // the way the log last named
    };
    State g;
    // The enlargement could not be made: the frame goes the way it did without.
    bool g_noFsr = false;
    // Record on the window's thread against ForgetFrames on the renderer's.
    std::mutex g_lock;
    // A format the pipeline could not be made for, not tried again.
    VkFormat g_failed = VK_FORMAT_UNDEFINED;

    bool Check(VkResult result, const char* what)
    {
        if (result == VK_SUCCESS) return true;
        LOGW("vulkan: the frame's sharpening: %s failed (%d)", what, int(result));
        return false;
    }

    // MW2_FSR=1: a frame smaller than its place in the window is enlarged to
    // it by FSR 1's EASU (shaders/easu.frag) and sharpened there by its RCAS,
    // instead of stretched linearly: the Switch 2 launcher's Upscaling, on
    // there unless it says otherwise.
    bool Enlarging()
    {
        static const bool on = env::Flag("MW2_FSR");
        return on;
    }

    uint32_t Percent()
    {
        uint32_t percent = g_percent.load(std::memory_order_relaxed);
        if (percent != kUnread) return percent;
        const uint32_t environment =
            uint32_t(std::min<uint64_t>(env::Number("MW2_SHARPEN", Enlarging() ? kFsrSharpen : 0), 100));
        // One set meanwhile (Set) stands.
        g_percent.compare_exchange_strong(percent, environment, std::memory_order_relaxed);
        return g_percent.load(std::memory_order_relaxed);
    }

    // MW2_FXAA=1: the frame's edges smoothed on its way to the window, in
    // place of the sharpening, or before the enlargement (shaders/
    // sharpen.frag's Smoothed): the Switch 2 launcher's Anti-aliasing. Off
    // unless asked for.
    bool Smoothing()
    {
        static const bool on = env::Flag("MW2_FXAA");
        return on;
    }

    template <size_t N>
    VkShaderModule Module(const uint32_t (&words)[N])
    {
        VkShaderModuleCreateInfo info{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
        info.codeSize = sizeof words;
        info.pCode = words;
        VkShaderModule module = VK_NULL_HANDLE;
        Check(vkCreateShaderModule(g.device, &info, nullptr, &module), "a shader");
        return module;
    }

    bool MakeLayout()
    {
        VkDescriptorSetLayoutBinding binding{};
        binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo setInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        setInfo.bindingCount = 1;
        setInfo.pBindings = &binding;
        if (!Check(vkCreateDescriptorSetLayout(g.device, &setInfo, nullptr, &g.setLayout), "the set layout"))
            return false;

        VkPushConstantRange range{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push) };
        VkPipelineLayoutCreateInfo layoutInfo{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &g.setLayout;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &range;
        return Check(vkCreatePipelineLayout(g.device, &layoutInfo, nullptr, &g.layout), "the pipeline layout");
    }

    template <size_t N>
    bool MakePipeline(const uint32_t (&words)[N], VkPipeline& pipeline)
    {
        const VkShaderModule vertex = Module(kSharpenVertex), fragment = Module(words);
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vertex;
        stages[0].pName = "main";
        stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragment;
        stages[1].pName = "main";

        VkPipelineVertexInputStateCreateInfo input{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        VkPipelineInputAssemblyStateCreateInfo assembly{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo multisample{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState attachment{};
        attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                    VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo blend{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
        blend.attachmentCount = 1;
        blend.pAttachments = &attachment;
        const VkDynamicState dynamics[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamic{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = dynamics;
        VkPipelineRenderingCreateInfoKHR rendering{ VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR };
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachmentFormats = &g.format;

        VkGraphicsPipelineCreateInfo info{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        info.pNext = &rendering;
        info.stageCount = 2;
        info.pStages = stages;
        info.pVertexInputState = &input;
        info.pInputAssemblyState = &assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &multisample;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = g.layout;
        const bool made = vertex && fragment &&
            Check(vkCreateGraphicsPipelines(g.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline), "the pipeline");
        if (vertex) vkDestroyShaderModule(g.device, vertex, nullptr);
        if (fragment) vkDestroyShaderModule(g.device, fragment, nullptr);
        return made;
    }

    bool MakeDescriptors()
    {
        VkSamplerCreateInfo sampler{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
        sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (!Check(vkCreateSampler(g.device, &sampler, nullptr, &g.sampler), "the sampler")) return false;

        VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSlots * kPasses };
        VkDescriptorPoolCreateInfo poolInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        poolInfo.maxSets = kSlots * kPasses;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = &size;
        if (!Check(vkCreateDescriptorPool(g.device, &poolInfo, nullptr, &g.pool), "the descriptor pool")) return false;
        VkDescriptorSetLayout layouts[kSlots * kPasses];
        std::fill(std::begin(layouts), std::end(layouts), g.setLayout);
        VkDescriptorSetAllocateInfo allocate{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        allocate.descriptorPool = g.pool;
        allocate.descriptorSetCount = kSlots * kPasses;
        allocate.pSetLayouts = layouts;
        return Check(vkAllocateDescriptorSets(g.device, &allocate, g.sets), "the descriptor sets");
    }

    void DestroyViews(std::vector<View>& views)
    {
        for (const View& view : views) vkDestroyImageView(g.device, view.view, nullptr);
        views.clear();
    }

    void DestroyBetween(Between& between)
    {
        if (between.view) vkDestroyImageView(g.device, between.view, nullptr);
        if (between.image) vkDestroyImage(g.device, between.image, nullptr);
        if (between.memory) vkFreeMemory(g.device, between.memory, nullptr);
        between = Between{};
    }

    // With no frame in flight, as the views they are drawn beside.
    void DestroyRetired()
    {
        for (Between& between : g.retired) DestroyBetween(between);
        g.retired.clear();
    }

    // `between` at this size. One of another size may be in a frame still in
    // flight: it is kept until the swapchain goes.
    bool Fit(Between& between, VkPhysicalDevice physical, VkExtent2D extent)
    {
        if (between.view && between.extent.width == extent.width && between.extent.height == extent.height) return true;
        if (between.image) g.retired.push_back(between);
        between = Between{};
        between.extent = extent;
        VkImageCreateInfo info{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = g.format;
        info.extent = { extent.width, extent.height, 1 };
        info.mipLevels = 1;
        info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (!Check(vkCreateImage(g.device, &info, nullptr, &between.image), "an image between passes"))
        {
            between = Between{};
            return false;
        }
        VkMemoryRequirements needs{};
        vkGetImageMemoryRequirements(g.device, between.image, &needs);
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(physical, &memory);
        VkMemoryAllocateInfo allocate{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        allocate.allocationSize = needs.size;
        allocate.memoryTypeIndex = UINT32_MAX;
        for (uint32_t i = 0; i < memory.memoryTypeCount && allocate.memoryTypeIndex == UINT32_MAX; i++)
            if ((needs.memoryTypeBits >> i & 1) &&
                (memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
                allocate.memoryTypeIndex = i;
        VkImageViewCreateInfo view{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        view.image = between.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = g.format;
        view.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        if (allocate.memoryTypeIndex != UINT32_MAX &&
            Check(vkAllocateMemory(g.device, &allocate, nullptr, &between.memory), "an image's memory") &&
            Check(vkBindImageMemory(g.device, between.image, between.memory, 0), "an image's memory") &&
            Check(vkCreateImageView(g.device, &view, nullptr, &between.view), "an image's view"))
            return true;
        DestroyBetween(between);
        return false;
    }

    void DestroyAll()
    {
        if (!g.device) return;
        DestroyRetired();
        DestroyBetween(g.smoothed);
        DestroyBetween(g.enlarged);
        DestroyViews(g.frames);
        DestroyViews(g.targets);
        if (g.pool) vkDestroyDescriptorPool(g.device, g.pool, nullptr);
        if (g.sampler) vkDestroySampler(g.device, g.sampler, nullptr);
        if (g.pipeline) vkDestroyPipeline(g.device, g.pipeline, nullptr);
        if (g.enlarge) vkDestroyPipeline(g.device, g.enlarge, nullptr);
        if (g.layout) vkDestroyPipelineLayout(g.device, g.layout, nullptr);
        if (g.setLayout) vkDestroyDescriptorSetLayout(g.device, g.setLayout, nullptr);
        g = State{};
    }

    // For the swapchain's format, on the presenter's device.
    bool Create(VkDevice device, VkFormat format)
    {
        if (g.pipeline && g.format == format) return true;
        if (format == g_failed) return false;
        DestroyAll();
        g.device = device;
        g.format = format;
        g.beginRendering = PFN_vkCmdBeginRenderingKHR(vkGetDeviceProcAddr(device, "vkCmdBeginRenderingKHR"));
        g.endRendering = PFN_vkCmdEndRenderingKHR(vkGetDeviceProcAddr(device, "vkCmdEndRenderingKHR"));
        if (!g.beginRendering || !g.endRendering || !MakeLayout() ||
            !MakePipeline(kSharpenFragment, g.pipeline) || !MakeDescriptors())
        {
            LOGW("vulkan: the frame is copied to the window unsharpened (MW2_SHARPEN needs dynamic rendering)");
            DestroyAll();
            g_failed = format;
            return false;
        }
        if (Enlarging() && !MakePipeline(kEasuFragment, g.enlarge)) g_noFsr = true;
        return true;
    }

    // One pass: `from`, in SHADER_READ_ONLY, through `pipeline` into `place`
    // of `to`, which is in COLOR_ATTACHMENT. `bars`: `to` is the window's, and
    // what is around the place is black.
    void Pass(VkCommandBuffer commands, VkDescriptorSet set, VkPipeline pipeline, VkImageView from, VkImageView to,
              VkExtent2D extent, const VkRect2D& place, bool bars, float strength, bool smoothing)
    {
        VkDescriptorImageInfo image{ g.sampler, from, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet write{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        write.dstSet = set;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &image;
        vkUpdateDescriptorSets(g.device, 1, &write, 0, nullptr);

        VkRenderingAttachmentInfoKHR attachment{ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR };
        attachment.imageView = to;
        attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        // Black bars around the frame, where the window is another shape.
        attachment.loadOp = bars ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfoKHR rendering{ VK_STRUCTURE_TYPE_RENDERING_INFO_KHR };
        rendering.renderArea = { { 0, 0 }, extent };
        rendering.layerCount = 1;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &attachment;
        g.beginRendering(commands, &rendering);

        const VkViewport viewport{ float(place.offset.x), float(place.offset.y), float(place.extent.width),
                                   float(place.extent.height), 0, 1 };
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdSetViewport(commands, 0, 1, &viewport);
        vkCmdSetScissor(commands, 0, 1, &place);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &set, 0, nullptr);
        const Push push{
            { float(place.offset.x), float(place.offset.y), 1.0f / float(place.extent.width),
              1.0f / float(place.extent.height) },
            { strength, smoothing ? 1.0f : 0.0f, 0, 0 },
        };
        vkCmdPushConstants(commands, g.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
        vkCmdDraw(commands, 3, 1, 0, 0);
        g.endRendering(commands);
    }

    // `between` opened to be drawn into, after the frame before it has read it,
    // and closed for the next pass to read.
    void Open(VkCommandBuffer commands, const Between& between)
    {
        vk::util::Barrier(commands, between.image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    }
    void Close(VkCommandBuffer commands, const Between& between)
    {
        vk::util::Barrier(commands, between.image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    }

    VkImageView ViewOf(std::vector<View>& views, VkImage image, VkFormat format)
    {
        for (const View& view : views)
            if (view.image == image) return view.view;
        VkImageViewCreateInfo info{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        info.image = image;
        info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        info.format = format;
        info.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        VkImageView view = VK_NULL_HANDLE;
        if (!Check(vkCreateImageView(g.device, &info, nullptr, &view), "a view")) return VK_NULL_HANDLE;
        views.push_back({ image, view });
        return view;
    }
}

void vk::sharpen::Set(uint32_t percent)
{
    g_percent.store(std::min(percent, 100u), std::memory_order_relaxed);
}

bool vk::sharpen::Record(const Draw& draw)
{
    const uint32_t percent = Percent();
    const bool smoothing = Smoothing();
    if (draw.slot >= kSlots || draw.to.x <= draw.from.x || draw.to.y <= draw.from.y) return false;
    const VkRect2D place{ draw.from, { uint32_t(draw.to.x - draw.from.x), uint32_t(draw.to.y - draw.from.y) } };
    std::lock_guard lock(g_lock);
    // Only up: a frame drawn as large as its place, or larger (MW2_SCALE), is
    // taken there as it was without.
    const bool larger = Enlarging() && place.extent.width > draw.frameExtent.width &&
                        place.extent.height > draw.frameExtent.height;
    bool fsr = larger && !g_noFsr;
    // MW2_SHARPEN's, but for the enlargement's own where that is not made.
    const uint32_t sharpening = larger || env::Text("MW2_SHARPEN") || !Enlarging() ? percent : 0;
    if (!fsr && !smoothing && !sharpening)
    {
        if (g.said && g.device) LOGI("sharpen: the frame is copied to the window as it is");
        g.said = 0;
        return false;
    }
    if (!Create(draw.device, draw.targetFormat)) return false;
    fsr = fsr && !g_noFsr;
    if (fsr && ((smoothing && !Fit(g.smoothed, draw.physical, draw.frameExtent)) ||
                (sharpening && !Fit(g.enlarged, draw.physical, place.extent))))
    {
        LOGW("sharpen: the frame is not enlarged with FSR 1 (MW2_FSR): no image for it");
        g_noFsr = true;
        fsr = false;
    }
    const VkImageView frame = ViewOf(g.frames, draw.frame, kFrameFormat);
    const VkImageView target = ViewOf(g.targets, draw.target, draw.targetFormat);
    if (!frame || !target) return false;

    const uint32_t way = 1 | sharpening << 1 | uint32_t(smoothing) << 8 | uint32_t(fsr) << 9;
    if (g.said != way)
    {
        g.said = way;
        if (fsr)
            LOGI("sharpen: the %ux%u frame is enlarged to %ux%u with FSR 1%s, sharpened %u%% (MW2_FSR)",
                 draw.frameExtent.width, draw.frameExtent.height, place.extent.width, place.extent.height,
                 smoothing ? ", its edges smoothed first (MW2_FXAA)" : "", sharpening);
        else if (smoothing) LOGI("sharpen: the frame goes to the window with its edges smoothed (MW2_FXAA)");
        else LOGI("sharpen: the frame goes to the window sharpened, %u%%", sharpening);
    }

    const VkCommandBuffer commands = draw.commands;
    const VkDescriptorSet* const sets = &g.sets[draw.slot * kPasses];
    vk::util::Barrier(commands, draw.frame, VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    vk::util::Barrier(commands, draw.target, VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    const float strength = float(sharpening) / 100.0f;
    if (fsr)
    {
        VkImageView from = frame;
        if (smoothing)
        {
            Open(commands, g.smoothed);
            Pass(commands, sets[0], g.pipeline, from, g.smoothed.view, g.smoothed.extent,
                 { { 0, 0 }, g.smoothed.extent }, false, 0.0f, true);
            Close(commands, g.smoothed);
            from = g.smoothed.view;
        }
        if (sharpening)
        {
            Open(commands, g.enlarged);
            Pass(commands, sets[1], g.enlarge, from, g.enlarged.view, g.enlarged.extent,
                 { { 0, 0 }, g.enlarged.extent }, false, 0.0f, false);
            Close(commands, g.enlarged);
            Pass(commands, sets[2], g.pipeline, g.enlarged.view, target, draw.extent, place, true, strength, false);
        }
        else Pass(commands, sets[1], g.enlarge, from, target, draw.extent, place, true, 0.0f, false);
    }
    else Pass(commands, sets[0], g.pipeline, frame, target, draw.extent, place, true, strength, smoothing);

    vk::util::Barrier(commands, draw.target, VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    vk::util::Barrier(commands, draw.frame, VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    return true;
}

void vk::sharpen::ForgetFrames()
{
    std::lock_guard lock(g_lock);
    if (g.device) DestroyViews(g.frames);
}

void vk::sharpen::ForgetTargets()
{
    std::lock_guard lock(g_lock);
    if (!g.device) return;
    DestroyViews(g.targets);
    DestroyRetired();
}

void vk::sharpen::Destroy()
{
    std::lock_guard lock(g_lock);
    DestroyAll();
}
#endif
