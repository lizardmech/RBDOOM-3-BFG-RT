// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Private Windows startup experiment. The caller supplies a SHA-256 key for
// its verified executable, shader/asset pins and effective startup profile.
#include "framework/InventoryPaths.h"
#include <array>
#include <chrono>
#include <cstring>
#include <string_view>
#include <vector>

namespace vk_startup_cache {

inline idCVar r_vkPipelineCache127("r_vkPipelineCache127", "0",
    CVAR_RENDERER | CVAR_BOOL | CVAR_INIT, "Use the private Vulkan startup cache experiment");
inline idCVar r_vkPipelineCacheKey127("r_vkPipelineCacheKey127", "",
    CVAR_RENDERER | CVAR_INIT, "Verified executable/shader/profile key for the private startup cache");

constexpr size_t MaxPayload = 64u * 1024u * 1024u;
constexpr std::array<char, 8> Magic{'D','3','V','K','C','0','0','1'};
constexpr uint32_t Format = 1;
struct BlobHeader {
    std::array<char, 8> magic;
    uint32_t version;
    uint32_t driver;
    uint32_t length;
    uint32_t crc;
    std::array<char, 64> key;
};
static_assert(sizeof(BlobHeader) == 88);
static_assert(sizeof(VkPipelineCacheHeaderVersionOne) == 32);

inline bool VulkanHeaderMatches(const void *bytes, size_t length, const VkPhysicalDeviceProperties &device) {
    if (length < sizeof(VkPipelineCacheHeaderVersionOne) || length > MaxPayload)
        return false;
    VkPipelineCacheHeaderVersionOne header;
    std::memcpy(&header, bytes, sizeof(header));
    return header.headerSize == sizeof(header) &&
        header.headerVersion == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
        header.vendorID == device.vendorID && header.deviceID == device.deviceID &&
        std::memcmp(header.pipelineCacheUUID, device.pipelineCacheUUID, VK_UUID_SIZE) == 0;
}

class FileHandle {
public:
    explicit FileHandle(HANDLE handle) : handle(handle) {}
    ~FileHandle() { Close(); }
    FileHandle(const FileHandle &) = delete;
    FileHandle &operator=(const FileHandle &) = delete;
    HANDLE Get() const { return handle; }
    bool Close() {
        if (handle == INVALID_HANDLE_VALUE)
            return false;
        const bool ok = CloseHandle(handle) != FALSE;
        handle = INVALID_HANDLE_VALUE;
        return ok;
    }

private:
    HANDLE handle;
};

inline bool ReadExact(HANDLE file, void *data, DWORD count) {
    DWORD read = 0;
    return ReadFile(file, data, count, &read, nullptr) && read == count;
}
inline bool WriteExact(HANDLE file, const void *data, DWORD count) {
    DWORD written = 0;
    return WriteFile(file, data, count, &written, nullptr) && written == count;
}

class Persistence {
public:
    void Seed(nvrhi::IDevice *nvrhiDevice, vk::Device device, vk::PhysicalDevice physical) noexcept {
        if (!r_vkPipelineCache127.GetBool())
            return;
        const auto start = std::chrono::steady_clock::now();
        const char *outcome = "unavailable";
        size_t merged = 0;
        try {
            outcome = Open(nvrhiDevice, physical);
            if (pathReady)
                outcome = Merge(device, merged);
        } catch (...) {
            outcome = "host_failure";
        }
        common->Printf("Vulkan startup cache seed: status=%s bytes=%llu cpu_us=%lld\n", outcome,
            static_cast<unsigned long long>(merged), Elapsed(start));
    }

    void Export(nvrhi::IDevice *nvrhiDevice, vk::Device device) noexcept {
        if (!pathReady)
            return;
        // A DeviceManager can be shut down more than once.
        pathReady = false;
        const auto start = std::chrono::steady_clock::now();
        const char *outcome = "unavailable";
        size_t saved = 0;
        try {
            if (Cache(nvrhiDevice) == cache && StillPrivate())
                outcome = Save(device, saved);
        } catch (...) {
            outcome = "host_failure";
        }
        common->Printf("Vulkan startup cache export: status=%s bytes=%llu cpu_us=%lld\n", outcome,
            static_cast<unsigned long long>(saved), Elapsed(start));
    }

private:
    std::string path;
    std::array<char, 64> key{};
    VkPhysicalDeviceProperties properties{};
    VkPipelineCache cache = VK_NULL_HANDLE;
    bool pathReady = false;

    static long long Elapsed(std::chrono::steady_clock::time_point start) {
        return std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count();
    }

    static VkPipelineCache Cache(nvrhi::IDevice *device) {
        if (!device)
            return VK_NULL_HANDLE;
        return static_cast<VkPipelineCache>(
            device->getNativeObject(nvrhi::ObjectTypes::VK_PipelineCacheDoom127).pointer);
    }

    bool StillPrivate() const {
        return inventory_paths::Enabled() &&
            path == inventory_paths::state.work + "/vk-startup-cache.bin" &&
            inventory_paths::Write(path.c_str());
    }

