// SPDX-License-Identifier: GPL-3.0-or-later

constexpr char LegacyMapIndex[] = "pt/materials/maps.v1";
constexpr uint32_t MaxMaterialMapSide = 1024;
constexpr uint32_t MaxMaterialReferenceSide = 2048;
constexpr uint64_t MaterialReferenceBytes = 32u << 20;
enum MaterialResponseFlags : uint32_t {
  BitmapMetalness = 1u,
  NativeTypedRoughness = 2u, // Preserve package provenance, including old exports with bit 1 set.
  NativeDerivedRoughness = 4u
};

struct MaterialMap {
  uint32_t offset = 0, width = 0, height = 0, flags = 0;
  uint64_t revision = 0;
  std::vector<byte> rgba;
};

struct MaterialMapRecipe {
  ClassifiedSurfaceMaterial surface;
  std::shared_ptr<const native_frontend::Image> source, albedo;
  uint32_t signature = 0, albedoSignature = 0;
  bool typed = false, displacement = false;
};

void AddMaterialSourceSignature(unsigned &crc, const native_frontend::Image &source) {
  CRC32_UpdateChecksum(crc, source.program.data(), int(source.program.size()));
  CRC32_UpdateChecksum(crc, &source.width, sizeof(source.width));
  CRC32_UpdateChecksum(crc, &source.height, sizeof(source.height));
  const auto &mip = source.mips.front();
  CRC32_UpdateChecksum(crc, source.packed.data() + mip.offset, int(mip.bytes));
}

bool ReadMaterialMapRecipe(const idMaterial &material, MaterialMapRecipe &recipe, bool needAlbedo) {
  if (!CertifyMaterialMapInputs(material, recipe.surface)) return false;
  if (recipe.surface.specularStage >= 0) {
    const auto usage = recipe.surface.specular->GetUsage();
    recipe.displacement = usage == TD_SPECULAR_PBR_RMAOD;
    recipe.typed = usage == TD_SPECULAR_PBR_RMAO || recipe.displacement;
    if (!recipe.typed && usage != TD_SPECULAR) return false;
    recipe.source = NativeSourceProvider::ReadMaterialMapSource(*recipe.surface.specular);
    if (!recipe.source || recipe.source->width > MaxMaterialMapSide ||
        recipe.source->height > MaxMaterialMapSide) return false;
  }
  const int length = material.GetTextLength();
  if (length <= 0 || length > MaterialOverrideFileLimit) return false;
  std::vector<char> text(size_t(length) + 1);
  material.GetText(text.data());
  unsigned signature;
  CRC32_InitChecksum(signature);
  CRC32_UpdateChecksum(signature, text.data(), length);
  unsigned albedoSignature = signature;
  if (recipe.source) AddMaterialSourceSignature(signature, *recipe.source);
  CRC32_FinishChecksum(signature);
  recipe.signature = signature;
  if (needAlbedo) {
    recipe.albedo = NativeSourceProvider::ReadMaterialMapSource(*recipe.surface.diffuse);
    if (recipe.albedo && recipe.albedo->width <= MaxMaterialMapSide &&
        recipe.albedo->height <= MaxMaterialMapSide) {
      AddMaterialSourceSignature(albedoSignature, *recipe.albedo);
      CRC32_FinishChecksum(albedoSignature);
      recipe.albedoSignature = albedoSignature;
    } else {
      recipe.albedo.reset();
    }
  }
  return true;
}

bool MatchesNativeLegacyRoughness(const native_frontend::Image *source, const std::vector<byte> &rgba);

struct PackageEntry {
  std::string path, encoding;
  uint32_t source = 0, width = 0, height = 0, flags = 0;
};
using PackageRecords = std::map<std::pair<std::string, std::string>, PackageEntry>;
PackageRecords packages;
std::optional<std::string> packageDisk;
bool materialPackagesReadable = true;
std::map<std::pair<uint32_t, int>, MaterialMap> materialMaps;

struct MaterialRow {
  std::array<uint32_t, 12> words{};
  uint64_t revision = 0;
};
std::map<uint32_t, MaterialRow> materialRows;

void ResetMaterialMaps() {
  packages.clear();
  packageDisk.reset();
  materialMaps.clear();
}

