// SPDX-License-Identifier: GPL-3.0-or-later
// Factory image selectors, registered ownership and binding ranges for retained capture.
// Included by NativeRetainedScene.cpp in its private implementation context.

void NativeRetainedScene::Impl::StageFactoryImageSelectors(Factory &draft,
    NativeWorldMembership &membership,uint64_t scratchAvailable) {
  // Cold-only planning. Store one link per image and exact factory source key,
  // even when the image occurs in multiple ordinals, roles or remapped recipes.
  constexpr uint32_t maxPairs=4096;
  constexpr uint32_t maxImagesPerOrdinal=2*(NativeOpaqueMaterial::MaxStages+3);
  constexpr uint64_t scratchBytes=maxPairs*sizeof(Factory::SelectorKey)+
      maxImagesPerOrdinal*sizeof(const idImage*)+2*OwnerBytes;
  if(scratchBytes>scratchAvailable)return;
  auto &provider=*membership.Sources();
  auto inbox=membership.WriterInbox121();
  if(!inbox || !attemptSequence121 || inbox->Sequence()!=attemptSequence121 ||
     !attemptDecl121 || NativeDeclEpoch121::Ready()!=attemptDecl121)return;
  try {
    const bool keepRanges=r_cleanUseFactoryBindingRanges.GetBool();
    auto scratch=Charge::Reserve(budget,scratchBytes,false,NativeRetainedReservationSite::SelectionScratch);
    auto keys=std::make_unique<Factory::SelectorKey[]>(maxPairs);
    auto *end=keys.get();
    using Kind=Factory::SelectorKey::Kind;
    auto offer=[&](Factory::SelectorKey key) {
      if(end==keys.get()+maxPairs)return;
      auto *at=std::lower_bound(keys.get(),end,key);
      if(at!=end && *at==key)return;
      std::move_backward(at,end,end+1);
      *at=key;
      ++end;
    };
    for(size_t recipeIndex=0;recipeIndex<draft.recipes.size() && end!=keys.get()+maxPairs;++recipeIndex) {
      const auto &recipe=draft.recipes[recipeIndex];
      if(recipe.ownerSlot>=slots || !recipe.model || typeid(*recipe.model)!=typeid(idRenderModelStatic) ||
         recipe.bindings.empty())continue;
      const auto &row=staged[recipe.ownerSlot];
      if(!row.live || !row.included || row.recipe!=recipeIndex || row.source>=draft.sources.size() ||
         !(row.handle==membership.Identity(recipe.ownerSlot)))continue;
      const auto &source=draft.sources[row.source];
      if(source.model!=recipe.model || !(source.key==recipe.key) ||
         recipe.bindings.size()!=size_t(NativeSurfaceCount(recipe.model)))continue;
      for(uint32_t ordinal=0;ordinal<recipe.bindings.size() && end!=keys.get()+maxPairs;++ordinal) {
        const auto *original=NativeSurface(recipe.model,int(ordinal)).Shader();
        const auto *effective=recipe.bindings[ordinal].material;
        const idImage *images[maxImagesPerOrdinal];
        uint32_t count=0;
        if(!original || !effective ||
           !NativeRetainedDependencies::AppendPlainSelectorImages(*draft.dependencies,original,images,uint32_t(std::size(images)),count) ||
           (effective!=original &&
            !NativeRetainedDependencies::AppendPlainSelectorImages(*draft.dependencies,effective,images,uint32_t(std::size(images)),count)))
          continue;
        offer({row.source,Kind::Material,original});
        if(effective!=original)offer({row.source,Kind::Material,effective});
        if(const auto *skin=row.Parms().customSkin)offer({row.source,Kind::Skin,skin});
        for(uint32_t index=0;index<count;++index)offer({row.source,Kind::Image,images[index]});
        if(keepRanges)
          for(unsigned role=0;role<3;++role)
            if(const auto *image=recipe.bindings[ordinal].images[role])offer({row.source,Kind::Image,image});
      }
    }
    const auto count=uint32_t(end-keys.get());
    if(!count)return;
    const auto imageCount=uint32_t(std::count_if(keys.get(),end,[](const auto &key){return key.kind==Kind::Image;}));
    uint64_t bytes=sizeof(Factory::SelectorImages)+sizeof(Charge)+4*OwnerBytes;
    if(!Add(bytes,imageCount,sizeof(Factory::SelectorImages::Entry)) ||
       !Add(bytes,count-imageCount,sizeof(Factory::SelectorImages::Declaration)))return;
    auto charge=Charge::Reserve(budget,bytes,false,NativeRetainedReservationSite::Factory);
    auto result=std::make_unique<Factory::SelectorImages>();
    result->charge=std::move(charge);
    if(imageCount)result->links=std::make_unique<Factory::SelectorImages::Entry[]>(imageCount);
    if(count>imageCount)result->declarations=std::make_unique<Factory::SelectorImages::Declaration[]>(count-imageCount);
    const int anisotropy=cvarSystem->GetCVarInteger("r_maxAnisotropicFiltering");
    for(auto *key=keys.get();key!=end;++key) {
      const auto &source=draft.sources[key->source];
      if(key->kind==Kind::Image) {
        auto &entry=result->links[result->count];
        if(!provider.TryObserveImageSelector(source.model,source.key,static_cast<const idImage*>(key->native),
            anisotropy,entry.dependency))continue;
        entry.key=*key;
        ++result->count;
        continue;
      }
      auto &entry=result->declarations[result->declarationCount];
      const bool observed=key->kind==Kind::Material ?
          provider.TryObserveMaterialBinding(source.model,source.key,static_cast<const idMaterial*>(key->native),entry.dependency) :
          provider.TryObserveSkinBinding(source.model,source.key,static_cast<const idDeclSkin*>(key->native),entry.dependency);
      if(observed){entry.key=*key;++result->declarationCount;}
    }
    if(result->count || result->declarationCount) {
      draft.selectorImages=std::move(result);
      if(keepRanges)CompleteFactoryBindingRanges(draft,membership);
    }
  } catch(const ReservationRefused &) {
    // No links are required for the current checked route.
  } catch(const std::bad_alloc &) {
    // A partial draft unlinks on unwind without modifying the accepted factory.
  }
}
namespace {
bool BindingAssignmentOwned(const idRenderModelStatic &model) {
  // The OBJ loader builds private static surfaces just like the file-binary
  // route. Neither kind can keep this authority after a shallow raw export.
  return model.IsCleanOwnedProcArea() || model.CleanOwnedFileBindingKey().Valid() ||
      (!model.IsStaticWorldModel() && !model.HasCleanWritableMeshAlias120() &&
       model.LastSuccessfulStaticLoad117()==StaticLoadOrigin117::FileText &&
       idStr::CheckExtension(model.Name(),".obj") && model.CompletedCleanSourceKey().Valid());
}
bool BindingOwnerSupported(const idRenderEntityLocal &definition) {
  const auto &input=definition.ReadCleanParms();
  return !definition.HasCleanWritableParmsAlias120() && !definition.needsPortalSky &&
      !definition.decals && !definition.overlays && !input.customShader &&
      !input.callback && !input.callbackData && !input.joints && !input.numJoints &&
      !input.remoteRenderView && !input.gui[0] && !input.gui[1] && !input.gui[2] &&
      !input.referenceSound && !input.referenceShader;
}
}