    const char *Open(nvrhi::IDevice *device, vk::PhysicalDevice physical) {
        pathReady = false;
        cache = Cache(device);
        if (!cache)
            return "cache_unavailable";
        const std::string_view launchKey(r_vkPipelineCacheKey127.GetString());
        if (launchKey.size() != key.size() ||
            launchKey.find_first_not_of("0123456789abcdef") != std::string_view::npos)
            return "missing_compatibility_key";
        if (!inventory_paths::Enabled())
            return "private_root_required";
        path = inventory_paths::state.work + "/vk-startup-cache.bin";
        if (!StillPrivate())
            return "private_path_refused";
        std::memcpy(key.data(), launchKey.data(), key.size());
        properties = static_cast<VkPhysicalDeviceProperties>(physical.getProperties());
        pathReady = true;
        return "ready";
    }

    const char *Merge(vk::Device device, size_t &merged) const {
        const std::filesystem::path filePath(path);
        FileHandle file(CreateFileW(filePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
        if (file.Get() == INVALID_HANDLE_VALUE)
            return GetLastError() == ERROR_FILE_NOT_FOUND ? "missing" : "read_unavailable";
        BY_HANDLE_FILE_INFORMATION info{};
        LARGE_INTEGER total{};
        if (!GetFileInformationByHandle(file.Get(), &info) ||
            info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT) ||
            info.nNumberOfLinks != 1 || !GetFileSizeEx(file.Get(), &total) ||
            total.QuadPart < static_cast<LONGLONG>(sizeof(BlobHeader)) ||
            total.QuadPart > static_cast<LONGLONG>(sizeof(BlobHeader) + MaxPayload))
            return "invalid_extent";

        BlobHeader header{};
        if (!ReadExact(file.Get(), &header, sizeof(header)) || header.magic != Magic ||
            header.version != Format ||
            total.QuadPart != static_cast<LONGLONG>(sizeof(header)) + header.length ||
            header.length < sizeof(VkPipelineCacheHeaderVersionOne))
            return "malformed_envelope";
        if (header.driver != properties.driverVersion || header.key != key)
            return "incompatible_envelope";
        std::vector<uint8_t> payload(header.length);
        if (!ReadExact(file.Get(), payload.data(), header.length) ||
            CRC32_BlockChecksum(payload.data(), static_cast<int>(payload.size())) != header.crc)
            return "malformed_payload";
        if (!VulkanHeaderMatches(payload.data(), payload.size(), properties))
            return "incompatible_vulkan_header";

        const VkPipelineCacheCreateInfo create{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO, nullptr, 0,
            payload.size(), payload.data()};
        auto &vk = VULKAN_HPP_DEFAULT_DISPATCHER;
        VkPipelineCache seed = VK_NULL_HANDLE;
        if (vk.vkCreatePipelineCache(device, &create, nullptr, &seed) != VK_SUCCESS)
            return "seed_rejected";
        const auto result = vk.vkMergePipelineCaches(device, cache, 1, &seed);
        vk.vkDestroyPipelineCache(device, seed, nullptr);
        if (result != VK_SUCCESS)
            return "merge_rejected";
        merged = payload.size();
        return "merged";
    }

    const char *Save(vk::Device device, size_t &saved) const {
        auto &vk = VULKAN_HPP_DEFAULT_DISPATCHER;
        size_t count = 0;
        if (vk.vkGetPipelineCacheData(device, cache, &count, nullptr) != VK_SUCCESS ||
            count < sizeof(VkPipelineCacheHeaderVersionOne) || count > MaxPayload)
            return "invalid_export_size";
        std::vector<uint8_t> payload(count);
        if (vk.vkGetPipelineCacheData(device, cache, &count, payload.data()) != VK_SUCCESS ||
            count > payload.size() || !VulkanHeaderMatches(payload.data(), count, properties))
            return "invalid_export_data";
        const BlobHeader header{Magic, Format, properties.driverVersion, static_cast<uint32_t>(count),
            CRC32_BlockChecksum(payload.data(), static_cast<int>(count)), key};
        const std::string temporary = path + ".tmp-" + std::to_string(GetCurrentProcessId());
        if (!inventory_paths::Write(temporary.c_str()))
            return "private_path_refused";
        const std::filesystem::path tempPath(temporary), finalPath(path);
        FileHandle file(CreateFileW(tempPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (file.Get() == INVALID_HANDLE_VALUE)
            return "temporary_unavailable";
        const bool written = WriteExact(file.Get(), &header, sizeof(header)) &&
            WriteExact(file.Get(), payload.data(), static_cast<DWORD>(count)) &&
            FlushFileBuffers(file.Get());
        const bool closed = file.Close();
        if (!written || !closed || !StillPrivate() ||
            !MoveFileExW(tempPath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(tempPath.c_str());
            return "atomic_write_failed";
        }
        saved = count;
        return "saved";
    }
};

} // namespace vk_startup_cache

