/* Local swapchain semaphore ownership. The caller must retire GPU use before
 * Destroy. */
#ifndef VULKAN_SWAPCHAIN_SYNC_H
#define VULKAN_SWAPCHAIN_SYNC_H

#include <cstdint>
#include <vector>
#include <vulkan/vulkan_core.h>

namespace vulkan_swapchain {

// Acquire slots belong to consuming graphics submissions. Present semaphores
// belong to actual swapchain images, independently of the frame slot/count.
class Sync {
public:
  Sync() = default;
  Sync(const Sync &) = delete;
  Sync &operator=(const Sync &) = delete;

  VkResult Create(VkDevice device, uint32_t frames, uint32_t images,
                  PFN_vkCreateSemaphore create,
                  PFN_vkDestroySemaphore destroy) {
    if (!acquire.empty() || !present.empty() || frames == 0 || images == 0) {
      return VK_ERROR_INITIALIZATION_FAILED;
    }
    acquire.resize(frames, VK_NULL_HANDLE);
    pending.resize(frames, false);
    present.resize(images, VK_NULL_HANDLE);
    const VkSemaphoreCreateInfo info = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
                                        nullptr, 0};
    for (auto *handles : {&acquire, &present}) {
      for (auto &handle : *handles) {
        const VkResult result = create(device, &info, nullptr, &handle);
        if (result != VK_SUCCESS) {
          handle = VK_NULL_HANDLE;
          Destroy(device, destroy);
          return result;
        }
      }
    }
    return VK_SUCCESS;
  }

  void Destroy(VkDevice device, PFN_vkDestroySemaphore destroy) {
    for (auto *handles : {&acquire, &present}) {
      for (auto handle : *handles) {
        if (handle != VK_NULL_HANDLE) {
          destroy(device, handle, nullptr);
        }
      }
      handles->clear();
    }
    pending.clear();
    slot = 0;
    image = UINT32_MAX;
    rebuild = false;
  }

  bool BeginAcquire() {
    image = UINT32_MAX;
    return pending.at(slot);
  }
  void AcquireSlotCompleted() { pending.at(slot) = false; }
  bool Acquired(VkResult result, uint32_t index) {
    image = UINT32_MAX;
    if ((result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) ||
        index >= present.size()) {
      return false;
    }
    image = index;
    rebuild = rebuild || result == VK_SUBOPTIMAL_KHR;
    return true;
  }
  void Submitted() { pending.at(slot) = true; }
  void Presented(VkResult result) {
    // OUT_OF_DATE still enqueues the presentation semaphore wait. Do not
    // recycle it by frame slot or treat that result as a cancelled wait.
    rebuild = rebuild || result == VK_SUBOPTIMAL_KHR ||
              result == VK_ERROR_OUT_OF_DATE_KHR;
    image = UINT32_MAX;
    slot = (slot + 1) % uint32_t(acquire.size());
  }
  VkSemaphore AcquireSemaphore() const { return acquire.at(slot); }
  VkSemaphore PresentSemaphore() const { return present.at(image); }
  uint32_t Slot() const { return slot; }
  uint32_t Image() const { return image; }
  bool NeedsRebuild() const { return rebuild; }

  static uint32_t RequestedImageCount(uint32_t requested, uint32_t minimum,
                                      uint32_t maximum) {
    const uint32_t count = requested < minimum ? minimum : requested;
    return maximum != 0 && count > maximum ? maximum : count;
  }

private:
  std::vector<VkSemaphore> acquire;
  std::vector<VkSemaphore> present;
  std::vector<bool> pending;
  uint32_t slot = 0;
  uint32_t image = UINT32_MAX;
  bool rebuild = false;
};

} // namespace vulkan_swapchain
#endif
