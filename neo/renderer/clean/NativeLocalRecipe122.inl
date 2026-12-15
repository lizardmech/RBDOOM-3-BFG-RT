// Included in the original ordered Product copy loop, after EVERY required
// material/light producer and numeric validator. Never certifies membership.
auto &local=*row.local122;const auto &resolved=valueRows[row.value];
const auto *canonical=state.CoveredSource(local.model,local.key);
if(!canonical || !canonical->product || !canonical->product->geometryRevision ||
    !local.draft122 || row.pose || row.sky)
  return fail(AdmissionCode::SourceRevisionUnready,"Local recipe lost its exact checked canonical source");
// Itemized Source/control, Charge/control, Product/control. Geometry receipt
// and default top-level material owners are additional below.
uint64_t localBytes=sizeof(Impl::Source)+OwnerBytes+sizeof(Charge)+OwnerBytes+
    sizeof(native_frontend::Products)+OwnerBytes+
    sizeof(std::vector<float>)+sizeof(std::string)+2*OwnerBytes+1;
const auto &geometry=canonical->product->GeometryData();
if(!Add(localBytes,resolved.surfaceBindingCount,
    sizeof(Impl::Binding)+sizeof(native_frontend::SurfaceMaterial)+sizeof(native_frontend::OpaqueSurface)) ||
    !Add(localBytes,sizeof(native_frontend::GeometryRevision)+OwnerBytes) ||
    !Add(localBytes,resolved.surfaceBindingCount))
  return fail(AdmissionCode::ByteOverflow,"Local recipe header extent overflows");
for(uint32_t ordinal=0;ordinal<resolved.surfaceBindingCount;++ordinal) {
  const auto &leaf=resolved.surfaceBindings[ordinal];if(leaf.diagnosticSurfaceOmitted)continue;
  if(!Add(localBytes,leaf.registerCount,sizeof(float)) ||
      !Add(localBytes,std::strlen(leaf.effectiveMaterial->GetFileName())+1+sizeof(std::string)+sizeof(std::vector<float>)+2*OwnerBytes))
    return fail(AdmissionCode::ByteOverflow,"Local constant material extent overflows");
  const std::shared_ptr<const native_frontend::Image> roles[]={leaf.readyImage,leaf.readyNormal,leaf.readySpecular,leaf.readyCoverage,leaf.readyEmission};
  for(const auto &image:roles)if(image && (!Add(localBytes,sizeof(native_frontend::Image)+OwnerBytes) || !Add(localBytes,image->DynamicPayloadBytes())))
    return fail(AdmissionCode::ByteOverflow,"Local image role extent overflows");
}
// A missing receipt follows the original checked geometry copier. Its transient
// full geometry allocation is separately reserved before Copy can allocate.
uint64_t copyBytes=sizeof(native_frontend::Geometry)+OwnerBytes+
    sizeof(native_frontend::GeometryRevision)+OwnerBytes;
if(!Add(copyBytes,resolved.surfaceBindingCount))
  return fail(AdmissionCode::ByteOverflow,"Local checked validation mask scratch extent overflows");
if(!Add(copyBytes,geometry.vertices.size(),sizeof(native_frontend::Vertex)) ||
    !Add(copyBytes,geometry.indices.size(),sizeof(uint32_t)) ||
    !Add(copyBytes,geometry.surfaces.size(),sizeof(native_frontend::Geometry::SurfaceRange)) ||
    !Add(copyBytes,geometry.skinInfluences.size(),sizeof(native_frontend::Geometry::SkinInfluence)))
  return fail(AdmissionCode::ByteOverflow,"Local checked geometry scratch extent overflows");
auto localCopyCharge=Charge::Reserve(state.budget,copyBytes,false,NativeRetainedReservationSite::CurrentScratch);
local.outputLease122=Charge::Reserve(state.budget,localBytes,false,NativeRetainedReservationSite::Factory);
native_frontend::Products admitted;
if(auto status=materialCapture->Copy(resolved,admission,admitted,next->copies))return status;
if(!admitted.geometryRevision || !admitted.geometryRevision->HasNativeValidation() ||
    !(admitted.instance.source==local.key) || !SameGeometry(admitted.GeometryData(),geometry))
  return fail(AdmissionCode::SourceRevisionUnready,"Local admitted variant differs from its complete canonical mesh");
