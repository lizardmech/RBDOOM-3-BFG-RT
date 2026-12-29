// SPDX-License-Identifier: GPL-3.0-or-later
// Explicit previous-renderer sphere compatibility, not native spatial parity.
#pragma once
#include "SceneState.h"
#include "PtBeam.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <new>
#include <set>
#include <tuple>
namespace renderer_clean {
struct PreviousSphereSettings {
  // Required caller inputs, matching the existing prototype CVars. No live
  // policy defaults or new calibration. Native r_lightScale is captured live.
  float intensity = 0, legacyRadiusScale = 0, legacyRadiusMin = 0,
        legacyRadiusMax = 0, emitterRadius = 0;
  bool preserveLegacyPower = false, doomRadiusIntensity = false;
  bool Valid() const {
    return std::isfinite(intensity) && std::isfinite(legacyRadiusScale) &&
           std::isfinite(legacyRadiusMin) && std::isfinite(legacyRadiusMax) &&
           std::isfinite(emitterRadius) && emitterRadius > 0;
  }
};
// Analytic subtype. Width zero denotes the original sphere. Dimensions
// are in world units, twist in radians about the outward unit normal.
struct PtRectangle {
  std::array<float, 3> normal{};
  float width = 0, length = 0, twist = 0, depth = 0;
  uint32_t beam = 0;
  bool disc = false;
  float Area() const { return disc ? .7853981633974483f*width*width : width*length; }
  bool Valid() const {
    if (!width) return !disc && !beam && length == 0 && twist == 0 && depth == 0 && normal == std::array<float,3>{};
    const float n2 = normal[0]*normal[0] + normal[1]*normal[1] + normal[2]*normal[2];
    return (!disc || width == length) && PtBeam::Valid(beam) && width >= .25f && width <= 4096 && length >= .25f && length <= 4096 &&
        std::fabs(n2 - 1.f) < .0001f && std::isfinite(twist) && depth >= 0 && depth <= 1024;
  }
  bool operator==(const PtRectangle &r) const {
    return normal == r.normal && width == r.width && length == r.length &&
        twist == r.twist && depth == r.depth && beam == r.beam && disc == r.disc;
  }
};
// Projectors use the usual finite sphere visibility distribution. The two
// triangle IDs hold image indices and an octahedral lens right vector,
// or two radial ring payloads when the lens has rotational symmetry.
constexpr uint32_t PtProjectorFlag = 1u << 20;
constexpr uint32_t PtRadialLens = 1u << 31;
struct PtProjector {
  std::array<float,3> axis{};
  float slope = 0;
  uint32_t textures = UINT32_MAX, right = 0, lens = 0;
  bool operator==(const PtProjector &p) const {
    return axis == p.axis && slope == p.slope && textures == p.textures &&
        right == p.right && lens == p.lens;
  }
  bool Valid(bool planar) const {
    if (!slope) return *this == PtProjector{};
    const float n2 = axis[0]*axis[0] + axis[1]*axis[1] + axis[2]*axis[2];
    if (planar || !(slope > 0 && slope <= 8 && std::fabs(n2-1.f) < .0001f)) return false;
    if (lens & PtRadialLens) {
      // Low bits are reserved for history and handedness. The top
      // byte of each ring forms one half of the hotspot radius.
      const auto ring=[](uint32_t bits) {
        return ((bits>>8)&255u) != 0 && ((bits>>16)&255u) <= 250u;
      };
      return !(lens & 15u) && ((textures|right)>>24) && ring(textures) && ring(right);
    }
    return !(lens & ~0x3ff8u) && (textures == UINT32_MAX ||
          ((textures & 65535u) < gpu::WorldScreenAtlasTexture &&
           (textures >> 16) < gpu::WorldScreenAtlasTexture));
  }
};
constexpr uint32_t PtPanelArtworkFlag = 1u << 22;
constexpr uint32_t PtDiscFlag = 1u << 21;
constexpr uint32_t PtRectangleFlag = 1u << 23;
struct NativeSphereLight {
  InstanceHandle identity; // Separate native-light slot namespace.
  uint64_t revision = 0;
  uint32_t entityNumber = UINT32_MAX; // Actual game owner or explicit unlinked.
  uint32_t nativeFlags = 1; // Previous casts-shadows / behind-camera flags.
  std::array<float, 3> origin{}, radiance{};
  float emitterRadius = 0, influenceRadius = 0;
  int32_t portalDepth = 0, portalArea = 0;
  PtRectangle rectangle;
  PtProjector projector;
};
// Preserve the chosen reference integral before clipping. Scripted black
// stays black. Directional gain and optional recovery are evaluated only at
// the actual ray in the shader, keeping proposal weights independent of peak.
inline bool ScaleFixture(NativeSphereLight &row, float intensity,
                         const std::array<float,3> *fixedRadiance = nullptr) {
  if (!row.rectangle.Valid() || !row.rectangle.width || !(intensity >= 0 && intensity <= 64)) return false;
  if (fixedRadiance) row.radiance = *fixedRadiance;
  const float scale = intensity * 4.f * 3.14159265358979323846f * row.emitterRadius *
      row.emitterRadius / row.rectangle.Area();
  for (float &rgb : row.radiance) {
    rgb *= scale;
    if (!std::isfinite(rgb)) return false;
  }
  return true;
}
struct SphereLightRecord {
  float positionAndRadius[4], normalAndArea[4], radianceAndLuminance[4],
      uvOrDoomParams[4];
  uint32_t type, sourceIndex, flags, materialOrLightId, instanceId,
      primitiveIndex, identityA, identityB;
  float sourcePdf, sourceWeight;
  uint32_t previousIndex, padding0;
};
static_assert(sizeof(SphereLightRecord) == 112 &&
              alignof(SphereLightRecord) == 4);
#define RC_LIGHT_OFFSET(field, offset)                                         \
  static_assert(offsetof(SphereLightRecord, field) == offset)
RC_LIGHT_OFFSET(positionAndRadius, 0);
RC_LIGHT_OFFSET(normalAndArea, 16);
RC_LIGHT_OFFSET(radianceAndLuminance, 32);
RC_LIGHT_OFFSET(uvOrDoomParams, 48);
RC_LIGHT_OFFSET(type, 64);
RC_LIGHT_OFFSET(sourceIndex, 68);
RC_LIGHT_OFFSET(flags, 72);
RC_LIGHT_OFFSET(materialOrLightId, 76);
RC_LIGHT_OFFSET(instanceId, 80);
RC_LIGHT_OFFSET(primitiveIndex, 84);
RC_LIGHT_OFFSET(identityA, 88);
RC_LIGHT_OFFSET(identityB, 92);
RC_LIGHT_OFFSET(sourcePdf, 96);
RC_LIGHT_OFFSET(sourceWeight, 100);
RC_LIGHT_OFFSET(previousIndex, 104);
RC_LIGHT_OFFSET(padding0, 108);
#undef RC_LIGHT_OFFSET
inline bool SameSphereState(const NativeSphereLight &a,
                            const NativeSphereLight &b) {
  return a.identity == b.identity && a.origin == b.origin &&
         a.radiance == b.radiance && a.emitterRadius == b.emitterRadius &&
         a.influenceRadius == b.influenceRadius &&
         a.nativeFlags == b.nativeFlags && a.portalDepth == b.portalDepth &&
         a.portalArea == b.portalArea && a.rectangle == b.rectangle && a.projector == b.projector;
}
inline bool SphereActive(const NativeSphereLight &light) {
  return *std::max_element(light.radiance.begin(), light.radiance.end()) > 0;
}
inline bool SphereCurrentEligible(const NativeSphereLight &light) {
  // Metadata only: never prune the global active upload/remap set with this.
  return SphereActive(light) && light.portalDepth >= 0;
}
struct SphereLightTable {
  uint32_t currentEligibleCount = 0;
  std::vector<SphereLightRecord> records;
  std::vector<uint32_t> previousToCurrent, currentToPrevious;
};
// Dense IDs are publication-local. Compare full stable keys and current state;
// source revisions or slot equality alone never certify temporal continuity.
inline bool PackSphereLights(const std::vector<NativeSphereLight> &current,
                             const std::vector<NativeSphereLight> &previous,
                             SphereLightTable &out) {
  out = {};
  if (current.size() > UINT32_MAX || previous.size() > UINT32_MAX)
    return false;
  try {
    auto valid = [](const auto &list) {
      std::set<uint32_t> slots;
      for (size_t i = 0; i < list.size(); ++i) {
        const auto &l = list[i];
        if (!l.identity.world || !l.identity.generation ||
            l.identity.slot == UINT32_MAX || !l.revision ||
            !std::isfinite(l.emitterRadius) || l.emitterRadius < .01f ||
            l.emitterRadius > 64 || !std::isfinite(l.influenceRadius) ||
            l.influenceRadius <= 1)
          return false;
        if (!l.rectangle.Valid() || !l.projector.Valid(l.rectangle.width != 0) || l.portalDepth < -1 || l.portalDepth > 8 || l.portalArea < -1 ||
            (l.nativeFlags & ~5u) != 0)
          return false;
        for (unsigned c = 0; c < 3; ++c)
          if (!std::isfinite(l.origin[c]) || !std::isfinite(l.radiance[c]) ||
              l.radiance[c] < 0)
            return false;
        if (!slots.insert(l.identity.slot).second)
          return false;
      }
      return true;
    };
    if (!valid(current) || !valid(previous))
      return false;
    out.previousToCurrent.assign(
        size_t(std::count_if(previous.begin(), previous.end(), SphereActive)),
        UINT32_MAX);
    out.currentToPrevious.assign(
        size_t(std::count_if(current.begin(), current.end(), SphereActive)),
        UINT32_MAX);
    out.records.reserve(current.size());
    using Key = std::tuple<uint64_t, uint32_t, uint64_t, uint32_t>;
    auto key = [](const NativeSphereLight &l) {
      return Key{l.identity.world, l.identity.slot, l.identity.generation,
                 l.entityNumber};
    };
    std::map<Key, std::pair<uint32_t, uint32_t>> previousIndex;
    uint32_t previousDense = 0;
    for (uint32_t j = 0; j < previous.size(); ++j)
      if (SphereActive(previous[j]))
        previousIndex.emplace(key(previous[j]),
                              std::make_pair(j, previousDense++));
    for (uint32_t i = 0; i < current.size(); ++i) {
      const auto &l = current[i];
      if (!SphereActive(l))
        continue;
      const uint32_t dense = uint32_t(out.records.size());
      SphereLightRecord r{};
      std::copy(l.origin.begin(), l.origin.end(), r.positionAndRadius);
      r.positionAndRadius[3] = l.emitterRadius;
      r.normalAndArea[2] = 1;
      r.normalAndArea[3] =
          4.0f * 3.14159265358979323846f * l.emitterRadius * l.emitterRadius;
      std::copy(l.radiance.begin(), l.radiance.end(), r.radianceAndLuminance);
      r.radianceAndLuminance[3] = .2126f * l.radiance[0] +
                                  .7152f * l.radiance[1] +
                                  .0722f * l.radiance[2];
      r.uvOrDoomParams[0] = l.influenceRadius;
      r.uvOrDoomParams[1] = r.normalAndArea[3];
      r.uvOrDoomParams[2] = float(l.portalDepth);
      r.uvOrDoomParams[3] = float(l.portalArea);
      if (SphereCurrentEligible(l))
        ++out.currentEligibleCount;
      r.type = 2;
      r.sourceIndex = dense;
      r.flags = l.nativeFlags | 1u;
      if (l.rectangle.width) {
        const auto &rect = l.rectangle;
        r.flags |= PtRectangleFlag;
        std::copy(rect.normal.begin(), rect.normal.end(), r.normalAndArea);
        if (rect.disc) r.flags |= PtDiscFlag;
        r.normalAndArea[3] = rect.Area();
        // Keep the legacy importance/ranking radius positive without
        // introducing any sphere intersection for the rectangular source.
        r.positionAndRadius[3] = std::sqrt(r.normalAndArea[3] / (4.f * 3.14159265358979323846f));
        r.uvOrDoomParams[1] = rect.depth;
        std::memcpy(&r.instanceId, &rect.width, sizeof(float));
        std::memcpy(&r.primitiveIndex, &rect.twist, sizeof(float));
      }
      if (l.projector.slope) {
        const auto &p = l.projector;
        r.flags |= PtProjectorFlag;
        std::copy(p.axis.begin(), p.axis.end(), r.normalAndArea);
        r.uvOrDoomParams[1] = p.slope;
        r.instanceId = p.textures;
        r.primitiveIndex = p.right;
      }
      r.materialOrLightId = l.identity.slot;
      r.identityA = l.identity.slot;
      r.identityB = l.entityNumber;
      const auto peak =
          std::max(l.radiance[0], std::max(l.radiance[1], l.radiance[2]));
      r.previousIndex = UINT32_MAX;
      r.padding0 = 1u | l.rectangle.beam | l.projector.lens;
      if (peak > 0) {
        r.flags |= 2u | (1u << 24);
        r.padding0 |= 2;
        r.sourceWeight = peak * r.normalAndArea[3] * l.influenceRadius;
        if (!std::isfinite(r.sourceWeight) ||
            !std::isfinite(r.radianceAndLuminance[3])) {
          out = {};
          return false;
        }
        auto found = previousIndex.find(key(l));
        if (found != previousIndex.end()) {
          const auto j = found->second.first, oldDense = found->second.second;
          if (*std::max_element(previous[j].radiance.begin(),
                                previous[j].radiance.end()) > 0) {
            out.currentToPrevious[dense] = oldDense;
            out.previousToCurrent[oldDense] = dense;
            r.previousIndex = oldDense;
            r.padding0 |= 4;
            r.flags |= 4;
            r.flags |= SameSphereState(l, previous[j]) ? 1u << 25 : 1u << 26;
          }
        }
        if (r.previousIndex == UINT32_MAX)
          r.flags |= 1u << 26;
      }
      out.records.push_back(r);
    }
    return true;
  } catch (const std::bad_alloc &) {
    out = {};
    return false;
  }
}
// Consumer validation is intentionally independent of sidecar pointer identity.
// A caller may clone a root and change its current state; stale packed input must
// reject before recording. This small compatibility check remains on the owner.
inline bool PreparedSphereMatches(const std::vector<NativeSphereLight> &current,
                                  const SphereLightTable &prepared) {
  SphereLightTable expected;
  return PackSphereLights(current,{},expected) &&
    expected.currentEligibleCount==prepared.currentEligibleCount &&
    expected.records.size()==prepared.records.size() &&
    (expected.records.empty() || !std::memcmp(expected.records.data(),prepared.records.data(),expected.records.size()*sizeof(SphereLightRecord)));
}
// Late, bounded history join against the actual last submitted publication.
// The worker already validated/converted current records; native state is never
// read here. A captured-but-rejected frame is never a predecessor.
inline bool RemapPreparedSphereLights(const std::vector<NativeSphereLight> &current,
    const std::vector<NativeSphereLight> &previous, const SphereLightTable &prepared,
    SphereLightTable &out) {
  try {
    out=prepared;
    using Key=std::tuple<uint64_t,uint32_t,uint64_t,uint32_t>;
    auto key=[](const NativeSphereLight &l){return Key{l.identity.world,l.identity.slot,l.identity.generation,l.entityNumber};};
    std::map<Key,std::pair<const NativeSphereLight*,uint32_t>> old;
    uint32_t dense=0;
    for(const auto &l:previous) if(SphereActive(l)) old.emplace(key(l),std::make_pair(&l,dense++));
    out.previousToCurrent.assign(dense,UINT32_MAX);
    out.currentToPrevious.assign(out.records.size(),UINT32_MAX);
    dense=0;
    for(const auto &l:current) if(SphereActive(l)) {
      if(dense>=out.records.size()) return false;
      auto &record=out.records[dense]; record.previousIndex=UINT32_MAX;
      record.flags&=~(4u|(1u<<25)|(1u<<26)); record.padding0&=~4u;
      auto found=old.find(key(l));
      if(found!=old.end()) {
        const auto previousDense=found->second.second;
        out.previousToCurrent[previousDense]=dense; out.currentToPrevious[dense]=previousDense;
        record.previousIndex=previousDense; record.padding0|=4u; record.flags|=4u;
        record.flags|=SameSphereState(l,*found->second.first)?1u<<25:1u<<26;
      } else record.flags|=1u<<26;
      ++dense;
    }
    return dense==out.records.size();
  } catch(const std::bad_alloc &) {out={};return false;}
}
} // namespace renderer_clean
