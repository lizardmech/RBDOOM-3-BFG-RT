/*
* Copyright (c) 2014-2021, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/

#include "vulkan-backend.h"
#include <nvrhi/common/misc.h>

namespace nvrhi::vulkan
{

    std::shared_ptr<BufferChunk> UploadManager::CreateChunk(uint64_t size)
    {
        std::shared_ptr<BufferChunk> chunk = std::make_shared<BufferChunk>();

        if (m_IsScratchBuffer)
        {
            BufferDesc desc;
            desc.byteSize = size;
            desc.cpuAccess = CpuAccessMode::None;
            desc.debugName = "ScratchBufferChunk";
            desc.canHaveUAVs = true;

            chunk->buffer = m_Device->createBuffer(desc);
            chunk->mappedMemory = nullptr;
            chunk->bufferSize = size;
        }
        else
        {
            BufferDesc desc;
            desc.byteSize = size;
            desc.cpuAccess = CpuAccessMode::Write;
            desc.debugName = "UploadChunk";

            // The upload manager buffers are used in buildTopLevelAccelStruct to store instance data, and SBT for shader entries
            desc.isAccelStructBuildInput = m_Device->queryFeatureSupport(Feature::RayTracingAccelStruct);
            desc.isShaderBindingTable = m_Device->queryFeatureSupport(Feature::RayTracingAccelStruct);

            chunk->buffer = m_Device->createBuffer(desc);
            chunk->mappedMemory = m_Device->mapBuffer(chunk->buffer, CpuAccessMode::Write);
            chunk->bufferSize = size;
        }

        return chunk;
    }

    bool UploadManager::suballocateBuffer(uint64_t size, Buffer** pBuffer, uint64_t* pOffset, void** pCpuVA,
        uint64_t currentVersion, uint32_t alignment)
    {
        std::shared_ptr<BufferChunk> chunkToRetire;

        if (m_CurrentChunk)
        {
            uint64_t alignedOffset = align(m_CurrentChunk->writePointer, (uint64_t)alignment);
            uint64_t endOfDataInChunk = alignedOffset + size;

            if (endOfDataInChunk <= m_CurrentChunk->bufferSize)
            {
                m_CurrentChunk->writePointer = endOfDataInChunk;

                *pBuffer = checked_cast<Buffer*>(m_CurrentChunk->buffer.Get());
                *pOffset = alignedOffset;
                if (pCpuVA && m_CurrentChunk->mappedMemory)
                    *pCpuVA = (char*)m_CurrentChunk->mappedMemory + alignedOffset;

                return true;
            }

            chunkToRetire = m_CurrentChunk;
            m_CurrentChunk.reset();
        }

        CommandQueue queue = VersionGetQueue(currentVersion);
        uint64_t completedInstance = m_Device->queueGetCompletedInstance(queue);

        for (auto it = m_ChunkPool.begin(); it != m_ChunkPool.end(); ++it)
        {
            std::shared_ptr<BufferChunk> chunk = *it;

            if (VersionGetSubmitted(chunk->version)
                && VersionGetInstance(chunk->version) <= completedInstance)
            {
                chunk->version = 0;
            }

            if (chunk->version == 0 && chunk->bufferSize >= size)
            {
                m_ChunkPool.erase(it);
                m_CurrentChunk = chunk;
                break;
            }
        }

        if (chunkToRetire)
        {
            m_ChunkPool.push_back(chunkToRetire);
        }

        if (!m_CurrentChunk)
        {
            uint64_t sizeToAllocate = align(std::max(size, m_DefaultChunkSize), BufferChunk::c_sizeAlignment);

            if ((m_MemoryLimit > 0) && (m_AllocatedMemory + sizeToAllocate > m_MemoryLimit))
                return false;

            m_CurrentChunk = CreateChunk(sizeToAllocate);
        }

        m_CurrentChunk->version = currentVersion;
        m_CurrentChunk->writePointer = size;

        *pBuffer = checked_cast<Buffer*>(m_CurrentChunk->buffer.Get());
        *pOffset = 0;
        if (pCpuVA)
            *pCpuVA = m_CurrentChunk->mappedMemory;

        return true;
    }

    UploadPoolStats UploadManager::inspectChunks(CommandQueue queue, uint64_t completed, uint64_t trimBudget)
    {
        UploadPoolStats stats{};
        stats.completedSerial = completed;
        auto account = [&](const BufferChunk& chunk) {
            stats.reservedBytes += chunk.bufferSize;
            if (chunk.mappedMemory)
                stats.mappedBytes += chunk.bufferSize;

            if (chunk.version == 0)
            {
                stats.availableBytes += chunk.bufferSize;
                return true;
            }
            if (!VersionGetSubmitted(chunk.version))
            {
                stats.recordingBytes += chunk.bufferSize;
                return false;
            }
            if (VersionGetQueue(chunk.version) == queue && VersionGetInstance(chunk.version) <= completed)
            {
                stats.completedBytes += chunk.bufferSize;
                return true;
            }
            stats.inFlightBytes += chunk.bufferSize;
            return false;
        };

        if (m_CurrentChunk)
            account(*m_CurrentChunk);

        bool keptDefaultChunk = false;
        for (auto it = m_ChunkPool.begin(); it != m_ChunkPool.end();)
        {
            const auto& chunk = **it;
            const bool reusable = account(chunk);
            if (!m_IsScratchBuffer && trimBudget && reusable)
            {
                if (!keptDefaultChunk && chunk.bufferSize == m_DefaultChunkSize)
                    keptDefaultChunk = true;
                else if (chunk.bufferSize <= trimBudget)
                {
                    trimBudget -= chunk.bufferSize;
                    stats.trimmedBytes += chunk.bufferSize;
                    if (chunk.mappedMemory)
                        stats.trimmedMappedBytes += chunk.bufferSize;
                    it = m_ChunkPool.erase(it);
                    continue;
                }
            }
            ++it;
        }
        return stats;
    }

    bool CommandList::inspectPools(uint64_t uploadTrimBudget, UploadPoolStats& upload, UploadPoolStats& scratch)
    {
        const auto queueType = m_CommandListParameters.queueType;
        auto* queue = m_Device->getQueue(queueType);
        if (!queue || m_Abandoned || m_ExecutionAttempted || queue->getSubmissionFailure() != Queue::SubmissionFailure::None)
            return false;

        uint64_t completed = 0;
        try
        {
            completed = m_Device->queueGetCompletedInstance(queueType);
        }
        catch (...)
        {
            // The queue already records the failure. Leave both pools intact.
            return false;
        }
        if (queue->getSubmissionFailure() != Queue::SubmissionFailure::None)
            return false;
        if (m_CurrentCmdBuf)
            uploadTrimBudget = 0;

        upload = m_UploadManager->inspectChunks(queueType, completed, uploadTrimBudget);
        scratch = m_ScratchManager->inspectChunks(queueType, completed, 0);
        return true;
    }

    bool inspectCommandListPools(nvrhi::ICommandList* list, uint64_t uploadTrimBudget,
        UploadPoolStats& upload, UploadPoolStats& scratch)
    {
        if (!list)
            return false;
        CommandList* native = list->getNativeObject(ObjectTypes::Nvrhi_VK_UploadPoolCommandList);
        return native && native->inspectPools(uploadTrimBudget, upload, scratch);
    }

    void UploadManager::submitChunks(uint64_t currentVersion, uint64_t submittedVersion)
    {
        if (m_CurrentChunk)
        {
            m_ChunkPool.push_back(m_CurrentChunk);
            m_CurrentChunk.reset();
        }

        for (const auto& chunk : m_ChunkPool)
        {
            if (chunk->version == currentVersion)
                chunk->version = submittedVersion;
        }
    }

}