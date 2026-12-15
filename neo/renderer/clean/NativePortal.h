// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "SceneState.h"
#include <array>
class idRenderWorldLocal;
class idRenderLightLocal;
struct renderView_s;
namespace renderer_clean {
struct AdmissionError;
struct NativeSphereLight;
struct NativePortalRequest {
  RootStamp stamp;
  int viewArea = -1;
  std::array<float, 3> initialViewOrigin{};
  // Exact inputs corresponding to the previous depth/full-map settings.
  // No live defaults or CVar policy is selected by this adapter.
  int portalSteps = 0, fullMap = 0;
  uint64_t areaCapacity = 0, adjacencyCapacity = 0, scratchBytes = 0;
};
struct NativePortalDomain {
  RootStamp stamp;
  std::vector<int32_t> seeds, depthByArea;
  int currentArea = -1, portalSteps = 0;
  bool fullMap = false;
  uint64_t nativeAdjacencyCount = 0;
  uint32_t nativeAreaCount = 0;
};
AdmissionError
CaptureNativePortalDomain(idRenderWorldLocal &, const renderView_s &,
                          const NativePortalRequest &,
                          std::shared_ptr<const NativePortalDomain> &,
                          const uint64_t *sealedAdjacency = nullptr);
AdmissionError ApplyNativeLightPortal(const idRenderWorldLocal &,
                                      const idRenderLightLocal &,
                                      const NativePortalDomain &,
                                      NativeSphereLight &);
} // namespace renderer_clean
