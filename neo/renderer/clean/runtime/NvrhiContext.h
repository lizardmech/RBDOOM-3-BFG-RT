// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <nvrhi/vulkan.h>
#include <nvrhi/validation.h>
#include <vulkan/vulkan.hpp>
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

static void Check(bool value,const char* message) { if(!value)throw std::runtime_error(message); }
static void VkCheck(VkResult value) { if(value!=VK_SUCCESS)throw std::runtime_error("Vulkan result "+std::to_string(value)); }

struct OfflineContext : nvrhi::IMessageCallback {
    bool borrowed=false;
    VkInstance instance=VK_NULL_HANDLE;
    VkPhysicalDevice physical=VK_NULL_HANDLE;
    VkDevice native=VK_NULL_HANDLE;
    VkQueue queue=VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger=VK_NULL_HANDLE;
    VkPhysicalDeviceProperties properties{};
    VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    uint32_t family=UINT32_MAX,errors=0,warnings=0;
    nvrhi::vulkan::DeviceHandle backend;
    nvrhi::DeviceHandle device;
    void message(nvrhi::MessageSeverity severity,const char* text) override {
        if(severity==nvrhi::MessageSeverity::Error || severity==nvrhi::MessageSeverity::Fatal)++errors;
        if(severity==nvrhi::MessageSeverity::Warning)++warnings;
        std::cerr<<"NVRHI: "<<text<<'\n';
    }
    static VKAPI_ATTR VkBool32 VKAPI_CALL Debug(VkDebugUtilsMessageSeverityFlagBitsEXT severity,VkDebugUtilsMessageTypeFlagsEXT,const VkDebugUtilsMessengerCallbackDataEXT* data,void* user) {
        auto& self=*static_cast<OfflineContext*>(user);
        if(severity&VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)++self.errors;
        if(severity&VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)++self.warnings;
        std::cerr<<"Vulkan: "<<data->pMessage<<'\n';return VK_FALSE;
    }
    void Initialize(uint32_t timerCapacity=256,bool traceStartup=false) {
        const auto phase=[&](const char *name) {
            if(traceStartup)std::cerr<<"Windowless Vulkan control: "<<name<<std::endl;
        };
        phase("start");
        uint32_t count=0;VkCheck(vkEnumerateInstanceLayerProperties(&count,nullptr));std::vector<VkLayerProperties> layers(count);VkCheck(vkEnumerateInstanceLayerProperties(&count,layers.data()));
        const char* layer="VK_LAYER_KHRONOS_validation";
        Check(std::any_of(layers.begin(),layers.end(),[&](const auto& x){return std::string(x.layerName)==layer;}),"Khronos validation unavailable");
        VkApplicationInfo app{};app.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO;app.pApplicationName="Finite clean renderer offline scene";app.apiVersion=VK_API_VERSION_1_2;
        VkDebugUtilsMessengerCreateInfoEXT debug{};debug.sType=VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;debug.messageSeverity=VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;debug.messageType=VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;debug.pfnUserCallback=Debug;debug.pUserData=this;
        VkValidationFeatureEnableEXT sync=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
        VkValidationFeaturesEXT validation{};validation.sType=VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT;validation.pNext=&debug;validation.enabledValidationFeatureCount=1;validation.pEnabledValidationFeatures=&sync;
        const char* instanceExtensions[]={VK_EXT_DEBUG_UTILS_EXTENSION_NAME,VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME};
        VkInstanceCreateInfo create{};create.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;create.pApplicationInfo=&app;create.pNext=&validation;create.enabledLayerCount=1;create.ppEnabledLayerNames=&layer;create.enabledExtensionCount=2;create.ppEnabledExtensionNames=instanceExtensions;VkCheck(vkCreateInstance(&create,nullptr,&instance));
        phase("instance created");
        auto createDebug=reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance,"vkCreateDebugUtilsMessengerEXT"));Check(createDebug!=nullptr,"Debug messenger entry missing");VkCheck(createDebug(instance,&debug,nullptr,&messenger));
        phase("messenger created");
        VkCheck(vkEnumeratePhysicalDevices(instance,&count,nullptr));std::vector<VkPhysicalDevice> devices(count);VkCheck(vkEnumeratePhysicalDevices(instance,&count,devices.data()));
        for(auto candidate:devices){VkPhysicalDeviceProperties p{};vkGetPhysicalDeviceProperties(candidate,&p);if(p.vendorID==0x10de && std::string(p.deviceName).find("4090")!=std::string::npos){physical=candidate;properties=p;break;}}
        Check(physical!=VK_NULL_HANDLE,"Recorded RTX4090 device unavailable");
        VkPhysicalDeviceProperties2 props{};props.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;props.pNext=&driver;vkGetPhysicalDeviceProperties2(physical,&props);
        Check(properties.limits.maxPushConstantsSize>=224 && properties.limits.maxBoundDescriptorSets>=5,"Retained control/set limits unsupported");
        VkPhysicalDeviceRayQueryFeaturesKHR rq{};rq.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
        VkPhysicalDeviceRayTracingPipelineFeaturesKHR rt{};rt.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;rt.pNext=&rq;
        VkPhysicalDeviceAccelerationStructureFeaturesKHR as{};as.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;as.pNext=&rt;
        VkPhysicalDeviceVulkan12Features f12{};f12.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;f12.pNext=&as;
        VkPhysicalDeviceFeatures2 supported{};supported.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;supported.pNext=&f12;vkGetPhysicalDeviceFeatures2(physical,&supported);
        Check(as.accelerationStructure && rt.rayTracingPipeline && rq.rayQuery && f12.scalarBlockLayout && f12.bufferDeviceAddress && f12.timelineSemaphore && f12.runtimeDescriptorArray && f12.descriptorBindingPartiallyBound && f12.shaderSampledImageArrayNonUniformIndexing && f12.shaderFloat16 && supported.features.shaderInt16 && supported.features.shaderStorageImageReadWithoutFormat && supported.features.shaderStorageImageWriteWithoutFormat,"Required retained RT/scalar/bindless/16-bit/image features unsupported");
        vkGetPhysicalDeviceQueueFamilyProperties(physical,&count,nullptr);std::vector<VkQueueFamilyProperties> families(count);vkGetPhysicalDeviceQueueFamilyProperties(physical,&count,families.data());
        for(uint32_t i=0;i<count;++i)if((families[i].queueFlags&(VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT))==(VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT)){family=i;break;}
        Check(family!=UINT32_MAX,"Graphics/compute queue missing");
        VkPhysicalDeviceVulkan12Features enable{};enable.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;enable.scalarBlockLayout=enable.bufferDeviceAddress=enable.timelineSemaphore=enable.runtimeDescriptorArray=enable.descriptorBindingPartiallyBound=enable.shaderSampledImageArrayNonUniformIndexing=enable.shaderFloat16=VK_TRUE;
        VkPhysicalDeviceAccelerationStructureFeaturesKHR enableAs{};enableAs.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;enableAs.accelerationStructure=VK_TRUE;enable.pNext=&enableAs;
        VkPhysicalDeviceRayTracingPipelineFeaturesKHR enableRt{};enableRt.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;enableRt.rayTracingPipeline=VK_TRUE;enableAs.pNext=&enableRt;
        VkPhysicalDeviceRayQueryFeaturesKHR enableRq{};enableRq.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;enableRq.rayQuery=VK_TRUE;enableRt.pNext=&enableRq;
        VkPhysicalDeviceFeatures core{};core.samplerAnisotropy=supported.features.samplerAnisotropy;core.textureCompressionBC=supported.features.textureCompressionBC;core.shaderInt64=supported.features.shaderInt64;core.shaderInt16=VK_TRUE;core.shaderStorageImageReadWithoutFormat=core.shaderStorageImageWriteWithoutFormat=VK_TRUE;core.shaderStorageImageExtendedFormats=supported.features.shaderStorageImageExtendedFormats;
        const char* extensions[]={VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,VK_KHR_RAY_QUERY_EXTENSION_NAME,VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME,VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME};
        float priority=1;VkDeviceQueueCreateInfo qc{};qc.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;qc.queueFamilyIndex=family;qc.queueCount=1;qc.pQueuePriorities=&priority;
        phase("before device creation");
        VkDeviceCreateInfo dc{};dc.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;dc.pNext=&enable;dc.pEnabledFeatures=&core;dc.queueCreateInfoCount=1;dc.pQueueCreateInfos=&qc;dc.enabledExtensionCount=6;dc.ppEnabledExtensionNames=extensions;VkCheck(vkCreateDevice(physical,&dc,nullptr,&native));vkGetDeviceQueue(native,family,0,&queue);
