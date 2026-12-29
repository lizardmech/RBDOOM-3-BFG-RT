// SPDX-License-Identifier: GPL-3.0-or-later

namespace {
constexpr char MaterialOverrideFile[] = "pt/materials/overrides.v1";
constexpr int MaterialOverrideFileLimit = 1 << 20;
constexpr uint32_t MaterialSliderMax = 32767u;

struct MaterialSliders {
  bool roughEnabled = false, metalEnabled = false;
  float roughness = 0.5f, metalness = 0.0f;

  uint32_t Pack() const {
    const auto quantize = [](float value) {
      const float finite = std::isfinite(value) ? value : 0.f;
      return uint32_t(std::lround(std::clamp(finite, 0.f, 1.f) * MaterialSliderMax));
    };
    return (roughEnabled ? 1u | (quantize(roughness) << 2) : 0u) |
        (metalEnabled ? 2u | (quantize(metalness) << 17) : 0u);
  }
  static MaterialSliders Unpack(uint32_t packed) {
    MaterialSliders result;
    result.roughEnabled = (packed & 1u) != 0;
    result.metalEnabled = (packed & 2u) != 0;
    if (result.roughEnabled) result.roughness = float((packed >> 2) & MaterialSliderMax) / MaterialSliderMax;
    if (result.metalEnabled) result.metalness = float(packed >> 17) / MaterialSliderMax;
    return result;
  }
};

constexpr char MaterialEditsFile[] = "pt/materials/edits.txt";
constexpr char MaterialPackagesFile[] = "pt/materials/packages.txt";
constexpr char MaterialEditsHeader[] = "PT material edits 1";
constexpr char MaterialPackagesHeader[] = "PT material packages 1";

enum MaterialEditDomain : uint32_t { EditRoughness = 1, EditMetalness = 2, EditTint = 4 };
struct MaterialEdit {
  MaterialSliders sliders;
  bool maps = true;
  int cutoutShadow = 0; // Auto, Native, Disabled. GPU edit word 3, bits 3-4.
  uint8_t tint[3] = {255, 255, 255};
  uint16_t strength = 0, mode = 0;
};
constexpr const char *TintModes[] = {"normal", "multiply", "lighten", "darken"};
constexpr uint32_t TintStrengthMax = 65535;

struct MaterialEditorState {
  bool open = false, pickRequested = false, pickSubmitted = false, mapCompatible = false;
  bool cutoutShadowEligible = false;
  uint32_t key = 0, dirty = 0;
  bool sourceChanged = false;
  std::string name, status;
  MaterialEdit edit;
  nvrhi::IDevice *device = nullptr;
  nvrhi::StagingTextureHandle readback;
  nvrhi::EventQueryHandle completion;
  uint64_t pickWorld = 0, pickDeclEpoch = 0;
} materialEditor;

using MaterialEditTable = std::map<std::string, MaterialEdit>;
MaterialEditTable legacyMaterials, savedMaterials;
std::string loadedMaterialProfile;
bool materialEditsReadable = true;
std::optional<std::string> savedEditsDisk;
uint64_t materialRevision = 0;

bool MaterialPathAllowed(const std::string &relative) {
  if (!inventory_paths::Components(relative, false)) return false;
  const std::string path = fileSystem->BuildOSPath(cvarSystem->GetCVarString("fs_savepath"), relative.c_str());
  return inventory_paths::Write(path.c_str()) && inventory_paths::Physical(path);
}

// nullopt is absent; an empty string is an existing but invalid/unreadable file.
std::optional<std::string> ReadMaterialFile(const std::string &relative, int limit) {
  if (!MaterialPathAllowed(relative)) return std::string{};
  const idStr path = fileSystem->BuildOSPath(cvarSystem->GetCVarString("fs_savepath"), relative.c_str());
  auto *file = fileSystem->OpenExplicitFileRead(path.c_str());
  if (!file) {
    std::error_code error;
    if (std::filesystem::exists(std::filesystem::path(path.c_str()), error) || error)
      return std::string{};
    return std::nullopt;
  }
  const int size = file->Length();
  std::string data(size > 0 && size <= limit ? size_t(size) : 0, '\0');
  if (!data.empty() && file->Read(data.data(), size) != size) data.clear();
  fileSystem->CloseFile(file);
  return data;
}

std::string MaterialTempPath(const std::string &relative) {
  static uint32_t serial = 0;
#ifdef _WIN32
  return relative + ".tmp-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(++serial);
#else
  return relative + ".tmp-" + std::to_string(Sys_Microseconds()) + "-" + std::to_string(++serial);
#endif
}

bool WriteMaterialText(const std::string &relative, const std::optional<std::string> &expected,
                       const std::string &bytes) {
  if (bytes.size() > MaterialOverrideFileLimit ||
      ReadMaterialFile(relative, MaterialOverrideFileLimit) != expected) return false;
  const auto temp = MaterialTempPath(relative);
  if (ReadMaterialFile(temp, MaterialOverrideFileLimit)) return false;
  auto *file = fileSystem->OpenFileWrite(temp.c_str(), "fs_savepath");
  if (!file) return false;
  const bool complete = file->Write(bytes.data(), int(bytes.size())) == int(bytes.size());
  fileSystem->CloseFile(file);
  if (!complete) return false;
#ifdef _WIN32
  // Serialize cooperating writers only during the compare-and-rename. The
  // kernel removes this transient file when the writer exits or closes it.
  const auto lockName = relative + ".lock";
  if (!MaterialPathAllowed(lockName)) return false;
  const std::filesystem::path lockPath(
      fileSystem->BuildOSPath(cvarSystem->GetCVarString("fs_savepath"), lockName.c_str()));
  const HANDLE lock = CreateFileW(lockPath.c_str(), GENERIC_READ | DELETE, 0, nullptr,
      CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
  if (lock == INVALID_HANDLE_VALUE) return false;
#endif
  const bool committed = ReadMaterialFile(relative, MaterialOverrideFileLimit) == expected &&
      fileSystem->RenameFile(temp.c_str(), relative.c_str(), "fs_savepath", true);
#ifdef _WIN32
  CloseHandle(lock);
#endif
  return committed;
}

bool ReadUnit(std::istream &stream, float &value) {
  return (stream >> value) && std::isfinite(value) && value >= 0.f && value <= 1.f;
}

bool ReadMaterialEdits(const std::optional<std::string> &data, MaterialEditTable &table) {
  if (!data) return true;
  std::istringstream input(*data);
  std::string line;
  if (!std::getline(input, line)) return false;
  if (!line.empty() && line.back() == '\r') line.pop_back();
  if (line != MaterialEditsHeader) return false;
  while (std::getline(input, line)) {
    std::istringstream row(line);
    row.imbue(std::locale::classic());
    if ((row >> std::ws).eof() || row.peek() == '#') continue;
    std::string name, property;
    if (row.peek() != '"' || !(row >> std::quoted(name)) ||
        !inventory_paths::Components(name, false)) return false;
    name = inventory_paths::Normalize(name);
    MaterialEdit edit;
    std::set<std::string> seen;
    while (row >> property) {
      if (!seen.insert(property).second) return false;
      if (property == "roughness") {
        if (!ReadUnit(row, edit.sliders.roughness)) return false;
        edit.sliders.roughEnabled = true;
      } else if (property == "metalness") {
        if (!ReadUnit(row, edit.sliders.metalness)) return false;
        edit.sliders.metalEnabled = true;
      } else if (property == "tint") {
        std::string mode;
        float strength;
        for (auto &channel : edit.tint) {
          unsigned value;
          if (!(row >> value) || value > 255) return false;
          channel = uint8_t(value);
        }
        if (!ReadUnit(row, strength) || !(row >> mode)) return false;
        const auto found = std::find(std::begin(TintModes), std::end(TintModes), mode);
        if (found == std::end(TintModes)) return false;
        edit.strength = uint16_t(std::lround(strength * TintStrengthMax));
        edit.mode = uint16_t(found - std::begin(TintModes));
      } else if (property == "cutoutShadow") {
        std::string mode;
        if (!(row >> mode) || (mode != "native" && mode != "off" && mode != "auto")) return false;
        edit.cutoutShadow = mode == "native" ? 1 : mode == "off" ? 2 : 0;
      } else if (property == "maps") {
        std::string mode;
        if (!(row >> mode) || (mode != "off" && mode != "auto")) return false;
        edit.maps = mode == "auto";
      } else {
        return false;
      }
    }
    if (seen.empty() || !table.emplace(name, edit).second) return false;
  }
  return true;
}

std::string WriteMaterialEdits(const MaterialEditTable &table) {
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << MaterialEditsHeader << '\n' << std::setprecision(9);
  for (const auto &[name, edit] : table) {
    out << std::quoted(name) << " maps " << (edit.maps ? "auto" : "off");
    if (edit.cutoutShadow) out << " cutoutShadow " << (edit.cutoutShadow == 1 ? "native" : "off");
    if (edit.sliders.roughEnabled) out << " roughness " << edit.sliders.roughness;
    if (edit.sliders.metalEnabled) out << " metalness " << edit.sliders.metalness;
    if (edit.strength) {
      out << " tint " << unsigned(edit.tint[0]) << ' ' << unsigned(edit.tint[1])
          << ' ' << unsigned(edit.tint[2]) << ' ' << float(edit.strength) / TintStrengthMax
          << ' ' << TintModes[edit.mode];
    }
    out << '\n';
  }
  return out.str();
}

void ReadLegacyMaterialEdits() {
  const auto data = ReadMaterialFile(MaterialOverrideFile, MaterialOverrideFileLimit);
  if (!data) return;
  const size_t end = data->find_last_of('\n');
  if (end == std::string::npos) return;
  std::istringstream input(data->substr(0, end + 1));
  std::string line;
  while (std::getline(input, line)) {
    std::istringstream row(line);
    std::string name, marker, extra;
    uint64_t packed = 0;
    if (row >> std::quoted(name) >> packed >> marker && marker == "end" &&
        !(row >> extra) && !name.empty() && packed <= UINT32_MAX) {
      name = inventory_paths::Normalize(name);
      if (packed & 3u) legacyMaterials[name].sliders = MaterialSliders::Unpack(uint32_t(packed));
      else legacyMaterials.erase(name);
    }
  }
}

struct MaterialSelection {
  MaterialEdit edit;
  uint32_t priority = 0;
};

MaterialSelection EffectiveMaterialEdit(const std::string &name, bool preview) {
  MaterialSelection result;
  const auto saved = savedMaterials.find(name);
  const auto legacy = legacyMaterials.find(name);
  if (saved != savedMaterials.end()) result.edit = saved->second;
  else if (legacy != legacyMaterials.end()) {
    result.edit = legacy->second;
    result.priority = EditRoughness | EditMetalness;
  }
  if (preview && materialEditor.key && materialEditor.name == name) {
    if (materialEditor.sourceChanged) result.priority = 0;
    result.edit = materialEditor.edit;
    result.priority |= materialEditor.dirty;
  }
  return result;
}

void RestoreSelectedMaterial() {
  materialEditor.dirty = 0;
  materialEditor.sourceChanged = false;
  materialEditor.edit = EffectiveMaterialEdit(materialEditor.name, false).edit;
}

#include "PtMaterialMaps.inl"

void LoadMaterialEdits() {
  const auto bytes = ReadMaterialFile(MaterialEditsFile, MaterialOverrideFileLimit);
  MaterialEditTable table;
  materialEditsReadable = ReadMaterialEdits(bytes, table);
  if (!materialEditsReadable) {
    common->Warning("PT material edits file could not be read. Keeping the previous edits.");
    return;
  }
  savedMaterials = std::move(table);
  savedEditsDisk = bytes;
}

void LoadMaterialProfile() {
  const std::string path = fileSystem->BuildOSPath(cvarSystem->GetCVarString("fs_savepath"), MaterialEditsFile);
  if (loadedMaterialProfile == path) return;
  loadedMaterialProfile = path;
  legacyMaterials.clear();
  savedMaterials.clear();
  savedEditsDisk.reset();
  materialRows.clear();
  ResetMaterialMaps();
  ReadLegacyMaterialEdits();
  LoadMaterialEdits();
  LoadMaterialMaps();
  RefreshMaterialRows();
}

bool SaveMaterial() {
  auto &editor = materialEditor;
  if (!materialEditsReadable || !editor.key || !inventory_paths::Components(editor.name, false))
    return false;
  auto next = savedMaterials;
  next[editor.name] = editor.edit;
  const auto bytes = WriteMaterialEdits(next);
  if (bytes != savedEditsDisk && !WriteMaterialText(MaterialEditsFile, savedEditsDisk, bytes))
    return false;
  savedEditsDisk = bytes;
  savedMaterials = std::move(next);
  RestoreSelectedMaterial();
  RefreshMaterialRow(editor.name);
  return true;
}

void CloseMaterialEditor() {
  const auto name = materialEditor.name;
  materialEditor = {};
  RefreshMaterialRow(name);
}

void RequestMaterialPick() {
  auto &editor = materialEditor;
  const auto name = std::exchange(editor.name, {});
  editor.key = 0;
  RefreshMaterialRow(name);
  editor.readback = nullptr;
  editor.completion = nullptr;
  editor.pickSubmitted = false;
  editor.pickRequested = true;
  editor.status = "Picking the center of the PT view...";
}

void RevertMaterial() {
  auto &editor = materialEditor;
  editor.edit = {};
  editor.edit.maps = false;
  editor.dirty = 0;
  editor.sourceChanged = true;
  RefreshMaterialRow(editor.name);
  editor.status = "Previewing native material. Save edits to keep this choice.";
}

void ReloadMaterialProfile() {
  LoadMaterialEdits();
  LoadMaterialMaps();
  RestoreSelectedMaterial();
  RefreshMaterialRows();
}
void RecordMaterialPick(nvrhi::IDevice *device, nvrhi::ICommandList *cmd,
                        nvrhi::ITexture *source, uint64_t world) {
  if (!materialEditor.pickRequested) return;
  materialEditor.pickRequested = false;
  auto desc = source->getDesc();
  nvrhi::TextureSlice slice;
  slice.x = desc.width / 2;
  slice.y = desc.height / 2;
  slice.width = slice.height = slice.depth = 1;
  desc.width = desc.height = 1;
  desc.isUAV = false;
  auto readback = device->createStagingTexture(desc, nvrhi::CpuAccessMode::Read);
  auto completion = device->createEventQuery();
  if (!readback || !completion) {
    materialEditor.status = "Could not allocate the material pick.";
    return;
  }
  cmd->copyTexture(readback, {}, source, slice);
  materialEditor.device = device;
  materialEditor.readback = std::move(readback);
  materialEditor.completion = std::move(completion);
  materialEditor.pickWorld = world;
  materialEditor.pickDeclEpoch = NativeDeclEpoch121::bulk.load();
}

void AcceptMaterialPick(bool accepted) {
  if (!materialEditor.readback) return;
  if (!accepted) {
    RequestMaterialPick();
    return;
  }
  materialEditor.device->setEventQuery(materialEditor.completion, nvrhi::CommandQueue::Graphics);
  materialEditor.pickSubmitted = true;
}

void PollMaterialPick() {
  auto &editor = materialEditor;
  if (!editor.pickSubmitted || !editor.readback ||
      !editor.device->pollEventQuery(editor.completion)) return;
  size_t pitch = 0;
  const auto *pixel = static_cast<const uint32_t *>(
      editor.device->mapStagingTexture(editor.readback, {}, nvrhi::CpuAccessMode::Read, &pitch));
  const uint32_t pick = pixel && pitch >= 16 ? pixel[3] : 0;
  const uint32_t key = pick & 0xffffu;
  if (pixel) editor.device->unmapStagingTexture(editor.readback);
  editor.readback = nullptr;
  editor.completion = nullptr;
  editor.status = "No editable PT receiver at the center.";
  if (editor.pickWorld != config.epoch ||
      editor.pickDeclEpoch != NativeDeclEpoch121::bulk.load() || !key ||
      key > uint32_t(declManager->GetNumDecls(DECL_MATERIAL))) return;
  const auto *material = declManager->MaterialByIndex(int(key - 1), false);
  if (!material || !DeclManagerOwnsMaterialAtIndex(material, int(key - 1))) return;
  editor.key = key;
  editor.mapCompatible = (pick & (1u << 16)) != 0;
  editor.cutoutShadowEligible = (pick & (1u << 17)) != 0;
  editor.name = material->GetName();
  RestoreSelectedMaterial();
  editor.status.clear();
  common->Printf("PT material editor picked %s\n", editor.name.c_str());
}
}

void PrepareMaterialOverrideProfile() { LoadMaterialProfile(); }

uint64_t MaterialOverrideRevision() { return materialRevision; }

void RecordMaterialOverrideChanges(nvrhi::ICommandList *cmd, nvrhi::IBuffer *buffer,
                                   uint64_t since) {
  WriteMaterialRows(cmd, buffer, since);
}

void ToggleMaterialEditor(const idCmdArgs &args) {
  auto &editor = materialEditor;
  // The non-activating smoke path uses the same editor actions as the UI.
  if (args.Argc() > 1 && CleanCompiledOwnedReloadSmoke()) {
    const std::string action = args.Argv(1);
    if (action == "reload") ReloadMaterialProfile();
    else if (editor.key && action == "export") editor.status = ExportMaterialPackage(editor);
    else if (editor.key && action == "save") editor.status = SaveMaterial() ? "Saved." : "Could not save.";
    else if (editor.key && action == "revert") RevertMaterial();
    common->Printf("PT material editor: %s\n", editor.status.c_str());
    return;
  }
  if (editor.open) CloseMaterialEditor();
  else if (Enabled()) {
    editor.open = true;
    RequestMaterialPick();
  } else {
    common->Printf("Enable r_pt and enter a map to pick a material.\n");
  }
}

bool MaterialEditorOpen() { return materialEditor.open; }

void DrawMaterialEditor() {
  auto &editor = materialEditor;
  if (!editor.open) return;
  if (editor.key && editor.pickDeclEpoch != NativeDeclEpoch121::bulk.load()) RequestMaterialPick();
  PollMaterialPick();
  bool open = true;
  if (ImGui::Begin("PT Material Editor", &open, ImGuiWindowFlags_AlwaysAutoResize)) {
    if (ImGui::Button("Pick center")) RequestMaterialPick();
    if (editor.key) {
      ImGui::Text("Receiver material: %s", editor.name.c_str());
      const auto selection = EffectiveMaterialEdit(editor.name, true);
      const auto *response = ActivePackageMap(editor.key, 0, selection);
      const auto *albedo = ActivePackageMap(editor.key, 1, selection);
      ImGui::Text("Base: %s   Roughness: %s   Metalness: %s",
          EditSource(albedo, EditTint, selection, editor.edit.strength != 0),
          EditSource(response, EditRoughness, selection, editor.edit.sliders.roughEnabled),
          EditSource(response && (response->flags & BitmapMetalness) ? response : nullptr,
              EditMetalness, selection, editor.edit.sliders.metalEnabled));
      auto &edit = editor.edit;
      auto &values = edit.sliders;
      bool rough = ImGui::Checkbox("Roughness Override", &values.roughEnabled);
      ImGui::BeginDisabled(!values.roughEnabled);
      rough |= ImGui::SliderFloat("Roughness", &values.roughness, 0.f, 1.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      ImGui::EndDisabled();
      bool metal = ImGui::Checkbox("Metalness Override", &values.metalEnabled);
      ImGui::BeginDisabled(!values.metalEnabled);
      metal |= ImGui::SliderFloat("Metalness", &values.metalness, 0.f, 1.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      ImGui::EndDisabled();
      float tint[] = {edit.tint[0] / 255.f, edit.tint[1] / 255.f, edit.tint[2] / 255.f};
      float strength = float(edit.strength) / TintStrengthMax;
      int mode = edit.mode;
      bool color = ImGui::ColorEdit3("Base color tint", tint, ImGuiColorEditFlags_Uint8);
      color |= ImGui::SliderFloat("Tint opacity", &strength, 0.f, 1.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      color |= ImGui::Combo("Tint blend", &mode, "Normal\0Multiply\0Lighten\0Darken\0");
      if (color) {
        for (int i = 0; i < 3; ++i) edit.tint[i] = uint8_t(std::lround(std::clamp(tint[i], 0.f, 1.f) * 255.f));
        edit.strength = uint16_t(std::lround(strength * TintStrengthMax));
        edit.mode = uint16_t(mode);
      }
      editor.dirty |= (rough ? EditRoughness : 0u) | (metal ? EditMetalness : 0u) | (color ? EditTint : 0u);
      if (editor.cutoutShadowEligible) {
        if (ImGui::Combo("Cutout shadows", &edit.cutoutShadow, "Auto (both sides)\0Native\0Disabled\0"))
          RefreshMaterialRow(editor.name);
        ImGui::TextDisabled("Native keeps the original shadow and face rules.");
      }
      const bool source = ImGui::Checkbox("Use PT texture package", &edit.maps);
      const bool legacy = !savedMaterials.count(editor.name) && legacyMaterials.count(editor.name);
      const bool adopt = legacy && ImGui::Button("Preview bitmap priority");
      if (source || adopt) {
        editor.sourceChanged = true;
        editor.dirty = 0;
      }
      if (rough || metal || color || source || adopt) RefreshMaterialRow(editor.name);
      if (ImGui::Button("Save edits")) {
        editor.status = SaveMaterial() ? "Saved. Active bitmaps take priority." :
            "Could not save. Reload after checking the profile edits file.";
      }
      ImGui::SameLine();
      if (ImGui::Button("Revert to Default")) RevertMaterial();
      ImGui::SameLine();
      if (ImGui::Button("Cancel")) open = false;
      ImGui::BeginDisabled(!editor.mapCompatible);
      if (ImGui::Button("Export texture set")) editor.status = ExportMaterialPackage(editor);
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button("Reload edits and maps")) {
        ReloadMaterialProfile();
        editor.status = materialEditsReadable && materialPackagesReadable ? "Reloaded PT edits and maps." :
            "Invalid profile file. Check the console.";
      }
    }
    if (!editor.status.empty()) ImGui::TextWrapped("%s", editor.status.c_str());
    if (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape)) open = false;
  }
  ImGui::End();
  if (!open) CloseMaterialEditor();
}