uint32_t FindMaterialMapSpace(std::pair<uint32_t, int> key, uint32_t bytes) {
  std::vector<std::pair<uint32_t, uint32_t>> spans;
  for (const auto &[other, map] : materialMaps)
    if (other != key) spans.emplace_back(map.offset, uint32_t(map.rgba.size()));
  std::sort(spans.begin(), spans.end());
  uint32_t offset = gpu::MaterialMapPixelStart;
  for (const auto &[start, count] : spans) {
    if (start - offset >= bytes) break;
    offset = start + count;
  }
  return offset + bytes <= gpu::MaterialMapPixelStart + gpu::MaterialMapPixelCapacity ? offset : 0;
}

std::vector<byte> ReadMaterialMapPng(const std::string &path, uint32_t width, uint32_t height) {
  const int byteLimit = width > MaxMaterialMapSide || height > MaxMaterialMapSide ? 20 << 20 : 5 << 20;
  const auto data = ReadMaterialFile(path, byteLimit);
  if (!data) return {};
  const auto *png = reinterpret_cast<const stbi_uc *>(data->data());
  constexpr byte signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
  // Require the same linear RGBA8 layout we export. Inspect the PNG IHDR
  // before letting the decoder allocate storage.
  if (data->size() < 29 || std::memcmp(png, signature, sizeof(signature)) ||
      png[24] != 8 || png[25] != 6) return {};
  int w = 0, h = 0, channels = 0;
  if (!stbi_info_from_memory(png, int(data->size()), &w, &h, &channels) ||
      w != int(width) || h != int(height) || channels != 4) return {};
  std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
      stbi_load_from_memory(png, int(data->size()), &w, &h, &channels, 4), stbi_image_free);
  if (!pixels) return {};
  return {pixels.get(), pixels.get() + size_t(width) * height * 4};
}


bool ValidPackageImagePath(const std::string &path) {
  return path.compare(0, 12, "pt/textures/") == 0 && path.size() <= 200 &&
      path.size() > 16 && path.compare(path.size() - 4, 4, ".png") == 0 &&
      path == inventory_paths::Normalize(path) && inventory_paths::Components(path, false) &&
      path.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_./-") == std::string::npos;
}

bool ParsePackages(const std::optional<std::string> &bytes, PackageRecords &records) {
  if (!bytes) return true;
  std::istringstream input(*bytes);
  std::string line;
  if (!std::getline(input, line)) return false;
  if (!line.empty() && line.back() == '\r') line.pop_back();
  if (line != MaterialPackagesHeader) return false;
  std::set<std::string> paths;
  while (std::getline(input, line)) {
    std::istringstream row(line);
    row.imbue(std::locale::classic());
    if ((row >> std::ws).eof() || row.peek() == '#') continue;
    std::string name, role, extra;
    PackageEntry entry;
    if (!(row >> std::quoted(name) >> std::quoted(role) >> std::quoted(entry.path) >>
          entry.source >> entry.width >> entry.height >> entry.flags >> std::quoted(entry.encoding)) ||
        (row >> extra) || !inventory_paths::Components(name, false) ||
        name != inventory_paths::Normalize(name) || role.empty() ||
        entry.flags > (BitmapMetalness | NativeTypedRoughness | NativeDerivedRoughness) ||
        ((entry.flags & NativeDerivedRoughness) &&
            (role != "response" || entry.encoding != "linear-rmaod" ||
                (entry.flags & NativeTypedRoughness))) ||
        (!entry.path.empty() &&
            (!ValidPackageImagePath(entry.path) || !entry.width || !entry.height ||
                !paths.insert(entry.path).second))) return false;
    const uint32_t maxSide = role == "albedo" || role == "response" ?
        MaxMaterialMapSide : MaxMaterialReferenceSide;
    if (entry.width > maxSide || entry.height > maxSide) return false;
    if (role == "albedo" && (entry.path.empty() || entry.encoding != "artwork-rgb" || entry.flags)) return false;
    if (role == "response" && (entry.path.empty() ||
        (entry.encoding != "linear-rmaod" && entry.encoding != "linear-rmaod-height"))) return false;
    if (!records.emplace(std::make_pair(name, role), std::move(entry)).second) return false;
  }
  return true;
}

std::string WritePackages(const PackageRecords &records) {
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << MaterialPackagesHeader << '\n';
  for (const auto &[key, entry] : records) {
    out << std::quoted(key.first) << ' ' << std::quoted(key.second) << ' ' << std::quoted(entry.path)
        << ' ' << entry.source << ' ' << entry.width << ' ' << entry.height << ' ' << entry.flags
        << ' ' << std::quoted(entry.encoding) << '\n';
  }
  return out.str();
}

