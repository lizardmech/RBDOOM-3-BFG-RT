// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../../framework/InventoryPaths.h"
#include <algorithm>
#include <cstring>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

namespace renderer_clean::native_coverage {

struct Report {
  const idRenderWorld *world = nullptr;
  idFile *file = nullptr;
  size_t bytes = 0;
  unsigned dropped = 0;
};

inline Report &Current() {
  static Report report;
  return report;
}
inline bool Active(const idRenderWorld *world = nullptr) {
  return Current().file && (!world || Current().world == world);
}

template<class Writer>
void Text(Writer &row, const char *key, const char *value) {
  if (!value || !*value) return;
  row.Key(key);
  row.String(value, static_cast<rapidjson::SizeType>(std::min<size_t>(std::strlen(value), 1024)));
}

template<class Fields>
void Emit(const char *event, Fields fields, bool footer = false) noexcept {
  auto &report = Current();
  if (!report.file) return;
  try {
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> row(buffer);
    row.StartObject();
    Text(row,"event",event);
    fields(row);
    row.EndObject();
    constexpr size_t budget = 8 * 1024 * 1024;
    if (!footer && report.bytes + buffer.GetSize() + 1 > budget) {
      ++report.dropped;
      return;
    }
    const auto length = buffer.GetSize();
    if (report.file->Write(buffer.GetString(), int(length)) != int(length) ||
        report.file->Write("\n", 1) != 1) {
      ++report.dropped;
      return;
    }
    report.bytes += length + 1;
  } catch (...) {
    ++report.dropped; // Diagnostic failures never affect admission.
  }
}

inline void Finish(const char *status, const char *reason = nullptr) {
  if (!Active()) return;
  Emit("end",[&](auto &row) {
    Text(row,"status",status);
    Text(row,"reason",reason);
    row.Key("dropped"); row.Uint(Current().dropped);
  },true);
  fileSystem->CloseFile(Current().file);
  Current() = {};
}

inline void Begin(const idRenderWorld *world, const char *map, int declared) {
  if (!world || !idLib::IsMainThread() || !inventory_paths::Enabled() ||
      !cvarSystem->GetCVarBool("r_cleanCompiledWorldOnly") ||
      !cvarSystem->GetCVarBool("r_cleanNativeCoverage") ||
      cvarSystem->GetCVarBool("com_smp")) return;
  if (Active()) Finish("superseded");
  auto *file = fileSystem->OpenFileWrite("clean-native-coverage.jsonl", "fs_savepath");
  if (!file) {
    common->Warning("Native coverage report could not open private output");
    return;
  }
  Current() = {world,file,0,0};
  Emit("begin",[&](auto &row) {
    row.Key("schema"); row.Uint(1);
    Text(row,"map",map);
    Text(row,"scope","native map spawn and compiled CPU admission, no future scripts");
    row.Key("map_declarations"); row.Int(declared);
    row.Key("character_policy"); row.String("unified");
  });
}

inline const char *MaterialRole(const idMaterial *material) {
  if (!material) return nullptr;
  if (!material->IsDrawn()) return material->SurfaceCastsShadow() ? "shadow_only" : "nondrawn";
  if (material->Deform()!=DFRM_NONE) return "source_requires_native_deform";
  return "drawn";
}

inline void Rigid(const char *event, int entity, int slot, const idRenderModel *model,
                  const idDeclSkin *skin, const char *outcome, const char *reason,
                  int ordinal = -1, const idMaterial *original = nullptr,
                  const idMaterial *effective = nullptr, int count = -1,
                  const char *authored = nullptr, const char *role = nullptr) {
  Emit(event,[&](auto &row) {
    row.Key("entity"); row.Int(entity);
    row.Key("definition_slot"); row.Int(slot);
    Text(row,"source",model ? model->Name() : nullptr);
    Text(row,"skin",skin ? skin->GetName() : nullptr);
    Text(row,"outcome",outcome);
    Text(row,"reason",reason);
    Text(row,"authored_model_hint",authored);
    Text(row,"role",role);
    if (ordinal >= 0) { row.Key("ordinal"); row.Int(ordinal); }
    if (count >= 0) { row.Key("selected_ranges"); row.Int(count); }
    Text(row,"original_material",original ? original->GetName() : nullptr);
    Text(row,"effective_material",effective ? effective->GetName() : nullptr);
    Text(row,"original_material_role",MaterialRole(original));
    Text(row,"effective_material_role",MaterialRole(effective));
  });
}

} // namespace renderer_clean::native_coverage