#if VULKAN_HPP_DISPATCH_LOADER_DYNAMIC
        phase("before Vulkan-Hpp dispatch initialization");
        VULKAN_HPP_DEFAULT_DISPATCHER.init(instance,vkGetInstanceProcAddr,native);
        phase("Vulkan-Hpp dispatch initialized");
#endif
        nvrhi::vulkan::DeviceDesc desc{};desc.errorCB=this;desc.instance=instance;desc.physicalDevice=physical;desc.device=native;desc.graphicsQueue=queue;desc.graphicsQueueIndex=static_cast<int>(family);desc.bufferDeviceAddressSupported=true;desc.maxTimerQueries=timerCapacity;desc.deviceExtensions=extensions;desc.numDeviceExtensions=6;desc.instanceExtensions=instanceExtensions;desc.numInstanceExtensions=2;
        phase("before NVRHI device creation");
        backend=nvrhi::vulkan::createDevice(desc);Check(backend!=nullptr,"Pinned NVRHI device creation failed");device=nvrhi::validation::createValidationLayer(backend);
    }
    void Borrow(nvrhi::IDevice* existing) {
        Check(existing && existing->getGraphicsAPI()==nvrhi::GraphicsAPI::VULKAN,"Clean connected renderer requires an existing Vulkan device");
        borrowed=true;device=existing;native=existing->getNativeObject(nvrhi::ObjectTypes::VK_Device);
        physical=existing->getNativeObject(nvrhi::ObjectTypes::VK_PhysicalDevice);
        backend=static_cast<nvrhi::vulkan::IDevice*>(existing->getNativeObject(nvrhi::ObjectTypes::Nvrhi_VK_Device).pointer);
        Check(native && physical && backend,"Existing Vulkan/NVRHI handles unavailable");
        vkGetPhysicalDeviceProperties(physical,&properties);
        Check(properties.limits.maxPushConstantsSize>=224 && properties.limits.maxBoundDescriptorSets>=5,"Retained control/set limits unsupported");
    }
    void Drain(nvrhi::IEventQuery* query) {
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        while(!device->pollEventQuery(query)){Check(std::chrono::steady_clock::now()<deadline,"Offline completion deadline exceeded");std::this_thread::yield();}
        device->runGarbageCollection();
    }
    void Shutdown() {
        if(borrowed){device=nullptr;backend=nullptr;native=VK_NULL_HANDLE;physical=VK_NULL_HANDLE;return;}
        if(device){Check(device->waitForIdle(),"Offline teardown wait failed");device=nullptr;backend=nullptr;}
        if(native){vkDestroyDevice(native,nullptr);native=VK_NULL_HANDLE;}
        if(messenger){auto destroy=reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance,"vkDestroyDebugUtilsMessengerEXT"));destroy(instance,messenger,nullptr);messenger=VK_NULL_HANDLE;}
        if(instance){vkDestroyInstance(instance,nullptr);instance=VK_NULL_HANDLE;}
    }
    ~OfflineContext(){Shutdown();}
};
