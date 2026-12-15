// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "GpuContract.h"
#include <cstring>

namespace renderer_clean {

// The sealed row addresses for the shared decal buffer in each lighting bank.
struct CompiledDecalRowPlan {
    struct Range {
        size_t first = 0;
        size_t count = 0;

        size_t End() const { return first + count; }

        template<class Write>
        void WriteChanges(const std::vector<gpu::Uint4>* before,
            const std::vector<gpu::Uint4>* after, const Write& write) const {
            if (!after) {
                const gpu::Uint4 inactive{};
                write(first, &inactive, 1);
                return;
            }

            const auto same = [&](size_t row) {
                return before && row < before->size() &&
                    std::memcmp(&(*before)[row], &(*after)[row], sizeof(gpu::Uint4)) == 0;
            };
            for (size_t begin = 0; begin < after->size();) {
                if (same(begin)) {
                    ++begin;
                    continue;
                }
                size_t end = begin + 1;
                while (end < after->size() && !same(end)) ++end;
                write(first + begin, after->data() + begin, end - begin);
                begin = end;
            }
        }
    };

    Range permanent, pictures, projected, screenLights, spectrumSpill, effectCards;

    CompiledDecalRowPlan() = default;
    explicit CompiledDecalRowPlan(size_t sealedRows)
        : permanent{0, sealedRows ? sealedRows : 1},
          pictures{permanent.End(), gpu::WorldScreenRowCount},
          projected{pictures.End(), gpu::CompiledProjectedDecalRows},
          screenLights{projected.End(), gpu::WorldScreenLightRows},
          spectrumSpill{screenLights.End(), gpu::SpectrumSpillRows},
          effectCards{spectrumSpill.End(), gpu::EffectCardTableRows} {}

    size_t ByteSize() const { return effectCards.End() * sizeof(gpu::Uint4); }

    void SealPrefix(std::vector<gpu::Uint4>& rows) const {
        rows.resize(projected.first);
        rows.front().w = uint32_t(pictures.first);
        rows.front().x = uint32_t(projected.first);
        // .y and .z already describe the permanent rigid receiver directory.
    }

    template<class Write>
    void WriteInitialRows(const std::vector<gpu::Uint4>& prefix, const Write& write) const {
        write(0, prefix.data(), projected.first);
        const gpu::Uint4 inactive{};
        write(projected.first, &inactive, 1);
        write(screenLights.first, &inactive, 1);
        write(spectrumSpill.first, &inactive, 1);
        write(effectCards.first, &inactive, 1);
    }

    bool ValidEffectCards(const std::vector<gpu::Uint4>& rows) const {
        if (rows.empty() || rows.size()>effectCards.count) return false;
        const auto &header = rows.front();
        return header.x>0 && header.x<=gpu::EffectCardCapacity &&
            header.y==1+header.x*gpu::EffectCardRows && header.y<rows.size() &&
            (rows.size()-header.y)%gpu::EffectCardStageRows==0 &&
            (rows.size()-header.y)/gpu::EffectCardStageRows<=gpu::EffectCardStageCapacity;
    }

    bool ValidScreenLights(const std::vector<gpu::Uint4>& rows) const {
        return !rows.empty() && rows.size() <= screenLights.count &&
            rows.front().x <= gpu::WorldScreenLightCapacity &&
            rows.size() == 1 + size_t(rows.front().x) * gpu::WorldScreenRowsPerTile;
    }
};

} // namespace renderer_clean