void NativeRetainedScene::Impl::StageRegisteredCensus(Factory &draft,
    NativeWorldMembership &membership,uint64_t ordinals,RegisteredCensusStage &stage) {
  // Optional, cold-only storage. The fixed bounds limit both the allocation
  // charge and writer fan-out. Failure leaves the untouched checked path.
  constexpr uint64_t maxOrdinals=16384,maxMaterials=2048;
  constexpr uint64_t maxImages=NativeOpaqueMaterial::MaxStages+3;
  const auto bulk=NativeDeclEpoch121::bulk.load(std::memory_order_acquire);
  const auto inbox=membership.WriterInbox121();
  using Stage=RegisteredCensusStage;
  if(!bulk || !inbox || inbox->Sequence()!=attemptSequence121 || NativeDeclEpoch121::Ready()!=attemptDecl121) {
    stage.Decline("writer");return;
  }
  if(!ordinals || ordinals>maxOrdinals) {stage.Decline("ordinal_ceiling");return;}
  const auto dependencyBytes=draft.dependencies->LogicalBytes();
  if(dependencyBytes>limits.metadataBytes) {stage.Decline("metadata_ceiling");return;}
  const auto metadataAvailable=limits.metadataBytes-dependencyBytes;
  // One retained charge owns permanent storage. Replacement subscriber arrays
  // take their full charge while the old allocation still exists.
  auto &charge=draft.registeredCensusCharge.emplace(budget,0,false);
  struct OptionalLimit {};
  auto add=[&](Stage::Kind category,uint64_t bytes) {
    uint64_t total=charge.bytes,part=stage.live[category];
    if(!Add(total,bytes) || !Add(part,bytes)) {
      stage.result="overflow";throw OptionalLimit{};
    }
    stage.requestedTotal=std::max(stage.requestedTotal,total);
    stage.requested[category]=std::max(stage.requested[category],part);
    if(total>stage.available || total>metadataAvailable) {
      stage.result=total>stage.available?"scratch_ceiling":"metadata_ceiling";
      throw OptionalLimit{};
    }
    Charge::Admit(budget,bytes,false,NativeRetainedReservationSite::Factory);
    charge.bytes=total;
    stage.live[category]=part;
    stage.peak[category]=std::max(stage.peak[category],part);
    stage.peakTotal=std::max(stage.peakTotal,total);
  };
  auto release=[&](Stage::Kind category,uint64_t bytes) {
    stage.live[category]-=bytes;
    charge.bytes-=bytes;
    budget->Release(bytes,false);
  };
  try {
    auto &provider=*membership.Sources();
    const auto anisotropy=cvarSystem->GetCVarInteger("r_maxAnisotropicFiltering");
    const auto observe=[&](const Source &source,const idMaterial *material) -> RegisteredCensusMaterial * {
      if(!material)return nullptr;
      auto found=draft.registeredMaterials.find(material);
      if(found!=draft.registeredMaterials.end())return found->second.get();
      if(draft.registeredMaterials.size()==maxMaterials) {stage.Decline("material_ceiling");return nullptr;}
      const auto authored=material->ReadCleanOpaqueMaterial();
      if(!authored) {stage.Decline("material_authority");return nullptr;}
      const idImage *images[maxImages]{};
      uint32_t count=0;
      if(!NativeRetainedDependencies::AppendPlainSelectorImages(*draft.dependencies,material,images,
          uint32_t(std::size(images)),count)) {stage.Decline("selector_facts");return nullptr;}
      std::sort(images,images+count,std::less<const idImage *>{});
      count=uint32_t(std::unique(images,images+count)-images);
      constexpr uint64_t materialBytes=sizeof(RegisteredCensusMaterial)+2*OwnerBytes;
      const uint64_t imageBytes=count?uint64_t(count)*sizeof(NativeImageSelectorDependency)+OwnerBytes:0;
      add(Stage::Materials,materialBytes);
      auto group=std::make_unique<RegisteredCensusMaterial>();
      group->authored=authored;
      if(!provider.TryObserveMaterialBinding(source.model,source.key,material,group->declaration,
          group.get(),RegisteredCensusMaterial::Withdraw)) {
        stage.Decline("material_link");group.reset();release(Stage::Materials,materialBytes);return nullptr;
      }
      if(count) {
        add(Stage::Images,imageBytes);
        group->images=std::make_unique<NativeImageSelectorDependency[]>(count);
      }
      for(uint32_t i=0;i<count;++i) {
        if(!provider.TryObserveImageSelector(source.model,source.key,images[i],anisotropy,group->images[i],
            group.get(),RegisteredCensusMaterial::Withdraw)) {
          stage.Decline("image_link");group.reset();
          release(Stage::Images,imageBytes);release(Stage::Materials,materialBytes);return nullptr;
        }
        group->imageKeys[i]=images[i];
      }
      group->imageCount=count;
      auto *registered=group.get();
      draft.registeredMaterials.emplace(material,std::move(group));
      return registered;
    };
    for(auto &recipe:draft.recipes) {
      if(recipe.ownerSlot>=slots || !recipe.product || recipe.bindings.empty() || recipe.sky)continue;
      const auto &row=staged[recipe.ownerSlot];
      if(!row.live || !row.included || row.pose || row.local122 || !row.definition ||
          !BindingOwnerSupported(*row.definition) || row.source>=draft.sources.size())continue;
      auto &source=draft.sources[row.source];
      if(!source.model || typeid(*source.model)!=typeid(idRenderModelStatic) ||
          source.model!=recipe.model || !(source.key==recipe.key) ||
          recipe.bindings.size()!=size_t(NativeSurfaceCount(source.model)) ||
          recipe.product->surfaceMaterials.size()!=recipe.bindings.size())continue;
      const auto family=RegisteredCensusFamily(*source.model);
      if(!(source.model->CleanRegisteredAssignmentKey()==source.key)) {
        stage.Decline("assignment_key");
        stage.exceptions[family]+=recipe.bindings.size();
        continue;
      }
      const uint64_t extent=recipe.bindings.size();
      if(extent>maxOrdinals) {stage.result="recipe_extent";throw OptionalLimit{};}
      if(!source.authoredAssignments) {
        add(Stage::Assignments,extent*sizeof(Source::Assignment)+OwnerBytes);
        source.authoredAssignments=std::make_unique<Source::Assignment[]>(extent);
        for(uint32_t ordinal=0;ordinal<extent;++ordinal) {
          const auto surface=NativeSurface(source.model,int(ordinal));
          source.authoredAssignments[ordinal]={surface.Shader(),bool(surface.Geometry())};
        }
      }
      auto &registered=recipe.registeredCensus;
      constexpr uint64_t recipeBytes=sizeof(RegisteredCensusRecipe)+OwnerBytes;
      add(Stage::Recipes,recipeBytes);
      registered=std::make_unique<RegisteredCensusRecipe>();
      registered->skin=row.Parms().customSkin;
      if(registered->skin && !provider.TryObserveSkinBinding(source.model,source.key,registered->skin,
          registered->skinLink,registered.get(),RegisteredCensusRecipe::Withdraw)) {
        stage.Decline("skin_link");registered.reset();release(Stage::Recipes,recipeBytes);
        stage.exceptions[family]+=extent;
        continue;
      }
      const uint64_t exceptionBytes=extent*sizeof(uint32_t)+OwnerBytes;
      add(Stage::Recipes,exceptionBytes);
      registered->exceptions=std::make_unique<uint32_t[]>(extent);
      for(uint32_t ordinal=0;ordinal<recipe.bindings.size();++ordinal) {
        const auto &assignment=source.authoredAssignments[ordinal];
        const auto &binding=recipe.bindings[ordinal];
        // Leave all omitted leaves and nonconstant/exceptional siblings in the
        // native selector. No omitted image is made pixel-ready by observing.
        if(!recipe.product->surfaceMaterials[ordinal].diagnosticOmitted && assignment.hasGeometry &&
            !binding.dynamic && !binding.sky && binding.selection.emissionStage<0 &&
            !binding.selection.hasAlphaTest && (binding.ordinary==UINT32_MAX ||
              binding.ordinary<recipe.product->opaqueSurfaces.size())) {
          auto *original=observe(source,assignment.original);
          auto *effective=assignment.original==binding.material?original:observe(source,binding.material);
          const auto sampledReady=[&] {
            if(!effective)return false;
            const auto &surface=recipe.product->surfaceMaterials[ordinal];
            const auto *opaque=binding.ordinary==UINT32_MAX?nullptr:&recipe.product->opaqueSurfaces[binding.ordinary];
            const native_frontend::ImageRevision revisions[]={surface.imageRevision,
                opaque?opaque->normalRevision:native_frontend::ImageRevision{},
                opaque?opaque->specularRevision:native_frontend::ImageRevision{}};
            for(unsigned role=0;role<binding.images.size();++role) {
              const auto *image=binding.images[role];
              if(role>=std::size(revisions)) {if(image)return false;continue;}
              if(!image) {if(revisions[role].Valid())return false;continue;}
              const auto end=effective->imageKeys.cbegin()+effective->imageCount;
              const auto match=std::find(effective->imageKeys.cbegin(),end,image);
              NativeImageSelectorFacts facts;
              if(match==end || !provider.ReadImageSelector(effective->images[match-effective->imageKeys.cbegin()],
                  anisotropy,facts) || !facts.pixelsReady || !(facts.pixels==revisions[role]))return false;
            }
            return true;
          };
          if(original && sampledReady()) {
            const auto enroll=[&](RegisteredCensusMaterial &group) {
              const std::lock_guard lock(group.mutex);
              if(!group.valid)return false;
              if(group.recipeCount && group.recipes[group.recipeCount-1]==registered.get())return true;
              if(group.recipeCount==group.recipeCapacity) {
                const uint32_t capacity=std::min<uint32_t>(maxOrdinals,
                    group.recipeCapacity?group.recipeCapacity*2:1);
                if(capacity<=group.recipeCount) {stage.Decline("subscriber_ceiling");return false;}
                const auto bytes=[](uint32_t n) -> uint64_t {
                  return n?uint64_t(n)*sizeof(RegisteredCensusRecipe *)+OwnerBytes:0;
                };
                add(Stage::Subscribers,bytes(capacity));
                auto replacement=std::make_unique<RegisteredCensusRecipe *[]>(capacity);
                if(group.recipeCount)std::copy_n(group.recipes.get(),group.recipeCount,replacement.get());
                group.recipes=std::move(replacement);
                release(Stage::Subscribers,bytes(group.recipeCapacity));
                group.recipeCapacity=capacity;
              }
              group.recipes[group.recipeCount++]=registered.get();
              return true;
            };
            if(enroll(*original) && (effective==original || enroll(*effective))) {
              ++registered->ordinary;
              continue;
            }
          }
        }
        registered->exceptions[registered->exceptionCount++]=ordinal;
      }
      stage.recipesBuilt+=registered->ordinary!=0;
      stage.ordinary[family]+=registered->ordinary;
      stage.exceptions[family]+=registered->exceptionCount;
    }
    draft.registeredAnisotropy=anisotropy;
    draft.registeredBulk=bulk;
    stage.result="staged";
    if(auto *diagnostic=activeNativeSceneTraversalDiagnostic)
      diagnostic->registeredCensusRecipes+=stage.recipesBuilt;
    return;
  } catch(const OptionalLimit &) {
  } catch(const ReservationRefused &) {
    stage.result="logical_budget";
  } catch(const std::bad_alloc &) {
    stage.result="allocation";
  }
  // Unsubscribe while the draft recipes still exist, then release their
  // storage and its reservation. Existing checked data remains usable.
  draft.registeredMaterials.clear();
  for(auto &recipe:draft.recipes)recipe.registeredCensus.reset();
  for(auto &source:draft.sources)source.authoredAssignments.reset();
  draft.registeredCensusCharge.reset();
  stage.ordinary={};
  stage.exceptions={};
}