PackageRecords ReadLegacyPackages() {
  PackageRecords legacy;
  const auto data = ReadMaterialFile(LegacyMapIndex, MaterialOverrideFileLimit);
  if (!data) return legacy;
  const size_t complete = data->find_last_of('\n');
  if (complete == std::string::npos) return legacy;
  std::istringstream input(data->substr(0, complete + 1));
  std::string line;
  while (std::getline(input, line)) {
    std::istringstream row(line);
    PackageEntry entry;
    std::string name, id, end, extra;
    if (row >> std::quoted(name) >> id >> entry.source >> entry.width >> entry.height >>
        entry.flags >> end && end == "end" && !(row >> extra) && id.size() == 24 &&
        id.find_first_not_of("0123456789abcdef") == std::string::npos &&
        entry.width > 0 && entry.width <= MaxMaterialMapSide &&
        entry.height > 0 && entry.height <= MaxMaterialMapSide && entry.flags <= 3) {
      entry.path = "pt/textures/" + id;
      entry.encoding = "v1";
      legacy[{inventory_paths::Normalize(name), "response"}] = std::move(entry);
    }
  }
  return legacy;
}

void LoadMaterialMaps() {
  const auto bytes = ReadMaterialFile(MaterialPackagesFile, MaterialOverrideFileLimit);
  PackageRecords index;
  materialPackagesReadable = ParsePackages(bytes, index);
  if (!materialPackagesReadable) {
    common->Warning("PT material package index could not be read. Keeping the previous packages.");
    return;
  }
  packages = std::move(index);
  packageDisk = bytes;
  auto records = ReadLegacyPackages();
  for (const auto &[key, entry] : packages)
    if (key.second == "response" || key.second == "albedo") records[key] = entry;
  std::map<std::pair<uint32_t, int>, MaterialMap> validated;
  uint64_t validatedBytes = 0;
  for (auto it = records.begin(); it != records.end();) {
    const std::string name = it->first.first;
    const int decl = DeclManagerFindMaterialIndex(name.c_str());
    const uint32_t key = gpu::MaterialEditorKey(decl);
    const idMaterial *material = key ? declManager->MaterialByIndex(decl) : nullptr;
    MaterialMapRecipe recipe;
    const bool hasAlbedo = records.count({name, "albedo"}) != 0;
    const bool valid = material && ReadMaterialMapRecipe(*material, recipe, hasAlbedo);
    do {
      const auto &role = it->first.second;
      const auto &entry = it->second;
      if (valid && (role == "response" || recipe.albedo)) {
        const bool albedo = role == "albedo";
        const auto &source = albedo ? recipe.albedo : recipe.source;
        const auto signature = albedo ? recipe.albedoSignature : recipe.signature;
        if (entry.source == signature && entry.width == (source ? source->width : 1) &&
            entry.height == (source ? source->height : 1) &&
            (albedo || (recipe.typed ?
                (entry.flags & BitmapMetalness) && !(entry.flags & NativeDerivedRoughness) :
                !(entry.flags & NativeTypedRoughness)))) {
          const auto path = entry.encoding == "v1" ?
              entry.path + (recipe.displacement ? "_rmaod.png" : "_rmao.png") : entry.path;
          const uint32_t size = 4u * entry.width * entry.height;
          if (size <= gpu::MaterialMapPixelCapacity - validatedBytes) {
            auto rgba = ReadMaterialMapPng(path, entry.width, entry.height);
            if (!rgba.empty()) {
              validatedBytes += size;
              uint32_t flags = entry.flags;
              // An unchanged estimate reserves R's bitmap priority while native
              // rays still derive roughness after their own texture filtering.
              if ((flags & NativeDerivedRoughness) && !MatchesNativeLegacyRoughness(source.get(), rgba))
                flags &= ~NativeDerivedRoughness;
              validated[{key, albedo ? 1 : 0}] =
                  {0, entry.width, entry.height, flags, 0, std::move(rgba)};
            } else common->Warning("PT material map missing or invalid: %s", path.c_str());
          } else common->Warning("PT texture package exceeds the active map storage budget: %s", path.c_str());
        }
      }
      ++it;
    } while (it != records.end() && it->first.first == name);
  }
  for (auto it = materialMaps.begin(); it != materialMaps.end();) {
    if (!validated.count(it->first)) it = materialMaps.erase(it);
    else ++it;
  }
  for (auto &[key, map] : validated) {
    const auto old = materialMaps.find(key);
    if (old != materialMaps.end() && old->second.rgba == map.rgba && old->second.flags == map.flags &&
        old->second.width == map.width && old->second.height == map.height) {
      map.offset = old->second.offset;
      continue;
    }
    materialMaps.erase(key);
  }
  for (auto &[key, map] : validated) {
    if (map.offset) continue;
    map.offset = FindMaterialMapSpace(key, uint32_t(map.rgba.size()));
    if (map.offset) {
      map.revision = ++materialRevision;
      materialMaps[key] = std::move(map);
    } else {
      materialMaps.erase(key);
      common->Warning("PT texture package exceeds the active map storage budget.");
    }
  }
}