// Exact newly admitted mask/validation survives; only immutable vertex/index
// storage is shared. No Product/root/Factory predecessor chain is retained.
admitted.geometryRevision=std::shared_ptr<const native_frontend::GeometryRevision>(
    new native_frontend::GeometryRevision(*admitted.geometryRevision,canonical->product->geometryRevision->retainedGeometry_),
    [held=local.outputLease122](const native_frontend::GeometryRevision *p){delete p;});
SealMaterial(admitted.material,local.outputLease122);
local.bindings.reserve(admitted.surfaceMaterials.size());local.bindingsClosed121=true;
for(uint32_t ordinal=0;ordinal<admitted.surfaceMaterials.size();++ordinal) {
  auto &surface=admitted.surfaceMaterials[ordinal];Impl::Binding binding;
  binding.material=selectionOwners[slot].Effective(ordinal);
  binding.materialIdentity=binding.material->CleanLifetimeIdentity();binding.materialVersion=binding.material->CleanMutationVersion();
  if(!surface.diagnosticOmitted) {
    binding.selection=CapturePrototypeMaterialSelection(binding.material);
    binding.registerCount=uint32_t(binding.material->GetNumRegisters());
    if(!binding.material->ConstantRegisters() || surface.material.sky)
      return fail(AdmissionCode::UnsupportedMaterial,"Local constant recipe changed after ordered admission");
    binding.images=NativeSelectedMaterialImages(row.Parms(),binding.material,binding.selection,
        surface.image && surface.image->encoding==native_frontend::Image::Encoding::YCoCg,admission.allowOrdinaryEmission,false);
    SealMaterial(surface.material,local.outputLease122);
    if(surface.image)surface.image=SealImage(surface.image,local.outputLease122);
    for(uint32_t o=0;o<admitted.opaqueSurfaces.size();++o)if(admitted.opaqueSurfaces[o].ordinal==ordinal)binding.ordinary=o;
    // Use precisely the Stage121 cohort policy; checked variants outside it
    // remain row-local fallback, never an authority upgrade.
    local.bindingsClosed121&=binding.material->Coverage()==MC_OPAQUE;
  }
  local.bindingsClosed121&=binding.material->CleanMutationComplete() && binding.material->GetState()==DS_PARSED &&
      (binding.material->ConstantRegisters() || binding.material->GetNumStages()==0) && binding.material->Deform()==DFRM_NONE;
  for(int stage=0;stage<binding.material->GetNumStages();++stage) {
    const auto *v=binding.material->GetStage(stage);
    local.bindingsClosed121&=!v->newStage && !v->stencilStage && !v->hasAlphaTest && !v->ignoreAlphaTest &&
        !v->texture.cinematic && !v->texture.dynamic && v->texture.texgen==TG_EXPLICIT;
  }
  local.bindings.push_back(binding);
}
for(auto &ordinary:admitted.opaqueSurfaces) {
  if(ordinary.normal)ordinary.normal=SealImage(ordinary.normal,local.outputLease122);
  if(ordinary.specular)ordinary.specular=SealImage(ordinary.specular,local.outputLease122);
  if(ordinary.coverage)ordinary.coverage=SealImage(ordinary.coverage,local.outputLease122);
  if(ordinary.emission)ordinary.emission=SealImage(ordinary.emission,local.outputLease122);
}
local.product=Freeze(std::move(admitted),local.outputLease122);
NativeRetainedSelection localSelection(selectionOwners.get(),state.slots);localSelection.SetLocalScope123(&slot,1);
if(localMetadata122>=limits.metadataBytes)
  return fail(AdmissionCode::CapacityExceeded,"No remaining local dependency metadata allowance",localMetadata122,limits.metadataBytes);
if(auto status=NativeRetainedDependencies::SeedRecipe122(world,membership,config,stamp,local.product,
    limits.metadataBytes-localMetadata122,local.facts122,localSelection))return status;
if(!Add(localMetadata122,local.facts122->LogicalBytes()))
  return fail(AdmissionCode::ByteOverflow,"Local dependency metadata extent overflows");
// New unselected-image dependency facts lack writer subscription closure.
// Keep this affected recipe checked until that independent gap is closed;
// all untouched closed siblings remain on the original dirty-only route.
local.bindingsClosed121=false;
local.outputBytes122=localBytes;local.draft122.reset();row.valueChanged=false;