const NativeRetainedScene::Impl::Source *NativeRetainedScene::Impl::RegisteredCensus(
    const BindingPassContext &pass,uint32_t slot,NativeMaterialCaptureSelections &selection) {
  const auto &state=*pass.state;
  if(slot>=state.slots || !pass.sequence || pass.inbox->Sequence()!=pass.sequence ||
      !pass.decl || NativeDeclEpoch121::Ready()!=pass.decl ||
      pass.membership->Journal()->cells_[slot].touchedIndex!=UINT32_MAX)return nullptr;
  const auto &row=state.rows[slot];
  if(!row.live || !row.included || row.pose || row.sky || row.local122 || !row.definition ||
      row.recipe>=state.factory->recipes.size())return nullptr;
  const auto &recipe=state.factory->recipes[row.recipe];
  const auto *record=recipe.registeredCensus.get();
  if(!record || !record->ordinary || !record->valid.load(std::memory_order_acquire))return nullptr;
  const auto *def=pass.world->ReadCleanEntityDef(int(slot));
  if(def!=row.definition || !(pass.membership->Identity(slot)==row.handle) ||
      !BindingOwnerSupported(*def))return nullptr;
  const auto &input=def->ReadCleanParms();
  if(input.hModel!=recipe.model || input.customSkin!=record->skin ||
      !(recipe.model->CleanRegisteredAssignmentKey()==recipe.key) ||
      !StaticDiagnosticRegisteredOwner(*def,true))return nullptr;
  for(uint32_t i=0;i<record->exceptionCount;++i) {
    const uint32_t ordinal=record->exceptions[i];
    const auto &binding=recipe.bindings[ordinal];
    const auto *effective=NativeEffectiveMaterial(input,NativeSurface(recipe.model,int(ordinal)).Shader());
    if(effective!=binding.material || !effective || effective->CleanLifetimeIdentity()!=binding.materialIdentity ||
        effective->CleanMutationVersion()!=binding.materialVersion ||
        (StaticDiagnosticCensusSurface(*def,int(ordinal),true,selection,nullptr)!=nullptr)!=
            recipe.product->surfaceMaterials[ordinal].diagnosticOmitted)return nullptr;
  }
  return &recipe;
}