const MaterialMap *ActivePackageMap(uint32_t key, int role, const MaterialSelection &selection) {
  const auto entry = materialMaps.find({key, role});
  return selection.edit.maps && entry != materialMaps.end() ? &entry->second : nullptr;
}

const char *EditSource(const MaterialMap *map, uint32_t domain, const MaterialSelection &selection, bool edited) {
  if (map && (!edited || (selection.priority & domain) == 0)) {
    if (domain == EditRoughness && (map->flags & NativeDerivedRoughness)) return "Native estimate (bitmap)";
    return "Bitmap";
  }
  if (edited) return "Edit";
  return "Native";
}

void RefreshMaterialRow(const std::string &name) {
  if (name.empty()) return;
  const auto key = gpu::MaterialEditorKey(DeclManagerFindMaterialIndex(name.c_str()));
  if (!key) return;
  const auto selection = EffectiveMaterialEdit(name, true);
  const auto &edit = selection.edit;
  std::array<uint32_t, 12> row{};
  row[0] = edit.sliders.Pack();
  if (edit.strength) {
    row[1] = uint32_t(edit.tint[0]) | (uint32_t(edit.tint[1]) << 8) | (uint32_t(edit.tint[2]) << 16);
    row[2] = uint32_t(edit.strength) | (uint32_t(edit.mode) << 16);
  }
  row[3] = selection.priority | (uint32_t(edit.cutoutShadow) << 3);
  for (int role = 0; role < 2; ++role) {
    if (const auto *map = ActivePackageMap(key, role, selection)) {
      const int word = 4 + role * 4;
      row[word] = map->offset;
      row[word + 1] = map->width;
      row[word + 2] = map->height;
      row[word + 3] = map->flags;
    }
  }
  auto &current = materialRows[key];
  if (current.words != row) current = {row, ++materialRevision};
}

void RefreshMaterialRows() {
  std::set<std::string> names;
  for (const auto &[key, row] : materialRows)
    if (const auto *material = declManager->MaterialByIndex(int(key - 1), false))
      names.insert(material->GetName());
  for (const auto &[name, edit] : legacyMaterials) names.insert(name);
  for (const auto &[name, edit] : savedMaterials) names.insert(name);
  for (const auto &[key, map] : materialMaps)
    if (const auto *material = declManager->MaterialByIndex(int(key.first - 1), false))
      names.insert(material->GetName());
  for (const auto &name : names) RefreshMaterialRow(name);
}

void WriteMaterialRows(nvrhi::ICommandList *cmd, nvrhi::IBuffer *buffer, uint64_t since) {
  uint32_t active = 0;
  for (const auto &[key, row] : materialRows) {
    if (row.words[0] || row.words[4]) active |= 1;
    if (row.words[2] || row.words[8]) active |= 2;
    if (row.words[3] & (3u << 3)) active |= 4;
    if (row.revision > since) cmd->writeBuffer(buffer, row.words.data(), sizeof(row.words),
        gpu::MaterialEditRowStart + uint64_t(key) * gpu::MaterialEditRowBytes);
  }
  for (const auto &[key, map] : materialMaps)
    if (map.revision > since) cmd->writeBuffer(buffer, map.rgba.data(), map.rgba.size(), map.offset);
  cmd->writeBuffer(buffer, &active, sizeof(active));
}

