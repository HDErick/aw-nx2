#pragma once
// The frame rate on the screen (MW2_SHOW_FPS=1, the launcher's Frame rate
// counter): how many of the title's frames the display showed in the last
// second, the longest of them, and a bar for each of the last hundred frames'
// times -- green on time for 60, yellow for 30, red slower -- at the top left
// of the window. The presenter copies it over the swapchain image after the
// frame: a copy of a few tens of kilobytes a frame.
#ifdef MW2_HAVE_VULKAN
#include <cstdint>
#include <vulkan/vulkan.h>
namespace vk::hud
{
    bool On();
    // The frame the display is about to show; a serial seen before is the
    // same frame shown again, and not counted.
    void Shown(uint64_t serial);
    struct Draw
    {
        VkDevice device;
        VkPhysicalDevice physical;
        VkCommandBuffer commands;
        uint32_t slot;                // the presenter's frame in flight
        VkImage target;               // TRANSFER_DST, and left so
        VkFormat format;
        VkExtent2D extent;
    };
    void Record(const Draw& draw);

    // The start-up's loading bar (on by default on the Switch, MW2_LOADING_BAR
    // elsewhere; MW2_LOADING_BAR=0 leaves it out): while the title reads its
    // zones before play begins, how far the load has got
    // (loading_progress.h), and the driver's pipelines still to build, low
    // in the middle of the window. Gone for good once play has begun.
    bool LoadingOn();
    void RecordLoading(const Draw& draw);
    void Destroy(VkDevice device);
}
#endif
