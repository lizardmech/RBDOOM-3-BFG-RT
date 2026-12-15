#include "../VulkanSwapchainSync.h"
#include <algorithm>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>

namespace {
void Require(bool value, const char *reason) {
  if (!value) {
    throw std::runtime_error(reason);
  }
}
struct AllocationProbe {
  uint32_t attempts = 0;
  uint32_t failAt = UINT32_MAX;
  uintptr_t serial = 0;
  std::set<VkSemaphore> live;
  std::set<VkSemaphore> destroyed;
} probe;

VKAPI_ATTR VkResult VKAPI_CALL Create(VkDevice,
                                      const VkSemaphoreCreateInfo *info,
                                      const VkAllocationCallbacks *,
                                      VkSemaphore *semaphore) {
  Require(info->sType == VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO &&
              info->pNext == nullptr && info->flags == 0,
          "binary semaphore creation");
  if (probe.attempts++ == probe.failAt) {
    return VK_ERROR_OUT_OF_HOST_MEMORY;
  }
  *semaphore = reinterpret_cast<VkSemaphore>(++probe.serial);
  Require(probe.live.insert(*semaphore).second, "duplicate live handle");
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Destroy(VkDevice, VkSemaphore semaphore,
                                   const VkAllocationCallbacks *) {
  Require(probe.live.erase(semaphore) == 1, "invalid/double destruction");
  Require(probe.destroyed.insert(semaphore).second, "duplicate destruction");
}
void NewProbe() {
  Require(probe.live.empty(), "leaked semaphore from prior case");
  probe = {};
}

// Independent ordering oracle: a present wait remains owned by its last image
// until that image's reacquire dependency is consumed by graphics. Completion
// of an unrelated frame submission does not retire this presentation use.
struct PresentOracle {
  std::map<VkSemaphore, uint32_t> pending;
  uint32_t violations = 0;
  void ReacquireDependency(uint32_t image) {
    for (auto it = pending.begin(); it != pending.end();) {
      if (it->second == image) {
        it = pending.erase(it);
      } else {
        ++it;
      }
    }
  }
  void SignalAndPresent(VkSemaphore semaphore, uint32_t image) {
    if (pending.count(semaphore) != 0) {
      ++violations;
    }
    pending[semaphore] = image;
  }
};

void TestSequence(uint32_t frames, uint32_t images,
                  const std::vector<uint32_t> &sequence) {
  NewProbe();
  vulkan_swapchain::Sync sync;
  Require(sync.Create(VK_NULL_HANDLE, frames, images, Create, Destroy) ==
              VK_SUCCESS,
          "create sequence");
  Require(probe.live.size() == size_t(frames) + images,
          "separate frame/image sets");
  PresentOracle oracle;
  std::vector<bool> submitted(frames, false);
  std::vector<VkSemaphore> acquireBySlot(frames, VK_NULL_HANDLE);
  std::vector<VkSemaphore> presentByImage(images, VK_NULL_HANDLE);
  for (size_t i = 0; i < sequence.size(); ++i) {
    const uint32_t slot = uint32_t(i % frames);
    const uint32_t image = sequence[i];
    Require(sync.Slot() == slot && sync.BeginAcquire() == submitted[slot],
            "consuming submission required before acquire reuse");
    if (submitted[slot]) {
      sync.AcquireSlotCompleted();
    }
    Require(!sync.BeginAcquire(), "completed slot is reusable");
    const auto acquire = sync.AcquireSemaphore();
    if (acquireBySlot[slot] != VK_NULL_HANDLE) {
      Require(acquireBySlot[slot] == acquire, "acquire owned by slot");
    }
    acquireBySlot[slot] = acquire;
    Require(sync.Acquired(VK_SUCCESS, image), "successful acquire");
    const auto present = sync.PresentSemaphore();
    Require(acquire != present, "acquire and present must be distinct");
    if (presentByImage[image] != VK_NULL_HANDLE) {
      Require(presentByImage[image] == present,
              "present owned by acquired image");
    }
    presentByImage[image] = present;
    oracle.ReacquireDependency(image);
    oracle.SignalAndPresent(present, image);
    sync.Submitted();
    submitted[slot] = true;
    sync.Presented(VK_SUCCESS);
  }
  Require(oracle.violations == 0,
          "presentation semaphore reused before its image reacquired");
  sync.Destroy(VK_NULL_HANDLE, Destroy);
  Require(probe.live.empty(), "sequence teardown");
}

void TestLegacyFailureOracle() {
  PresentOracle legacy;
  // Exact initial diagnostic sequence: prior presentation image1's semaphore
  // is selected by the three-entry FIFO while the newly acquired image is2.
  const std::vector<uint32_t> sequence = {0, 1, 0, 2, 2};
  for (size_t i = 0; i < sequence.size(); ++i) {
    legacy.ReacquireDependency(sequence[i]);
    legacy.SignalAndPresent(reinterpret_cast<VkSemaphore>(uintptr_t(1 + i % 3)),
                            sequence[i]);
  }
  Require(legacy.violations == 1, "oracle must reproduce logged FIFO failure");
}

void TestResults() {
  NewProbe();
  vulkan_swapchain::Sync sync;
  Require(sync.Create(VK_NULL_HANDLE, 2, 3, Create, Destroy) == VK_SUCCESS,
          "create results");
  for (VkResult result : {VK_ERROR_OUT_OF_DATE_KHR, VK_ERROR_SURFACE_LOST_KHR,
                          VK_ERROR_DEVICE_LOST, VK_TIMEOUT, VK_NOT_READY}) {
    Require(!sync.BeginAcquire() && !sync.Acquired(result, 1),
            "failed acquire must not return an image");
    Require(sync.Image() == UINT32_MAX && sync.Slot() == 0,
            "failed acquire preserves slot, invalidates index");
    bool guarded = false;
    try {
      (void)sync.PresentSemaphore();
    } catch (const std::out_of_range &) {
      guarded = true;
    }
    Require(guarded, "failed acquire cannot select stale present semaphore");
  }
  Require(!sync.Acquired(VK_SUCCESS, 3), "reject corrupt image index");
  Require(sync.Acquired(VK_SUBOPTIMAL_KHR, 2) && sync.NeedsRebuild(),
          "suboptimal is successful, deferred rebuild");
  sync.Submitted();
  sync.Presented(VK_ERROR_OUT_OF_DATE_KHR);
  Require(sync.NeedsRebuild() && sync.Image() == UINT32_MAX && sync.Slot() == 1,
          "out-of-date present still submits its wait");
  sync.Destroy(VK_NULL_HANDLE, Destroy);
  Require(sync.Create(VK_NULL_HANDLE, 2, 2, Create, Destroy) == VK_SUCCESS,
          "recreate after out-of-date");
  Require(!sync.NeedsRebuild() && sync.Slot() == 0 && !sync.BeginAcquire(),
          "new generation resets state");
  Require(sync.Acquired(VK_SUCCESS, 0), "success after recreate");
  sync.Submitted();
  sync.Presented(VK_SUBOPTIMAL_KHR);
  Require(sync.NeedsRebuild(), "suboptimal present requests rebuild");
  sync.Destroy(VK_NULL_HANDLE, Destroy);
}

void TestAllocationAndResize() {
  for (uint32_t frames : {1u, 2u, 3u}) {
    for (uint32_t images : {2u, 3u, 5u}) {
      for (uint32_t fail = 0; fail < frames + images; ++fail) {
        NewProbe();
        probe.failAt = fail;
        vulkan_swapchain::Sync sync;
        Require(sync.Create(VK_NULL_HANDLE, frames, images, Create, Destroy) ==
                    VK_ERROR_OUT_OF_HOST_MEMORY,
                "partial creation failure propagated");
        Require(probe.live.empty() && probe.destroyed.size() == fail,
                "partial creation fully cleaned");
        sync.Destroy(VK_NULL_HANDLE, Destroy);
      }
    }
  }
  NewProbe();
  vulkan_swapchain::Sync sync;
  Require(sync.Create(VK_NULL_HANDLE, 0, 3, Create, Destroy) ==
              VK_ERROR_INITIALIZATION_FAILED,
          "zero frames rejected");
  Require(sync.Create(VK_NULL_HANDLE, 2, 0, Create, Destroy) ==
              VK_ERROR_INITIALIZATION_FAILED,
          "zero images rejected");
  for (uint32_t images : {3u, 2u, 5u, 2u}) {
    Require(sync.Create(VK_NULL_HANDLE, 2, images, Create, Destroy) ==
                VK_SUCCESS,
            "resize generation create");
    const auto live = probe.live;
    Require(sync.Create(VK_NULL_HANDLE, 2, images + 1, Create, Destroy) ==
                    VK_ERROR_INITIALIZATION_FAILED &&
                probe.live == live,
            "cannot overwrite live generation");
    Require(sync.Acquired(VK_SUCCESS, images - 1), "last actual image");
    sync.Submitted();
    sync.Presented(VK_SUCCESS);
    sync.Destroy(VK_NULL_HANDLE, Destroy);
    Require(probe.live.empty(),
            "count-changing resize destroys actual owned set");
  }
  sync.Destroy(VK_NULL_HANDLE, Destroy);
  Require(vulkan_swapchain::Sync::RequestedImageCount(1, 2, 0) == 2,
          "surface minimum");
  Require(vulkan_swapchain::Sync::RequestedImageCount(5, 2, 3) == 3,
          "surface maximum");
  Require(vulkan_swapchain::Sync::RequestedImageCount(5, 2, 0) == 5,
          "zero means no maximum");
}
} // namespace

int main() {
  try {
    TestLegacyFailureOracle();
    for (uint32_t frames : {1u, 2u, 3u}) {
      TestSequence(frames, 3, {0, 1, 0, 2, 2, 2, 0, 2, 1, 1, 0, 0, 0});
      TestSequence(frames, 5, {4, 4, 1, 3, 0, 4, 1, 2, 2, 2, 4});
      TestSequence(frames, 2, {1, 1, 1, 0, 1, 0, 0});
    }
    TestResults();
    TestAllocationAndResize();
    std::cout
        << "PASS: logged FIFO counterexample;9 frame/image sequences;48 "
           "partial allocations;4 count-changing generations;failed/suboptimal "
           "acquire and present;slot completion;teardown\n";
    std::cout << "CPU ownership/resource fault injection only. No real WSI, "
                 "game launch or presentation completion proof.\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
