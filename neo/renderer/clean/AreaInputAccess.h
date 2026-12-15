// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>

class idRenderModel;

namespace renderer_clean {

// Entity shader parms belong to the private area definition. A sibling deform
// disqualifies a mesh from whole-area reuse, but cannot write these parms.
// Only the map constructor can establish an origin. Neither a later model
// change nor a parameter update may promote a tint-only origin to full access.
class AreaInputAccess {
  enum class Scope : unsigned char { None, DecalTint, Full };
  const idRenderModel *origin = nullptr;
  Scope ceiling = Scope::None;
  std::atomic<Scope> ready{Scope::None};

public:
  void Construct(const idRenderModel *model, bool ownedMesh) {
    origin = model;
    ceiling = model ? (ownedMesh ? Scope::Full : Scope::DecalTint) : Scope::None;
    ready.store(ceiling, std::memory_order_relaxed);
  }
  bool HasOrigin() const { return origin != nullptr; }
  void Close() { ready.store(Scope::None, std::memory_order_relaxed); }
  void Complete(const idRenderModel *model, bool ownedMesh) {
    // Preserve the old full-owner contract on subsequent updates. A
    // tint-only owner can only republish against its original area model.
    const bool valid = ceiling == Scope::Full ? ownedMesh : model == origin;
    ready.store(valid ? ceiling : Scope::None, std::memory_order_relaxed);
  }
  bool Full() const { return ready.load(std::memory_order_relaxed) == Scope::Full; }
  bool DecalTint() const { return ready.load(std::memory_order_relaxed) != Scope::None; }
};

} // namespace renderer_clean