std::vector<byte> DecodeMapSource(const native_frontend::Image *source) {
  if (!source) return {0, 0, 0, 255};
  const auto &image = *source;
  const uint32_t paddedWidth = (image.width + 3u) & ~3u;
  const uint32_t paddedHeight = (image.height + 3u) & ~3u;
  std::vector<byte> rgba(size_t(paddedWidth) * paddedHeight * 4);
  idDxtDecoder dxt;
  const auto *blocks = image.packed.data() + image.mips.front().offset;
  if (image.packedFormat == native_frontend::Image::PackedFormat::BC1)
    dxt.DecompressImageDXT1(blocks, rgba.data(), int(paddedWidth), int(paddedHeight));
  else
    dxt.DecompressImageDXT5(blocks, rgba.data(), int(paddedWidth), int(paddedHeight));
  for (uint32_t y = 1; y < image.height; ++y)
    std::memmove(rgba.data() + size_t(y) * image.width * 4,
                rgba.data() + size_t(y) * paddedWidth * 4, size_t(image.width) * 4);
  rgba.resize(size_t(image.width) * image.height * 4);
  return rgba;
}

float LegacyMapRoughness(float luminance) {
  const float contrast = std::clamp((luminance - .214f) / (1.0f - .214f), 0.0f, 1.0f)
      + std::clamp(luminance / .214f, 0.0f, 1.0f) - 1.0f;
  const float f0 = .04f * std::exp2(2.0f * contrast);
  const float encoded = 2.0f * luminance;
  const float brightness = encoded <= .04045f ? encoded / 12.92f
      : std::pow((encoded + .055f) / 1.055f, 2.4f);
  const float power = std::max(0.0f, 8.0f * brightness / std::max(f0, .0001f) - 2.0f);
  return std::sqrt(2.0f / (power + 2.0f));
}


byte MaterialByte(float value) {
  return byte(std::lround(std::clamp(value, 0.f, 1.f) * 255.f));
}

float LegacyResponseSpecRoughness(const byte *rgb) {
  // Certified static and rigid responses select legacy gloss or typed RMAO.
  // Fallback/mirror modes from the older classifier are not published here.
  const float luma = (.2125f * rgb[0] + .7154f * rgb[1] + .0721f * rgb[2]) / 255.f;
  return LegacyMapRoughness(luma);
}

bool MatchesNativeLegacyRoughness(const native_frontend::Image *source, const std::vector<byte> &rgba) {
  const auto native = DecodeMapSource(source);
  if (native.size() != rgba.size()) return false;
  for (size_t i = 0; i < native.size(); i += 4) {
    if (rgba[i] != MaterialByte(std::sqrt(LegacyResponseSpecRoughness(native.data() + i))))
      return false;
  }
  return true;
}

void DecodePackageArtwork(const native_frontend::Image &image, std::vector<byte> &rgba) {
  using Encoding = native_frontend::Image::Encoding;
  for (size_t i = 0; i < rgba.size(); i += 4) {
    auto *p = rgba.data() + i;
    if (image.encoding == Encoding::YCoCg) {
      const float inv = 1.f / (p[2] * (31.875f / 255.f) + 1.f);
      const float co = (p[0] - 128.f) * (inv / 255.f), cg = (p[1] - 128.f) * (inv / 255.f);
      const float y = p[3] / 255.f;
      p[0] = MaterialByte(y + co - cg);
      p[1] = MaterialByte(y + cg);
      p[2] = MaterialByte(y - co - cg);
      p[3] = 255;
    } else if (image.encoding == Encoding::NormalWY) {
      const float x = p[3] * (2.f / 255.f) - 1.f, y = p[1] * (2.f / 255.f) - 1.f;
      const float inv = 1.f / std::sqrt(std::max(1.f, x*x + y*y));
      p[0] = MaterialByte(.5f + .5f * x * inv);
      p[1] = MaterialByte(.5f + .5f * y * inv);
      p[2] = MaterialByte(.5f + .5f * std::sqrt(std::max(0.f, 1.f - x*x - y*y)));
      p[3] = 255;
    } else if (image.encoding == Encoding::GreenAlpha) {
      p[3] = p[1];
      p[0] = p[1] = p[2] = 255;
    }
  }
}

void BakeMaterialTint(const MaterialEdit &edit, std::vector<byte> &rgba) {
  if (!edit.strength) return;
  const float strength = float(edit.strength) / TintStrengthMax;
  for (size_t i = 0; i < rgba.size(); i += 4) {
    for (int c = 0; c < 3; ++c) {
      const float base = rgba[i+c] / 255.f, tint = edit.tint[c] / 255.f;
      const float target = edit.mode == 1 ? base * tint : edit.mode == 2 ? std::max(base,tint) :
          edit.mode == 3 ? std::min(base,tint) : tint;
      rgba[i+c] = MaterialByte(base + strength * (target - base));
    }
  }
}