void NativeRetainedScene::Impl::CompleteFactoryBindingRanges(Factory &draft,NativeWorldMembership &membership) {
  using Kind=Factory::SelectorKey::Kind;
  using SelectorImages=Factory::SelectorImages;
  const auto inbox=membership.WriterInbox121();
  const auto bulk=NativeDeclEpoch121::bulk.load(std::memory_order_acquire);
  if(!inbox || !bulk || inbox->Sequence()!=attemptSequence121 ||
      NativeDeclEpoch121::Ready()!=attemptDecl121)return;
  const auto &links=*draft.selectorImages;
  const auto &provider=*membership.Sources();
  const int anisotropy=cvarSystem->GetCVarInteger("r_maxAnisotropicFiltering");
  const auto findLink=[](const auto *begin,uint32_t count,const Factory::SelectorKey &key) {
    if(!count)return decltype(begin)(nullptr);
    const auto *end=begin+count;
    const auto *found=std::lower_bound(begin,end,key,[](const auto &entry,const auto &value){return entry.key<value;});
    return found!=end && found->key==key?found:nullptr;
  };
  for(uint32_t index=0;index<draft.recipes.size();++index) {
    auto &recipe=draft.recipes[index];
    if(recipe.ownerSlot>=slots || !recipe.model || typeid(*recipe.model)!=typeid(idRenderModelStatic) ||
        recipe.dynamic || recipe.sky || !recipe.product || recipe.bindings.empty() ||
        recipe.product->surfaceMaterials.size()!=recipe.bindings.size() || !BindingAssignmentOwned(*recipe.model))continue;
    const auto &row=staged[recipe.ownerSlot];
    if(!row.live || !row.included || row.pose || row.sky || row.local122 || row.recipe!=index ||
        row.source>=draft.sources.size() || !row.definition || !(row.handle==membership.Identity(recipe.ownerSlot)) ||
        !BindingOwnerSupported(*row.definition) ||
        recipe.bindings.size()!=size_t(NativeSurfaceCount(recipe.model)))continue;
    const auto &source=draft.sources[row.source];
    if(source.model!=recipe.model || !(source.key==recipe.key))continue;
    const auto sourceSlot=provider.WriterSourceSlot121(source.model);
    if(sourceSlot>=inbox->sources_.count)continue;
    const auto &cell=inbox->sources_.cells[sourceSlot];
    const NativeWriterInbox121::Event revision{NativeWriterInboxDomain121::Source,sourceSlot,
        cell.incarnation.load(std::memory_order_acquire),cell.version.load(std::memory_order_acquire)};
    if(revision.incarnation!=source.key.asset || !inbox->Matches(revision))continue;
    const auto haveDecl=[&](Kind kind,const void *native) {
      return findLink(static_cast<const SelectorImages::Declaration*>(links.declarations.get()),
          links.declarationCount,{row.source,kind,native})!=nullptr;
    };
    const auto readImage=[&](const idImage *image,NativeImageSelectorFacts &facts) {
      const auto *link=findLink(static_cast<const SelectorImages::Entry*>(links.links.get()),
          links.count,{row.source,Kind::Image,image});
      return link && provider.ReadImageSelector(link->dependency,anisotropy,facts);
    };
    const auto *skin=row.Parms().customSkin;
    if(skin && !haveDecl(Kind::Skin,skin))continue;
    uint64_t bytes=sizeof(NativeRetainedSelectionOwner)+768;
    if(!Add(bytes,recipe.bindings.size(),1+768))continue;
    const auto chargeMaterial=[&](const idMaterial *material) {
      if(!material || !haveDecl(Kind::Material,material))return false;
      const auto authored=material->ReadCleanOpaqueMaterial();
      if(!authored || !Add(bytes,authored->stageCount+3,256) ||
          !Add(bytes,std::strlen(authored->name)+1+768))return false;
      const auto chargeImage=[&](const idImage *image) {
        NativeImageSelectorFacts facts;
        return !image || (readImage(image,facts) && Add(bytes,std::strlen(facts.name)+1+256));
      };
      for(uint32_t stage=0;stage<authored->stageCount;++stage)
        if(!chargeImage(authored->stages[stage].texture.image))return false;
      for(const auto *image:authored->fastImages)if(!chargeImage(image))return false;
      return true;
    };
    bool complete=true;
    for(uint32_t ordinal=0;ordinal<recipe.bindings.size() && complete;++ordinal) {
      const auto *original=NativeSurface(recipe.model,int(ordinal)).Shader();
      const auto &binding=recipe.bindings[ordinal];
      const auto &surface=recipe.product->surfaceMaterials[ordinal];
      complete=chargeMaterial(original) &&
          (original==binding.material || chargeMaterial(binding.material));
      if(!complete || surface.diagnosticOmitted)continue;
      if(binding.sky || binding.dynamic || !surface.image ||
          (binding.ordinary!=UINT32_MAX && binding.ordinary>=recipe.product->opaqueSurfaces.size())) {
        complete=false;
        break;
      }
      const auto *opaque=binding.ordinary!=UINT32_MAX?&recipe.product->opaqueSurfaces[binding.ordinary]:nullptr;
      const native_frontend::ImageRevision sampled[]={surface.imageRevision,
          opaque?opaque->normalRevision:native_frontend::ImageRevision{},
          opaque?opaque->specularRevision:native_frontend::ImageRevision{}};
      for(unsigned role=0;role<binding.images.size();++role) {
        const auto *image=binding.images[role];
        if(role>=std::size(sampled)) {if(image)complete=false;continue;}
        if(!image) {if(sampled[role].Valid())complete=false;continue;}
        NativeImageSelectorFacts facts;
        if(!readImage(image,facts) || !facts.pixelsReady || !(sampled[role]==facts.pixels))complete=false;
      }
    }
    if(!complete || !inbox->Matches(revision))continue;
    recipe.selectorSkin=skin;
    recipe.selectorSource=revision;
    recipe.selectorFootprint=bytes;
    if(auto *trace=activeNativeSceneTraversalDiagnostic)++trace->bindingRangesBuilt;
  }
  draft.selectorBulk=bulk;
}

