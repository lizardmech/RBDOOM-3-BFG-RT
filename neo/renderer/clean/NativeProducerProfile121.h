// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
namespace renderer_clean {
struct NativeProducerProfile121 {
  std::array<uint64_t,4> registeredOwners{},registeredOrdinals{};
  uint64_t registeredCensusPeak=0;
  bool registeredWarmRequested=false,registeredWarmReady=false;
  bool enabled=false,fast=false,audit=false;
  uint64_t guardDirty=0,guardFallback=0,censusDirty=0,censusFallback=0,
    guardSelection=0,currentSelection=0,bindingsVisited=0,
    guardGeometrySources=0,currentGeometrySources=0,
    entityEvents=0,sourceEvents=0,recipeHits=0,recipeMisses=0,
    cachedRecipes=0,assemblyRecords=0,assemblyBindings=0,
    liveMembers=0,staticMembers=0,closedMembers=0,closedSources=0,
    closedComparisonBytesPerSite=0,xray0=0,xray1=0,xrayOther=0,
    skin=0,shader=0,skinAndShader=0,epochCold=0;
};
} // namespace renderer_clean
