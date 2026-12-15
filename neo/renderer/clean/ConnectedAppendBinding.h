// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <nvrhi/nvrhi.h>
#include <algorithm>
#include <stdexcept>
#include <vector>
namespace renderer_clean::connected {
using AppendBindingSnapshot=std::vector<nvrhi::BindingSetHandle>;
inline AppendBindingSnapshot OwnAppendBindings(const nvrhi::BindingSetVector &source) {
  AppendBindingSnapshot result;result.reserve(source.size());
  for(auto *binding:source)result.emplace_back(binding);
  return result;
}
// A raw view is only for immediate command encoding while the snapshot lives.
inline nvrhi::BindingSetVector AppendBindingView(const AppendBindingSnapshot &snapshot) {
  nvrhi::BindingSetVector result;for(const auto &binding:snapshot)result.push_back(binding);
  return result;
}
// An append borrows descriptor values from the base scene, but must own sets
// made with the exact current HOT48 pipeline layouts. Equal empty layouts can
// be different NVRHI objects. A changed interface is still an explicit error.
inline nvrhi::BindingSetHandle AppendBindingForLayout(nvrhi::IDevice *device,
    nvrhi::IBindingSet *source,nvrhi::IBindingLayout *layout) {
  if(source->getLayout()==layout)return source;
  const auto *a=source->getLayout()->getDesc(),*b=layout->getDesc();
  const auto *values=source->getDesc();
  if(!values || !a || !b || a->visibility!=b->visibility || a->registerSpace!=b->registerSpace ||
     a->registerSpaceIsDescriptorSet!=b->registerSpaceIsDescriptorSet || a->bindings.size()!=b->bindings.size() ||
     !std::equal(a->bindings.begin(),a->bindings.end(),b->bindings.begin()) ||
     a->bindingOffsets.shaderResource!=b->bindingOffsets.shaderResource || a->bindingOffsets.sampler!=b->bindingOffsets.sampler ||
     a->bindingOffsets.constantBuffer!=b->bindingOffsets.constantBuffer || a->bindingOffsets.unorderedAccess!=b->bindingOffsets.unorderedAccess)
    throw std::runtime_error("Retained HOT48 append descriptor interface changed");
  auto result=device->createBindingSet(*values,layout);
  if(!result || result->getLayout()!=layout)throw std::runtime_error("Current HOT48 append descriptor allocation failed");
  return result;
}
}
