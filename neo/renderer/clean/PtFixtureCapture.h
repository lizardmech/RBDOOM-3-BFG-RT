// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "PtFixtureProfile.h"
#include "PtPanel.h"
#include <memory>
#include <vector>
class idLight;
struct renderLight_s;
namespace renderer_clean {
struct NativeSphereLight;
struct CompiledLightFrame;
namespace fixture {
// Acquired once at the joined world boundary. No game or editor pointers
// leave capture and the copied rows remain valid through GPU retirement.
struct Snapshot {
  std::shared_ptr<const Table> entries;
  uint64_t revision = 0;
  int previewSpawn = -1, inspectSpawn = -1;
  // Only populated for an explicit editor scan or batch preview.
  bool collectSources = false, batchOverflow = false, inspectSurface = false;
  std::vector<std::string> sourceNames;
  std::shared_ptr<const Table> batch;
  using MaterialKeys=std::map<std::string,uint32_t>;
  std::shared_ptr<const MaterialKeys> artworkKeys;
  size_t appliedBatch = 0;
  uint64_t clips = 0;
  size_t extraLimit = 0;
  std::vector<NativeSphereLight> extraRows;
  struct Link { uint32_t slot, entity, replacement; };
  std::vector<Link> links; // local to this joined capture
  std::string previewName;
  PtFixtureEdit preview;
  bool applied = false;
  PtFixtureFeedback feedback;
};
Snapshot Capture();
void FinishPreview(const Snapshot &);
bool Apply(Snapshot &, const idLight &, const renderLight_s &, NativeSphereLight &, CompiledLightFrame &,
           const std::array<float,3> &fixedRadiance);
}
}
