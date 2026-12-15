// SPDX-License-Identifier: GPL-3.0-or-later
// Encode the shader-facing material rows and their texture bindings.
// Included by StaticWorldPrepare.cpp in its private implementation context.

uint32_t Word(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}
uint32_t Basis(const float *v) {
  uint32_t result = 0;
  for (unsigned i = 0; i < 3; ++i)
    result |=
        (uint32_t(int(std::round(std::clamp(v[i], -1.0f, 1.0f) * 127))) & 255u)
        << (8 * i);
  return result;
}
void Float4(std::vector<uint32_t> &v, size_t offset, float x, float y, float z,
            float w) {
  v[offset] = Word(x);
  v[offset + 1] = Word(y);
  v[offset + 2] = Word(z);
  v[offset + 3] = Word(w);
}
using TextureKey = std::tuple<uint64_t, uint64_t, uint32_t, uint32_t, uint32_t,
                              uint32_t, uint32_t>;
bool SameResidentImage(const std::shared_ptr<const native_frontend::Image> &,
                       const std::shared_ptr<const native_frontend::Image> &);
template<class F> void ShadingParts(const PreparedStaticWorld &catalogue,F visit) {
  const auto &base=catalogue.baseStorage?*catalogue.baseStorage:catalogue;
  uint32_t materials=0,textures=0;
  auto part=[&](const PreparedStaticWorld &p) {
    visit(p,materials,textures);materials+=uint32_t(p.responses.size()/28);textures+=uint32_t(p.textures.size());
  };
  part(base);
  if(catalogue.baseStorage)for(const auto &batch:catalogue.rigidBatches)part(*batch->packed);
}
uint32_t ShadingFlags(const PreparedStaticWorld &p,uint32_t material) {
  uint32_t flags=gpu::Absent;
  ShadingParts(p,[&](const auto &part,uint32_t first,uint32_t) {
    if(material>=first && material-first<part.skyMaterialFlags.size())flags=part.skyMaterialFlags[material-first];
  });return flags;
}
// Reference sink keeps the original encoder shared by immutable source packing
// and material-only tails; neither adapter can trigger geometry preparation.
struct MaterialOutput {
  std::vector<uint32_t> &responses,&coverage,&skyMaterialFlags;
  std::vector<PreparedStaticTexture> &textures;
  native_frontend::Image::Sampler &sampler;bool &hasSampler;
  template<class T> explicit MaterialOutput(T &p):responses(p.responses),coverage(p.coverage),
      skyMaterialFlags(p.skyMaterialFlags),textures(p.textures),sampler(p.sampler),hasSampler(p.hasSampler){}
};
struct Textures {
  Builder &b;
  MaterialOutput out;
  std::map<TextureKey, uint32_t> indices;
  const PreparedStaticWorld *prefix=nullptr;
  uint32_t Add(std::shared_ptr<const native_frontend::Image> source,
               const float color[4], bool packed) {
    using I = native_frontend::Image;
    b.Need(source && source->revision.Valid() && source->width &&
               source->height,
           AdmissionCode::SourceRevisionUnready,
           "Static texture revision/dimensions unavailable");
    const auto &im = *source;
    b.Need(uint64_t(im.width) * im.height <= b.limit.imagePixels,
           AdmissionCode::CapacityExceeded,
           "Static texture pixel capacity exceeded",
           uint64_t(im.width) * im.height, b.limit.imagePixels);
    b.Need(uint64_t(im.width) * im.height <= SIZE_MAX / 16,
           AdmissionCode::ByteOverflow,
           "Static texture host byte extent overflow");
    b.Need(im.HasRetainedMaterialSampler() &&
               (im.address != native_frontend::Address::Clamp || packed),
           AdmissionCode::UnsupportedImage,
           "Static texture sampler is outside retained supported subset");
    const auto retainedSampler = im.RetainedMaterialSampler();
    if (out.hasSampler)
      b.Need(
          out.sampler.minLinear == retainedSampler.minLinear &&
              out.sampler.magLinear == retainedSampler.magLinear &&
              out.sampler.mipLinear == retainedSampler.mipLinear &&
              out.sampler.repeat == retainedSampler.repeat &&
              out.sampler.anisotropy == retainedSampler.anisotropy,
          AdmissionCode::UnsupportedImage,
          "One retained sampler cannot represent mixed native sampler states");
    else {
      out.sampler = retainedSampler;
      out.hasSampler = true;
    }
    TextureKey key{im.revision.identity, im.revision.revision, packed ? 1u : 0u,
                   Word(color[0]),       Word(color[1]),       Word(color[2]),
                   Word(color[3])};
    uint32_t prefixCount=0,resident=gpu::Absent;
    if(prefix)ShadingParts(*prefix,[&](const auto &part,uint32_t,uint32_t first) {
      prefixCount=first+uint32_t(part.textures.size());
      for(uint32_t i=0;i<part.textures.size();++i) {
        const auto &t=part.textures[i];
        if(t.packed==packed && std::memcmp(t.tint,color,16)==0 && SameResidentImage(t.source,source))resident=first+i;
      }
    });
    if(resident!=gpu::Absent)return resident;
    auto found = indices.find(key);
    if (found != indices.end()) {
      const auto &before = *out.textures[found->second].source;
      b.Need(source.get() == &before ||
                 (before.width == im.width && before.height == im.height &&
                  before.rgba == im.rgba && before.packed == im.packed &&
                  before.packedFormat == im.packedFormat &&
                  before.encoding == im.encoding && before.usage == im.usage &&
                  before.mips.size() == im.mips.size() &&
                  (im.mips.empty() ||
                   std::memcmp(before.mips.data(), im.mips.data(),
                               im.mips.size() *
                                   sizeof(native_frontend::Image::Mip)) == 0)),
             AdmissionCode::InvalidIdentity,
             "One texture revision describes conflicting immutable content");
      return prefixCount+found->second;
    }
    b.Need(prefixCount+out.textures.size() < b.limit.textures &&
               out.textures.size() < UINT32_MAX-prefixCount,
           AdmissionCode::CapacityExceeded,
           "Static texture descriptor capacity exceeded",
           prefixCount+out.textures.size() + 1, b.limit.textures);
    PreparedStaticTexture texture;
    std::memcpy(texture.tint,color,16);texture.packed=packed;
    texture.source = std::move(source);
    b.Charge(1, sizeof(PreparedStaticTexture));
    if (packed) {
      b.Need(I::ValidMipCount(im.width, im.height, im.mips.size()) &&
                 (im.packedFormat == I::PackedFormat::BC1 ||
                  im.packedFormat == I::PackedFormat::BC3),
             AdmissionCode::UnsupportedImage, "Incomplete native BC mip chain");
      uint64_t total = 0;
      for (size_t level = 0; level < im.mips.size(); ++level) {
        const auto &m = im.mips[level];
        const uint32_t width = std::max(im.width >> level, 1u),
                       height = std::max(im.height >> level, 1u);
        const uint64_t pitch =
                           ((uint64_t(width) + 3) / 4) *
                           (im.packedFormat == I::PackedFormat::BC1 ? 8u : 16u),
                       size = pitch * ((uint64_t(height) + 3) / 4);
        b.Need(m.width == width && m.height == height && m.offset == total &&
                   m.rowPitch == pitch && m.bytes == size &&
                   total <= im.packed.size() &&
                   size <= im.packed.size() - total,
               AdmissionCode::UnsupportedImage,
               "Native BC mip ranges disagree with complete image");
        total += size;
      }
      b.Need(total == im.packed.size(), AdmissionCode::UnsupportedImage,
             "Native BC payload has extra/missing bytes");
    } else {
      b.Need(im.packedFormat == I::PackedFormat::None &&
                 im.encoding == I::Encoding::Rgba &&
                 im.rgba.size() == uint64_t(im.width) * im.height * 4,
             AdmissionCode::UnsupportedImage, "Incomplete native RGBA image");
      b.Charge(im.rgba.size(), sizeof(float));
      texture.rgba32f.reserve(im.rgba.size());
      for (size_t i = 0; i < im.rgba.size(); ++i) {
        b.Need(i % 4 != 3 || im.rgba[i] == 255, AdmissionCode::UnsupportedImage,
               "Translucent RGBA texel is unsupported");
        texture.rgba32f.push_back(im.rgba[i] / 255.0f * color[i % 4]);
      }
    }
    uint32_t index = uint32_t(out.textures.size());
    out.textures.push_back(std::move(texture));
    indices.emplace(key, index);
    return prefixCount+index;
  }
};
using MaterialIndices=std::map<std::pair<std::vector<uint32_t>,std::vector<uint32_t>>,uint32_t>;
uint32_t EncodeMaterial(Builder &b,MaterialOutput out,Textures &textures,MaterialIndices &materialIndices,
    uint32_t materialBase,const InstanceSnapshot &instance,bool skinned,
    const native_frontend::SurfaceMaterial &binding,
    const native_frontend::OpaqueSurface *ordinary,const float color[4],bool fixedEmission=false,
    bool compiledArea=false,bool compiledRigid=false) {
  const auto &root=b.root;const auto &limits=b.limit;
  const auto &m=binding.material;
  uint32_t material=gpu::Absent;
  std::vector<uint32_t> response(28), coverage(12);
  Float4(response, 0, 1, 1, 1, 1);
  Float4(response, 4, 0, 0, 0, 1);
  for (unsigned i = 8; i <= 12; ++i)
    response[i] = gpu::Absent;
  for (unsigned i = 15; i < 25; ++i)
    response[i] = 1;
  coverage[1] = coverage[2] = gpu::Absent;
  for (unsigned i = 4; i < 8; ++i)
    coverage[i] = 1;
  Float4(coverage, 8, 1, 1, 1, 1);
  if (ordinary) {
    using I = native_frontend::Image;
    const bool intrinsicSpecular=ordinary->implicitSpecular;
    b.Need(!intrinsicSpecular || (ordinary->specular && ordinary->specular->nativeBlackSpecular),
           AdmissionCode::InvalidIdentity,"Implicit specular stage requires its native constant image product");
    const auto minimumStages=1u+unsigned(bool(ordinary->normal))+unsigned(bool(ordinary->specular) && !intrinsicSpecular)+unsigned(bool(ordinary->coverage));
    b.Need((m.SelectedStageCount()==minimumStages || (!ordinary->normal && m.SelectedStageCount()==minimumStages+1)) &&
               std::all_of(color, color + 4,
                           [](float f) { return f == 1; }) &&
               (ordinary->normal ? ordinary->normalRevision == ordinary->normal->revision :
                 !ordinary->normalRevision.identity && !ordinary->normalRevision.revision) &&
               (ordinary->specular ? ordinary->specularRevision == ordinary->specular->revision :
                 !ordinary->specularRevision.identity && !ordinary->specularRevision.revision) &&
               binding.image->usage == I::Usage::Diffuse &&
               binding.image->encoding == I::Encoding::YCoCg &&
               (!ordinary->normal || (ordinary->normal->usage == I::Usage::Normal &&
                 ordinary->normal->encoding == I::Encoding::NormalWY)) &&
               (!ordinary->specular || (ordinary->specular->usage == I::Usage::Specular &&
                 ordinary->specular->encoding == I::Encoding::Rgba)),
           AdmissionCode::UnsupportedMaterial,
           "Ordinary native material differs from retained BC/fake-PBR "
           "subset");
    response[8] = textures.Add(binding.image, color, true);
    if(ordinary->normal)response[10] = textures.Add(ordinary->normal, color, true);
    if(ordinary->specular)response[11] = textures.Add(ordinary->specular, color, true);
    response[14] = 2;
    response[19] = ordinary->normal ? ordinary->normal->width : 1;
    response[20] = ordinary->normal ? ordinary->normal->height : 1;
    response[21] = ordinary->specular ? ordinary->specular->width : 1;
    response[22] = ordinary->specular ? ordinary->specular->height : 1;
    response[26] = (2u << 18) | ((ordinary->specular && ordinary->specular->nativeRmao ? 1u : 2u) << 10);
    if(ordinary->emission) {
      const auto &em=*ordinary->emission;
      b.Need(root.emission.Valid() && !skinned && ordinary->emissionRevision.Valid() &&
               ordinary->emissionRevision==em.revision && em.usage==I::Usage::Emission &&
               em.encoding==I::Encoding::Rgba && ordinary->emissionStage<m.stages &&
               std::all_of(ordinary->emissionColor.begin(),ordinary->emissionColor.end(),
                           [](float f){return std::isfinite(f) && f>=0;}),
             AdmissionCode::UnsupportedMaterial,"Emissive static cohort certificate is invalid");
      // Dynamic energy is a separate material publication. Geometry's
      // immutable base table owns the texture/layout, not old RGB.
      if(fixedEmission && ordinary->emissionEnabled)
        Float4(response,4,ordinary->emissionColor[0],ordinary->emissionColor[1],ordinary->emissionColor[2],1);
      response[12]=textures.Add(ordinary->emission,color,true);
      response[14]|=8u|gpu::MaterialNativeAdditiveSrgb|(ordinary->emissionLightCandidate?0x20000u:0u);
      response[23]=em.width;response[24]=em.height;
    } else b.Need(!ordinary->emissionRevision.Valid() && ordinary->emissionStage==UINT32_MAX &&
                  !ordinary->emissionEnabled && ordinary->emissionColor==std::array<float,3>{},
                  AdmissionCode::UnsupportedMaterial,"Non-emissive surface carries stale emission state");
    if(ordinary->specularUsesSecondaryUv)
      b.Need(((compiledArea && !ordinary->frontCutout) || (compiledRigid && ordinary->frontCutout)) &&
             !skinned && ordinary->noEmitterShadow &&
             ordinary->coverage && ordinary->normal && ordinary->specular && !intrinsicSpecular &&
             ordinary->hasPrimaryUv && ordinary->hasNormalUv &&
             ordinary->primaryUvMatrix!=ordinary->normalUvMatrix,
             AdmissionCode::UnsupportedMaterial,"Secondary specular UV requires certified compiled coverage");
    if(ordinary->coverage) {
      const auto &alpha=*ordinary->coverage;
      const bool greenAlpha = alpha.usage==I::Usage::Coverage && alpha.encoding==I::Encoding::GreenAlpha &&
          alpha.packedFormat==I::PackedFormat::BC1;
      const bool nativeAlpha = compiledArea && ordinary->frontCutout && !ordinary->noEmitterShadow &&
          alpha.usage==I::Usage::Emission && alpha.encoding==I::Encoding::Rgba &&
          alpha.packedFormat==I::PackedFormat::BC3;
      b.Need(ordinary->coverageRevision.Valid() && ordinary->coverageRevision==alpha.revision &&
             (greenAlpha || nativeAlpha) && std::isfinite(ordinary->alphaCutoff) &&
             ordinary->alphaCutoff>=0 && ordinary->alphaCutoff<=1,
             AdmissionCode::UnsupportedImage,"Native cutout coverage receipt is invalid");
      response[9]=textures.Add(ordinary->coverage,color,true);
      response[13]=Word(ordinary->alphaCutoff);response[14]|=1u;
      response[17]=alpha.width;response[18]=alpha.height;
      const unsigned fields[]={14,9,8,13,17,18,15,16,0,1,2,3};
      // Exact retained Response112 -> Coverage48 projection.
      // Diffuse extents below are filled before the table is inserted.
      for(unsigned lane=0;lane<12;++lane)coverage[lane]=response[fields[lane]];
    } else b.Need(!ordinary->coverageRevision.Valid() && ordinary->alphaCutoff==0,
                  AdmissionCode::UnsupportedMaterial,"Opaque surface carries stale cutout state");
    // Material deduplication includes the routing bit. Alpha traversal only
    // needs the coverage flags and always samples the first UV pair.
    if(ordinary->specularUsesSecondaryUv)response[14]|=gpu::MaterialSpecularSecondaryUv;
  } else if(m.sky) {
    // Exact prototype terminal flags; never an emitter-table candidate.
    response[14]=0x40000u|8u;
    if(fixedEmission)coverage[0]=gpu::CandidateSkyAperture;
    Float4(response,4,1,1,1,1); // Native material provider replaces this terminal response.
  } else {
    b.Need(m.SelectedStageCount() == 2, AdmissionCode::UnsupportedMaterial,
           "Required static material stages are unsupported");
    response[8] = textures.Add(binding.image, color, false);
  }
  response[15] = binding.image?binding.image->width:1;
  response[16] = binding.image?binding.image->height:1;
  if(response[14]&1u){coverage[6]=response[15];coverage[7]=response[16];}
  if (!m.sky) response[25] |= m.editorMaterialKey << 16;
  auto key = std::make_pair(response, coverage);
  if(m.sky || (ordinary && ordinary->emission)) {
    // Each admitted owner/surface has independent current energy.
    // These words distinguish CPU keys only; they never enter the ABI.
    key.first.push_back(instance.handle.slot);
    key.first.push_back(uint32_t(instance.handle.generation));
    key.first.push_back(uint32_t(instance.handle.generation>>32));
    key.first.push_back(binding.ordinal);
  }
  auto found = materialIndices.find(key);
  if (found == materialIndices.end()) {
    b.Need(materialBase+materialIndices.size() < limits.materials &&
               materialIndices.size() < UINT32_MAX-materialBase,
           AdmissionCode::CapacityExceeded,
           "Static material table capacity exceeded",
           materialBase+materialIndices.size() + 1, limits.materials);
    material = materialBase+uint32_t(materialIndices.size());
    materialIndices.emplace(std::move(key), material);
    b.Charge(1, 164);
    out.skyMaterialFlags.push_back(m.staticWorldAnchor ? 9u : 1u);
    out.responses.insert(out.responses.end(), response.begin(),
                             response.end());
    out.coverage.insert(out.coverage.end(), coverage.begin(),
                            coverage.end());
  } else {
    material = found->second;
    // A shared shading record is eligible only if every native user
    // supplies the certificate, never because one user happened first.
    if (!m.staticWorldAnchor)
      out.skyMaterialFlags[material-materialBase] &= ~8u;
  }
  return material;
}