bool SaveMapPng(const std::string &path, const MaterialMap &map) {
  if (!MaterialPathAllowed(path) || ReadMaterialFile(path, 1)) return false;
  const auto temp = MaterialTempPath(path);
  if (ReadMaterialFile(temp, 1)) return false;
  auto *file = fileSystem->OpenFileWrite(temp.c_str(), "fs_savepath");
  if (!file) return false;
  struct PngSink { idFile *file; bool complete = true; } sink{file};
  const auto write = [](void *context, void *bytes, int size) {
    auto &stream = *static_cast<PngSink *>(context);
    if (stream.complete) stream.complete = stream.file->Write(bytes, size) == size;
  };
  const bool ok = stbi_write_png_to_func(write, &sink, int(map.width), int(map.height), 4,
      map.rgba.data(), int(map.width * 4)) != 0 && sink.complete;
  fileSystem->CloseFile(file);
  return ok && !ReadMaterialFile(path, 1) &&
      fileSystem->RenameFile(temp.c_str(), path.c_str(), "fs_savepath");
}

struct PackageExport {
  std::string role, program, encoding;
  MaterialMap map;
  uint32_t signature = 0;
};

std::string PackageFilePath(const std::string &name, const PackageExport &image, const PackageRecords &records) {
  std::string source = inventory_paths::Normalize(image.program);
  const size_t slash = source.rfind('/');
  const size_t extension = source.rfind('.');
  if (extension != std::string::npos && (slash == std::string::npos || extension > slash))
    source.resize(extension);
  const bool response = image.role == "response";
  if (response) {
    for (const std::string suffix : {"_rmaod", "_rmao", "_s"})
      if (source.size() > suffix.size() &&
          source.compare(source.size() - suffix.size(), suffix.size(), suffix) == 0) {
        source.resize(source.size() - suffix.size());
        break;
      }
    source += image.encoding == "linear-rmaod-height" ? "_rmaod" : "_rmao";
  }
  std::string path = "pt/" + source + ".png";
  if (!ValidPackageImagePath(path)) {
    const std::string normalized = inventory_paths::Normalize(name);
    const auto tail = normalized.substr(normalized.find_last_of('/') + 1);
    path = "pt/textures/materials/" + tail + "_" + image.role + ".png";
    if (!ValidPackageImagePath(path)) path = "pt/textures/materials/" + image.role + ".png";
  }
  const auto key = std::make_pair(name, image.role);
  const auto previous = records.find(key);
  if (previous != records.end() && !previous->second.path.empty() &&
      ReadMaterialMapPng(previous->second.path, image.map.width, image.map.height) == image.map.rgba)
    return previous->second.path;
  const auto isFree = [&](const std::string &candidate) {
    return std::none_of(records.begin(), records.end(), [&](const auto &entry) {
      return entry.second.path == candidate;
    }) && !ReadMaterialFile(candidate, 1);
  };
  if (path.find("/materials/") == std::string::npos && isFree(path)) return path;
  const size_t split = path.rfind('/');
  const auto digest = std::to_string(CRC32_BlockChecksum(name.data(), int(name.size())));
  const auto folder = path.substr(0, split + 1) + "pt_" + digest + "_" + image.role + "/";
  const auto stem = path.substr(split + 1, path.size() - split - 5);
  for (unsigned revision = 0; revision < 1000; ++revision) {
    const std::string candidate = folder + stem + (revision ? "_" + std::to_string(revision) : "") + ".png";
    if (!ValidPackageImagePath(candidate)) return {};
    if (isFree(candidate)) return candidate;
  }
  return {};
}

PackageExport ReferenceImage(std::string role, const idImage *image, std::string encoding,
                             std::string nativeDependency, uint64_t &remainingBytes) {
  PackageExport result;
  result.role = std::move(role);
  result.encoding = image ? std::move(nativeDependency) : "absent";
  if (!image) return result;
  const auto source = NativeSourceProvider::ReadMaterialMapSource(*image, MaxMaterialReferenceSide);
  if (source && source->width <= MaxMaterialReferenceSide && source->height <= MaxMaterialReferenceSide &&
      uint64_t(source->width) * source->height * 4 <= remainingBytes) {
    remainingBytes -= uint64_t(source->width) * source->height * 4;
    unsigned crc;
    CRC32_InitChecksum(crc);
    AddMaterialSourceSignature(crc, *source);
    CRC32_FinishChecksum(crc);
    result.signature = crc;
    result.program = source->program;
    result.map.width = source->width;
    result.map.height = source->height;
    result.map.rgba = DecodeMapSource(source.get());
    DecodePackageArtwork(*source, result.map.rgba);
    result.encoding = std::move(encoding);
  }
  return result;
}