bool NativeRetainedScene::Impl::BindingRangesEnabled(idRenderWorldLocal &world,NativeWorldMembership &membership,
    const NativeFrontendConfig &config) const {
  return r_cleanUseFactoryBindingRanges.GetBool() && NativeFactoryImageSelectorsEnabled() &&
      current && factory && factory->selectorBulk &&
      factory->selectorBulk==NativeDeclEpoch121::bulk.load(std::memory_order_acquire) &&
      enabled121 && !fast121 && config.corePreview && membership.FilteredStaticDiagnostic() &&
      NativeFrontendHasSerialOwner() && !NativeFrontendHasBorrowedViewOwner96() &&
      membership.Journal()->SparseDirectoryAvailable(world) &&
      ModelManagerMembershipSnapshot(renderModelManager).valid && globalImages &&
      globalImages->CleanImageDirectoryOwned121() &&
      NativeRetainedDependencies::PolicyMatches121(*factory->dependencies,world,membership,config);
}

const NativeRetainedScene::Impl::Source *NativeRetainedScene::Impl::BindingRange(const BindingPassContext &pass,uint32_t slot) {
  const auto &state=*pass.state;
  if(slot>=state.slots)return nullptr;
  const auto &row=state.rows[slot];
  if(!row.live || !row.included || row.pose || row.sky || row.local122 || !row.definition ||
      row.recipe>=state.factory->recipes.size())return nullptr;
  const auto &recipe=state.factory->recipes[row.recipe];
  if(!recipe.selectorFootprint || !pass.sequence || pass.inbox->Sequence()!=pass.sequence ||
      !pass.decl || NativeDeclEpoch121::Ready()!=pass.decl || !pass.inbox->Matches(recipe.selectorSource) ||
      pass.membership->Journal()->cells_[slot].touchedIndex!=UINT32_MAX)return nullptr;
  const auto *definition=pass.world->ReadCleanEntityDef(int(slot));
  if(definition!=row.definition || !(pass.membership->Identity(slot)==row.handle) ||
      !BindingOwnerSupported(*definition))return nullptr;
  const auto &input=definition->ReadCleanParms();
  if(input.hModel!=recipe.model || input.customSkin!=recipe.selectorSkin ||
      !BindingAssignmentOwned(*recipe.model) || !(recipe.model->CompletedCleanSourceKey()==recipe.key))return nullptr;
  return &recipe;
}
