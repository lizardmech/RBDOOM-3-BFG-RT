// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "NativePortal.h"
#include "../RenderCommon.h"
#include "NativeAdmission.h"
#include "NativeOwnedAllocationPlans.h"
#include <algorithm>
#include <cstring>
#include <new>
#include <typeinfo>
#if defined(_M_X64)
#include <xmmintrin.h>
#endif
namespace renderer_clean {
static idCVar r_cleanLightBspReuse127("r_cleanLightBspReuse127", "0",
    CVAR_RENDERER | CVAR_BOOL, "Reuse exact native light BSP area candidates");
AdmissionError
CaptureNativePortalDomain(idRenderWorldLocal &world, const renderView_s &view,
                          const NativePortalRequest &request,
                          std::shared_ptr<const NativePortalDomain> &out,
                          const uint64_t *sealedAdjacency) {
  out.reset();
  auto fail = [&](AdmissionCode code, const char *why, uint64_t observed = 0,
                  uint64_t limit = 0) {
    return AdmissionError{code,
                          request.stamp,
                          {},
                          observed,
                          limit,
                          why,
                          "Supply a complete current native portal request "
                          "under the serial frontend lease"};
  };
  if (!request.stamp.Valid() || world.numPortalAreas < 1)
    return fail(AdmissionCode::InvalidRoot, "Invalid native portal root/world");
  if (!request.areaCapacity || !request.adjacencyCapacity ||
      !request.scratchBytes)
    return fail(AdmissionCode::CapacityUnconfigured,
                "Explicit portal area/adjacency/scratch capacities required");
  const auto areas = uint64_t(world.NumAreas());
  if (areas > request.areaCapacity)
    return fail(AdmissionCode::CapacityExceeded,
                "Portal area capacity exceeded", areas, request.areaCapacity);
  const uint64_t scratch = areas * sizeof(int32_t) * 2 + 9 * sizeof(int32_t);
  if (scratch > request.scratchBytes)
    return fail(AdmissionCode::CapacityExceeded,
                "Portal scratch capacity exceeded", scratch,
                request.scratchBytes);
  uint64_t adjacency = 0;
  if (sealedAdjacency) adjacency = *sealedAdjacency;
  else for (int area = 0; area < world.NumAreas(); ++area) {
    const int count = world.NumPortalsInArea(area);
    if (count < 0 || uint64_t(count) > UINT64_MAX - adjacency)
      return fail(AdmissionCode::ByteOverflow, "Native portal extent overflow");
    adjacency += uint64_t(count);
  }
  if (adjacency > request.adjacencyCapacity)
    return fail(AdmissionCode::CapacityExceeded,
                "Portal adjacency capacity exceeded", adjacency,
                request.adjacencyCapacity);
  for (unsigned c = 0; c < 3; ++c) {
    if (!std::isfinite(request.initialViewOrigin[c]) ||
        !std::isfinite(view.vieworg[c]))
      return fail(AdmissionCode::InvalidEvaluation,
                  "Non-finite portal view origin");
    for (unsigned axis = 0; axis < 3; ++axis)
      if (!std::isfinite(view.viewaxis[axis][c]))
        return fail(AdmissionCode::InvalidEvaluation,
                    "Non-finite portal view axis");
  }
  try {
    auto result = image_lease_audit::MakeSharedOwned<NativePortalDomain>(image_lease_audit::OwnedTrackingActive()?
        owned_output::Sum({image_lease_audit::PlanVectorBytes<int32_t>(9),image_lease_audit::PlanVectorBytes<int32_t>(areas)}):0);
    result->stamp = request.stamp;
    result->portalSteps = std::clamp(request.portalSteps, 0, 8);
    result->fullMap = request.fullMap != 0;
    result->nativeAdjacencyCount = adjacency;
    result->nativeAreaCount = uint32_t(areas);
    result->seeds.reserve(9);
    auto seed = [&](int area) {
      if (area >= 0 && area < world.NumAreas() &&
          std::find(result->seeds.begin(), result->seeds.end(), area) ==
              result->seeds.end())
        result->seeds.push_back(area);
    };
    const idVec3 initial(request.initialViewOrigin[0],
                         request.initialViewOrigin[1],
                         request.initialViewOrigin[2]);
    seed(request.viewArea);
    seed(world.PointInArea(initial));
    seed(world.PointInArea(view.vieworg));
    for (unsigned axis = 0; axis < 3; ++axis) {
      seed(world.PointInArea(view.vieworg + view.viewaxis[axis] * 8.0f));
      seed(world.PointInArea(view.vieworg - view.viewaxis[axis] * 8.0f));
    }
    result->currentArea =
        !result->seeds.empty() ? result->seeds.front() : request.viewArea;
    if (result->currentArea < 0)
      result->currentArea = world.PointInArea(initial);
    if (result->currentArea < 0)
      result->currentArea = world.PointInArea(view.vieworg);
    // The previous full-map override also requires a nonempty seed set.
    if (!result->seeds.empty()) {
      result->depthByArea.assign(size_t(areas), result->fullMap ? 0 : -1);
      if (!result->fullMap) {
        auto queueReservation=image_lease_audit::ReserveOwnedBody(image_lease_audit::OwnedTrackingActive()?image_lease_audit::PlanVectorBytes<int32_t>(areas):0);
        std::vector<int32_t> queue;
        queue.reserve(size_t(areas));
        for (int area : result->seeds) {
          result->depthByArea[area] = 0;
          queue.push_back(area);
        }
        for (size_t q = 0; q < queue.size(); ++q) {
          const int area = queue[q], depth = result->depthByArea[area];
          if (depth >= result->portalSteps)
            continue;
          for (int p = 0; p < world.NumPortalsInArea(area); ++p) {
            const auto portal = world.GetPortal(area, p);
            const int next = portal.areas[0] == area   ? portal.areas[1]
                             : portal.areas[1] == area ? portal.areas[0]
                                                       : -1;
            // Exact previous traversal: blocking bits are not a filter.
            if (next >= 0 && next < world.NumAreas() &&
                result->depthByArea[next] < 0) {
              result->depthByArea[next] = depth + 1;
              queue.push_back(next);
            }
          }
        }
      }
    }
    out = std::move(result);
    return {};
  } catch (const std::bad_alloc &) {
    return fail(AdmissionCode::AllocationExhausted,
                "Portal scratch unavailable");
  }
}
AdmissionError ApplyNativeLightPortal(const idRenderWorldLocal &world,
                                      const idRenderLightLocal &light,
                                      const NativePortalDomain &domain,
                                      NativeSphereLight &out) {
  auto fail = [&](const char *why) {
    return AdmissionError{AdmissionCode::InvalidEvaluation,
                          domain.stamp,
                          out.identity,
                          0,
                          0,
                          why,
                          "Provide finite completed native light area facts"};
  };
  for (unsigned c = 0; c < 3; ++c)
    if (!std::isfinite(light.globalLightOrigin[c]) ||
        !std::isfinite(light.globalLightBounds[0][c]) ||
        !std::isfinite(light.globalLightBounds[1][c]) ||
        light.globalLightBounds[1][c] < light.globalLightBounds[0][c] ||
        light.globalLightBounds[1][c] - light.globalLightBounds[0][c] >= 1e6f)
      return fail("Unsupported native light bounds extent");
  const auto query = [&] (idRenderLightLocal::CleanPortalCandidates &result) {
    const int originArea = world.PointInArea(light.globalLightOrigin);
    result.initialArea = light.areaNum < 0 ? originArea : light.areaNum;
    result.count = 0;
    const auto add = [&] (int area) {
      const auto end = result.areas + result.count;
      if (area >= 0 && std::find(result.areas, end, area) == end)
        result.areas[result.count++] = area;
    };
    add(result.initialArea);
    add(originArea);
    // Preserve native query truncation and order. Frustum refs differ.
    int bounds[32];
    const int count = world.BoundsInAreas(light.globalLightBounds, bounds, 32);
    for (int i = 0; i < count; ++i)
      add(bounds[i]);
  };
  idRenderLightLocal::CleanPortalCandidates checked;
  const auto *candidates = &checked;
#if defined(_M_X64)
  if (r_cleanLightBspReuse127.GetBool() && light.cleanPortalShapeReady &&
      typeid(world) == typeid(idRenderWorldLocal) && typeid(light) == typeid(idRenderLightLocal) &&
      light.world == &world && world.areaNodes && out.identity.world &&
      out.identity.world == domain.stamp.world && out.identity.generation &&
      light.index >= 0 && light.index < world.lightDefs.Num() &&
      out.identity.slot == uint32_t(light.index) && world.lightDefs[light.index] == &light) {
    const uint32_t mxcsr = _mm_getcsr();
    constexpr uint32_t flags = 0x3f;
    constexpr uint32_t exceptionMasks = 0x1f80;
    if ((mxcsr & exceptionMasks) == exceptionMasks) {
      auto &saved = light.cleanPortalCandidates;
      // The native BSP is built once per map. Replacing it destroys all native
      // lights first. The topology and incarnation checks also reject stale rows.
      if (saved.count >= 0 && saved.nodes == world.areaNodes && saved.nodeCount == world.numAreaNodes &&
          saved.areaCount == world.numPortalAreas && saved.world == out.identity.world &&
          saved.slot == out.identity.slot && saved.generation == out.identity.generation &&
          saved.authoredArea == light.areaNum &&
          !std::memcmp(saved.origin.ToFloatPtr(), light.globalLightOrigin.ToFloatPtr(), 3 * sizeof(float)) &&
          !std::memcmp(saved.bounds[0].ToFloatPtr(), light.globalLightBounds[0].ToFloatPtr(), 3 * sizeof(float)) &&
          !std::memcmp(saved.bounds[1].ToFloatPtr(), light.globalLightBounds[1].ToFloatPtr(), 3 * sizeof(float)) &&
          (saved.mxcsr & ~flags) == (mxcsr & ~flags) && !(saved.mxcsr & flags & ~mxcsr)) {
      } else {
        query(saved);
        saved.nodes = world.areaNodes;
        saved.nodeCount = world.numAreaNodes;
        saved.areaCount = world.numPortalAreas;
        saved.world = out.identity.world;
        saved.slot = out.identity.slot;
        saved.generation = out.identity.generation;
        saved.authoredArea = light.areaNum;
        saved.origin = light.globalLightOrigin;
        saved.bounds = light.globalLightBounds;
        // A bit already set before the query could also be set by the query.
        // Require the observed post-query flags on a subsequent hit.
        saved.mxcsr = _mm_getcsr();
      }
      candidates = &saved;
    }
  }
#endif
  if (candidates == &checked)
    query(checked);
  out.portalDepth = -1;
  out.portalArea = candidates->initialArea;
  for (int i = 0; i < candidates->count; ++i) {
    const int area = candidates->areas[i];
    if (size_t(area) < domain.depthByArea.size()) {
      const int depth = domain.depthByArea[area];
      if (depth >= 0 && (out.portalDepth < 0 || depth < out.portalDepth)) {
        out.portalDepth = depth;
        out.portalArea = area;
      }
    }
  }
  return {};
}
} // namespace renderer_clean