std::string ExportMaterialPackage(MaterialEditorState &editor) {
  if (!materialPackagesReadable || ReadMaterialFile(MaterialPackagesFile, MaterialOverrideFileLimit) != packageDisk)
    return "Texture package index changed. Reload the profile before exporting.";
  if (!editor.mapCompatible || editor.pickWorld != config.epoch ||
      editor.pickDeclEpoch != NativeDeclEpoch121::bulk.load()) return "Pick a fixed PT material to export.";
  const auto *material = declManager->MaterialByIndex(int(editor.key - 1), false);
  MaterialMapRecipe recipe;
  if (!material || !ReadMaterialMapRecipe(*material, recipe, true))
    return "Export requires fixed diffuse and specular stages and supported source maps.";
  if (!recipe.albedo) return "Cannot export the diffuse source (unsupported format or image larger than 1024).";
  const auto selection = EffectiveMaterialEdit(editor.name, true);
  const auto *oldResponse = ActivePackageMap(editor.key, 0, selection);
  const auto *oldAlbedo = ActivePackageMap(editor.key, 1, selection);
  const auto sliders = MaterialSliders::Unpack(selection.edit.sliders.Pack());
  const bool applyRough = sliders.roughEnabled && (!oldResponse || (selection.priority & EditRoughness));
  const bool applyMetal = sliders.metalEnabled && (!oldResponse || !(oldResponse->flags & BitmapMetalness) ||
      (selection.priority & EditMetalness));

  PackageExport response{"response", recipe.source ? recipe.source->program : recipe.albedo->program,
      recipe.displacement ? "linear-rmaod-height" : "linear-rmaod", {}, recipe.signature};
  auto &map = response.map;
  map.width = recipe.source ? recipe.source->width : 1;
  map.height = recipe.source ? recipe.source->height : 1;
  if (oldResponse) {
    map.rgba = oldResponse->rgba;
    map.flags = oldResponse->flags;
  } else {
    map.rgba = DecodeMapSource(recipe.source.get());
    if (recipe.typed) {
      map.flags = BitmapMetalness | NativeTypedRoughness;
      if (!recipe.displacement)
        for (size_t i = 3; i < map.rgba.size(); i += 4) map.rgba[i] = 255;
    } else {
      map.flags = NativeDerivedRoughness;
      for (size_t i = 0; i < map.rgba.size(); i += 4) {
        const float roughness = LegacyResponseSpecRoughness(map.rgba.data() + i);
        map.rgba[i] = MaterialByte(std::sqrt(roughness));
        map.rgba[i+1] = roughness <= .3f ? 255 : 0;
        map.rgba[i+2] = map.rgba[i+3] = 255;
      }
    }
  }
  for (size_t i = 0; i < map.rgba.size(); i += 4) {
    if (applyRough) map.rgba[i] = MaterialByte(sliders.roughness);
    if (applyMetal) map.rgba[i+1] = MaterialByte(sliders.metalness);
  }
  if (applyRough) map.flags &= ~(NativeTypedRoughness | NativeDerivedRoughness);
  if (applyMetal) map.flags |= BitmapMetalness;
  const bool nativeRoughness = (map.flags & NativeDerivedRoughness) != 0;

  PackageExport albedo{"albedo", recipe.albedo->program, "artwork-rgb", {}, recipe.albedoSignature};
  albedo.map.width = recipe.albedo->width;
  albedo.map.height = recipe.albedo->height;
  if (oldAlbedo) albedo.map.rgba = oldAlbedo->rgba;
  else {
    albedo.map.rgba = DecodeMapSource(recipe.albedo.get());
    DecodePackageArtwork(*recipe.albedo, albedo.map.rgba);
  }
  if (!oldAlbedo || (selection.priority & EditTint)) BakeMaterialTint(selection.edit, albedo.map.rgba);

  uint64_t otherBytes = 0;
  for (const auto &[key, image] : materialMaps)
    if (key.first != editor.key) otherBytes += image.rgba.size();
  if (otherBytes + map.rgba.size() + albedo.map.rgba.size() > gpu::MaterialMapPixelCapacity)
    return "The active PT map storage is full.";

  std::vector<PackageExport> entries;
  entries.push_back(std::move(response));
  entries.push_back(std::move(albedo));
  uint64_t referenceBytes = MaterialReferenceBytes;
  entries.push_back(ReferenceImage("normal", recipe.surface.normal,
      "reference-tangent-rgb/native-uv", "native-normal", referenceBytes));
  entries.push_back(ReferenceImage("legacy-specular", recipe.typed ? nullptr : recipe.surface.specular,
      "reference-specular-rgb/native-uv", "native-legacy-specular", referenceBytes));
  if (recipe.surface.surfaceClass == SurfaceClass::Cutout) {
    std::ostringstream coverage;
    coverage.imbue(std::locale::classic());
    coverage << "reference-coverage/native-alpha-test stage " << recipe.surface.alphaTestStage
             << " threshold " << recipe.surface.alphaCutoff;
    entries.push_back(ReferenceImage("coverage", recipe.surface.coverage, coverage.str(), "native-cutout", referenceBytes));
    if (!recipe.surface.coverage) entries.back().encoding = "native-diffuse-derived-coverage";
  } else entries.push_back(ReferenceImage("coverage", nullptr, {}, {}, referenceBytes));

  int emissionCount = 0;
  for (int i = 0; i < material->GetNumStages(); ++i) {
    const auto *stage = material->GetStage(i);
    if (stage->lighting != SL_AMBIENT || stage->newStage || stage->stencilStage ||
        stage->texture.texgen != TG_EXPLICIT || !stage->texture.image ||
        (stage->drawStateBits & GLS_DSTBLEND_BITS) != GLS_DSTBLEND_ONE ||
        ((stage->drawStateBits & GLS_SRCBLEND_BITS) != GLS_SRCBLEND_ONE &&
         (stage->drawStateBits & GLS_SRCBLEND_BITS) != GLS_SRCBLEND_SRC_ALPHA)) continue;
    ++emissionCount;
    entries.push_back(ReferenceImage("emission-stage-" + std::to_string(i), stage->texture.image,
        "reference-emission-rgb/native-stage", "native-emission-stage", referenceBytes));
  }
  if (emissionCount == 0) {
    entries.push_back(ReferenceImage("emission", nullptr, {}, {}, referenceBytes));
    if (recipe.surface.emissiveStage >= 0) entries.back().encoding = "native-emission-stage";
  }

  auto next = packages;
  // The package owns only this declaration's records. Remove stale optional
  // roles from its index after the new set has been prepared.
  for (auto it = next.lower_bound({editor.name, ""}); it != next.end() && it->first.first == editor.name;) {
    const bool retained = std::any_of(entries.begin(), entries.end(), [&](const auto &image) {
      return image.role == it->first.second;
    });
    if (retained) ++it;
    else it = next.erase(it);
  }
  std::string firstPath;
  for (auto &image : entries) {
    std::string path;
    if (!image.map.rgba.empty()) {
      path = PackageFilePath(editor.name, image, next);
      if (path.empty()) return "Could not choose a safe export filename for " + image.role + ".";
      if (ReadMaterialMapPng(path, image.map.width, image.map.height) != image.map.rgba &&
          !SaveMapPng(path, image.map)) return "Could not write " + image.role + "; prior package kept.";
      if (firstPath.empty()) firstPath = path;
    }
    next[{editor.name, image.role}] = {path, image.encoding, image.signature, image.map.width,
        image.map.height, image.map.flags};
  }
  const auto index = WritePackages(next);
  if (index != packageDisk && !WriteMaterialText(MaterialPackagesFile, packageDisk, index))
    return "Could not publish the texture package; prior package kept.";
  LoadMaterialMaps();
  // These preview values have just been baked into the pictures. Do not tint
  // the new albedo a second time while the editor remains open.
  if (ActivePackageMap(editor.key, 1, selection)) editor.dirty &= ~EditTint;
  RefreshMaterialRows();
  common->Printf("PT material texture set exported for %s: %s\n", editor.name.c_str(), firstPath.c_str());
  const char *status = nativeRoughness ? "Estimated roughness exported. Native filtering retained. " :
      "Exported texture set. ";
  return status + firstPath + " (see pt/materials/packages.txt).";
}
