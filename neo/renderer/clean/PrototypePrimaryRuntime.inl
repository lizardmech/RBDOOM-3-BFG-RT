// Frozen original runtime evaluator and native stage capture.
// Provenance: PrototypePrimaryRuntime.json.
namespace renderer_clean::prototype_material {

constexpr std::size_t RT_PT_RUNTIME_ORDERED_STAGE_CAPACITY = 8;

enum class RtPathTraceRuntimeEvalBuildResult : std::uint8_t
{
    NoMaterial,
    NoRegisters,
    NoSelectedStage,
    Built
};

struct RtPathTraceRuntimeMaterialStagePod
{
    std::int32_t stageIndex = -1;
    std::int32_t conditionRegister = -1;
    std::int32_t colorRegisters[4] = { -1, -1, -1, -1 };
    std::int32_t alphaTestRegister = -1;
    std::int32_t texMatrixRegisters[6] = { -1, -1, -1, -1, -1, -1 };
    bool valid = false;
    bool usesPerSurfaceState = false;
    bool diffuse = false;
    bool hasAlphaTest = false;
    bool hasTexMatrix = false;
    bool dynamicImage = false;
    bool cinematic = false;
    bool guiRenderTarget = false;
    bool program = false;
    bool emissiveLike = false;
    std::uint64_t drawStateBits = 0;
    std::int32_t lighting = 0;
    std::int32_t texgen = 0;
    std::int32_t imageDynamic = 0;
    bool imagePresent = false;
};

struct RtPathTraceRuntimeStageEvalPod
{
    std::int32_t stageIndex = -1;
    bool enabled = false;
    bool emissive = false;
    bool hasAlphaTest = false;
    bool hasTexMatrix = false;
    float condition = 1.0f;
    float color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    float alphaTest = 0.0f;
    float texMatrix[6] = { 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
};

struct RtPathTraceRuntimeMaterialEvalPod
{
    RtPathTraceRuntimeEvalBuildResult result =
        RtPathTraceRuntimeEvalBuildResult::NoMaterial;
    std::uint32_t materialId = 0;
    std::int32_t selectedStageIndex = -1;
    std::int32_t selectedStagePriority = -1;
    std::int32_t enabledStages = 0;
    std::int32_t disabledStages = 0;
    std::int32_t colorStages = 0;
    std::int32_t alphaStages = 0;
    std::int32_t alphaTestStages = 0;
    std::int32_t texMatrixStages = 0;
    std::int32_t dynamicImageStages = 0;
    std::int32_t cinematicStages = 0;
    std::int32_t guiRenderTargetStages = 0;
    std::int32_t programStages = 0;
    bool selectedStageEmissive = false;
    bool hasDiffuseStageColor = false;
    bool orderedStageOverflow = false;
    bool hasSurfaceOrigin = false;
    float condition = 1.0f;
    float color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    float alphaTest = 0.0f;
    float texMatrix[6] = { 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
    float diffuseStageColor[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    float diffuseStageCondition = 1.0f;
    float surfaceOrigin[3] = {};
    RtPathTraceRuntimeStageEvalPod
        orderedStages[RT_PT_RUNTIME_ORDERED_STAGE_CAPACITY];
    std::uint32_t orderedStageCount = 0;
};

inline float RtPathTraceRuntimeEvalRegister(
    const float* registers, std::size_t registerCount,
    std::int32_t registerIndex, float fallback, bool* present = nullptr)
{
    const bool valid = registers != nullptr && registerIndex >= 0 &&
        static_cast<std::size_t>(registerIndex) < registerCount;
    if (present)
    {
        *present = valid;
    }
    return valid ? registers[registerIndex] : fallback;
}

inline float RtPathTraceRuntimeLuminance(const float color[4])
{
    const float r = color[0] > 0.0f ? color[0] : 0.0f;
    const float g = color[1] > 0.0f ? color[1] : 0.0f;
    const float b = color[2] > 0.0f ? color[2] : 0.0f;
    return r * 0.2126f + g * 0.7152f + b * 0.0722f;
}

inline RtPathTraceRuntimeMaterialEvalPod BuildPathTraceRuntimeMaterialEvalFromPod(
    bool materialPresent, std::uint32_t materialId,
    const RtPathTraceRuntimeMaterialStagePod* stages, std::size_t stageCount,
    const float* registers, std::size_t registerCount,
    bool opaqueSwinglightCompatibility,
    const float surfaceOrigin[3], bool hasSurfaceOrigin)
{
    RtPathTraceRuntimeMaterialEvalPod output;
    output.materialId = materialId;
    output.hasSurfaceOrigin = hasSurfaceOrigin;
    if (surfaceOrigin)
    {
        std::memcpy(output.surfaceOrigin, surfaceOrigin,
            sizeof(output.surfaceOrigin));
    }
    if (!materialPresent)
    {
        return output;
    }
    if (!registers)
    {
        output.result = RtPathTraceRuntimeEvalBuildResult::NoRegisters;
        return output;
    }
    bool selected = false;
    for (std::size_t index = 0; index < stageCount; ++index)
    {
        const RtPathTraceRuntimeMaterialStagePod& stage = stages[index];
        if (!stage.valid)
        {
            continue;
        }
        if (stage.diffuse && !output.hasDiffuseStageColor)
        {
            output.hasDiffuseStageColor = true;
            output.diffuseStageCondition = RtPathTraceRuntimeEvalRegister(
                registers, registerCount, stage.conditionRegister, 1.0f);
            for (int component = 0; component < 4; ++component)
            {
                output.diffuseStageColor[component] =
                    RtPathTraceRuntimeEvalRegister(registers, registerCount,
                        stage.colorRegisters[component], 1.0f);
            }
        }
        if (!stage.usesPerSurfaceState)
        {
            continue;
        }
        RtPathTraceRuntimeStageEvalPod evaluated;
        evaluated.stageIndex = stage.stageIndex;
        evaluated.condition = RtPathTraceRuntimeEvalRegister(registers,
            registerCount, stage.conditionRegister, 1.0f);
        evaluated.enabled = evaluated.condition != 0.0f;
        output.enabledStages += evaluated.enabled ? 1 : 0;
        output.disabledStages += evaluated.enabled ? 0 : 1;
        bool hasColor = false;
        for (int component = 0; component < 4; ++component)
        {
            bool present = false;
            evaluated.color[component] = RtPathTraceRuntimeEvalRegister(
                registers, registerCount, stage.colorRegisters[component],
                1.0f, &present);
            hasColor = hasColor || present;
        }
        output.colorStages += hasColor ? 1 : 0;
        const float alphaDelta = evaluated.color[3] - 1.0f;
        output.alphaStages += hasColor &&
            (alphaDelta < -1.0e-4f || alphaDelta > 1.0e-4f) ? 1 : 0;
        bool alphaPresent = false;
        evaluated.alphaTest = stage.hasAlphaTest
            ? RtPathTraceRuntimeEvalRegister(registers, registerCount,
                stage.alphaTestRegister, 0.0f, &alphaPresent) : 0.0f;
        evaluated.hasAlphaTest = stage.hasAlphaTest && alphaPresent;
        output.alphaTestStages += evaluated.hasAlphaTest ? 1 : 0;
        evaluated.hasTexMatrix = stage.hasTexMatrix;
        if (stage.hasTexMatrix)
        {
            ++output.texMatrixStages;
            for (int element = 0; element < 6; ++element)
            {
                const float fallback = element == 0 || element == 4
                    ? 1.0f : 0.0f;
                evaluated.texMatrix[element] = RtPathTraceRuntimeEvalRegister(
                    registers, registerCount,
                    stage.texMatrixRegisters[element], fallback);
            }
        }
        output.dynamicImageStages += stage.dynamicImage ? 1 : 0;
        output.cinematicStages += stage.cinematic ? 1 : 0;
        output.guiRenderTargetStages += stage.guiRenderTarget ? 1 : 0;
        output.programStages += stage.program ? 1 : 0;
        evaluated.emissive = stage.emissiveLike ||
            (stage.stageIndex == 0 && opaqueSwinglightCompatibility);
        if (output.orderedStageCount < RT_PT_RUNTIME_ORDERED_STAGE_CAPACITY)
        {
            output.orderedStages[output.orderedStageCount++] = evaluated;
        }
        else
        {
            output.orderedStageOverflow = true;
        }
        const int priority = (stage.hasAlphaTest ? 8 : 0) +
            (evaluated.enabled ? 4 : 0) + (evaluated.emissive ? 2 : 0);
        if (!selected || priority > output.selectedStagePriority ||
            (priority == output.selectedStagePriority &&
                RtPathTraceRuntimeLuminance(evaluated.color) >
                    RtPathTraceRuntimeLuminance(output.color)))
        {
            selected = true;
            output.selectedStageIndex = stage.stageIndex;
            output.selectedStagePriority = priority;
            output.selectedStageEmissive = evaluated.emissive;
            output.condition = evaluated.condition;
            output.alphaTest = evaluated.alphaTest;
            std::memcpy(output.color, evaluated.color, sizeof(output.color));
            std::memcpy(output.texMatrix, evaluated.texMatrix,
                sizeof(output.texMatrix));
        }
    }
    output.result = selected ? RtPathTraceRuntimeEvalBuildResult::Built
        : RtPathTraceRuntimeEvalBuildResult::NoSelectedStage;
    return output;
}

static bool SmokeDynamicEvalStageIsEmissiveLike(const shaderStage_t* stage)
{
    if (!stage)
    {
        return false;
    }

    const uint64 srcBlend = stage->drawStateBits & GLS_SRCBLEND_BITS;
    const uint64 dstBlend = stage->drawStateBits & GLS_DSTBLEND_BITS;
    return (srcBlend == GLS_SRCBLEND_ONE || srcBlend == GLS_SRCBLEND_SRC_ALPHA) &&
        dstBlend == GLS_DSTBLEND_ONE;
}

bool SmokeRegisterDependsOnRuntime(const idMaterial* material, int registerIndex)
{
    if (registerIndex < 0)
    {
        return false;
    }
    if (registerIndex < EXP_REG_NUM_PREDEFINED)
    {
        return true;
    }
    return material && material->ConstantRegisters() == nullptr;
}

bool SmokeStageUsesPerSurfaceMaterialState(const idMaterial* material, const shaderStage_t* stage)
{
    if (!material || !stage)
    {
        return false;
    }

    if (SmokeRegisterDependsOnRuntime(material, stage->conditionRegister))
    {
        return true;
    }
    if (stage->hasAlphaTest && SmokeRegisterDependsOnRuntime(material, stage->alphaTestRegister))
    {
        return true;
    }
    for (int component = 0; component < 4; ++component)
    {
        if (SmokeRegisterDependsOnRuntime(material, stage->color.registers[component]))
        {
            return true;
        }
    }
    if (stage->texture.hasMatrix)
    {
        for (int row = 0; row < 2; ++row)
        {
            for (int column = 0; column < 3; ++column)
            {
                if (SmokeRegisterDependsOnRuntime(material, stage->texture.matrix[row][column]))
                {
                    return true;
                }
            }
        }
    }
    return stage->texture.dynamic != DI_STATIC ||
        stage->texture.dynamicFrameCount > 0 ||
        stage->texture.cinematic != nullptr ||
        stage->texture.texgen == TG_SCREEN ||
        stage->texture.texgen == TG_SCREEN2 ||
        stage->newStage != nullptr;
}

static bool CapturePathTraceRuntimeMaterialStages(
    const idMaterial* material,
    RtPathTraceRuntimeMaterialStagePod* stages,
    int stageCapacity)
{
    if (!material || stageCapacity != material->GetNumStages() ||
        (stageCapacity != 0 && stages == nullptr))
    {
        return false;
    }
    for (int stageIndex = 0; stageIndex < stageCapacity; ++stageIndex)
    {
        RtPathTraceRuntimeMaterialStagePod& output = stages[stageIndex];
        output = {};
        output.stageIndex = stageIndex;
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage)
        {
            continue;
        }
        output.valid = true;
        output.usesPerSurfaceState =
            SmokeStageUsesPerSurfaceMaterialState(material, stage);
        output.diffuse = stage->lighting == SL_DIFFUSE;
        output.conditionRegister = stage->conditionRegister;
        for (int component = 0; component < 4; ++component)
        {
            output.colorRegisters[component] =
                stage->color.registers[component];
        }
        output.hasAlphaTest = stage->hasAlphaTest;
        output.alphaTestRegister = stage->alphaTestRegister;
        output.hasTexMatrix = stage->texture.hasMatrix;
        for (int row = 0; row < 2; ++row)
        {
            for (int column = 0; column < 3; ++column)
            {
                output.texMatrixRegisters[row * 3 + column] =
                    stage->texture.matrix[row][column];
            }
        }
        output.dynamicImage = stage->texture.dynamic != DI_STATIC ||
            stage->texture.dynamicFrameCount > 0;
        output.cinematic = stage->texture.cinematic != nullptr;
        output.guiRenderTarget = stage->texture.texgen == TG_SCREEN ||
            stage->texture.texgen == TG_SCREEN2 || SmokeStageIsRenderMap(stage);
        output.program = stage->newStage != nullptr;
        output.emissiveLike = SmokeDynamicEvalStageIsEmissiveLike(stage);
        output.drawStateBits = static_cast<std::uint64_t>(stage->drawStateBits);
        output.lighting = static_cast<std::int32_t>(stage->lighting);
        output.texgen = static_cast<std::int32_t>(stage->texture.texgen);
        output.imageDynamic = static_cast<std::int32_t>(stage->texture.dynamic);
        output.imagePresent = stage->texture.image != nullptr;
    }
    return true;
}

}
