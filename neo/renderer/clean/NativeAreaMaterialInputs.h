// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include "SceneState.h"

class idMaterial;
class idRenderEntityLocal;
class idRenderModelStatic;

namespace renderer_clean {

// World-loader assignments, including surfaces omitted by the current view.
// This product owns neither declarations nor geometry.
struct NativeAreaMaterialInputs {
  static constexpr unsigned MaxAreas = 1024;
  static constexpr unsigned MaxMaterials = 1024;
  static constexpr unsigned MaxOrdinals = 16384;
  static constexpr size_t MaxBytes = 512 * 1024;

  struct Material {
    const idMaterial *pointer;
    uint64_t identity;
    int index;
  };
  struct Use {
    uint32_t material;
    uint32_t count;
  };
  struct Area {
    const idRenderEntityLocal *entity;
    const idRenderModelStatic *model;
    SourceKey source;
    InstanceHandle handle;
    uint32_t slot, surfaces, begin, end;
  };
  std::vector<Material> materials;
  std::vector<Area> areas;
  std::vector<Use> areaUses, totalUses;
  uint32_t surfaces = 0;
  bool contiguous = true;

  size_t Bytes() const noexcept {
    return sizeof(*this) + materials.capacity() * sizeof(Material) +
        areas.capacity() * sizeof(Area) + (areaUses.capacity() + totalUses.capacity()) * sizeof(Use);
  }
};
bool NativeAreaMaterialInputsEnabled() noexcept;

struct NativeAreaInputCounts {
  uint64_t owners = 0, ordinals = 0, materials = 0, fallbackOwners = 0, replayedRanges = 0;
  uint64_t calls = 0, lastSurfaces = 0, lastScratch = 0;
};
enum class NativeAreaInputSite : unsigned { Guard, Current, Direct };
inline thread_local NativeAreaInputCounts nativeAreaInputCounts[3];
inline thread_local NativeAreaInputSite nativeAreaInputSite = NativeAreaInputSite::Direct;
inline NativeAreaInputCounts& NativeAreaInputStatistics() noexcept {
  return nativeAreaInputCounts[unsigned(nativeAreaInputSite)];
}
class NativeAreaInputScope {
  NativeAreaInputSite previous;
public:
  explicit NativeAreaInputScope(NativeAreaInputSite site) noexcept : previous(nativeAreaInputSite) {
    nativeAreaInputSite = site;
  }
  ~NativeAreaInputScope() { nativeAreaInputSite = previous; }
};

} // namespace renderer_clean
