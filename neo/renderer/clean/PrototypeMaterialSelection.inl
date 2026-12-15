// Frozen behavioral helpers, not the prototype capture/cache/upload machinery.
// Provenance and allowed adapter changes: PrototypeMaterialSelection.json.
#include "PrototypeMaterialKernel.h"
namespace renderer_clean::prototype_material {

static idCVar r_pathTracingForceTextureCodeUse("r_pathTracingForceTextureCodeUse","0",CVAR_RENDERER|CVAR_INTEGER,"Use four-digit Doom texture filename codes as RT smoke material image discovery hints");

static idCVar r_pathTracingAllowGuiTextures("r_pathTracingAllowGuiTextures","0",CVAR_RENDERER|CVAR_INTEGER,"Allow strictly validated GUI/SWF-like material textures into RT smoke bindless texture diagnostics");

bool SmokeNameContainsAny(const idStr& name, const char* const* tokens, int tokenCount)
{
    for (int tokenIndex = 0; tokenIndex < tokenCount; ++tokenIndex)
    {
        if (name.Find(tokens[tokenIndex], false) >= 0)
        {
            return true;
        }
    }
    return false;
}

static bool SmokeDrawStateIsAdditiveBlend(uint64 drawStateBits)
{
    const uint64 srcBlend = drawStateBits & GLS_SRCBLEND_BITS;
    const uint64 dstBlend = drawStateBits & GLS_DSTBLEND_BITS;
    return (srcBlend == GLS_SRCBLEND_ONE || srcBlend == GLS_SRCBLEND_SRC_ALPHA) && dstBlend == GLS_DSTBLEND_ONE;
}

bool SmokeStageIsAdditiveBlend(const shaderStage_t* stage)
{
    if (!stage)
    {
        return false;
    }

    return SmokeDrawStateIsAdditiveBlend(stage->drawStateBits);
}

bool SmokeNameHasDefault0200Code(const idStr& name)
{
    const int length = name.Length();
    for (int start = Max(0, length - 16); start <= length - 4; ++start)
    {
        if (idStr::Cmpn(name.c_str() + start, "0200", 4) != 0)
        {
            continue;
        }

        const bool boundedBefore =
            start == 0 ||
            name[start - 1] == '_' ||
            name[start - 1] == '-' ||
            name[start - 1] == '/' ||
            name[start - 1] == '.' ||
            name[start - 1] == '#';
        const bool boundedAfter =
            start + 4 >= length ||
            name[start + 4] == '_' ||
            name[start + 4] == '-' ||
            name[start + 4] == '.' ||
            name[start + 4] == '/';
        if (boundedBefore && boundedAfter)
        {
            return true;
        }
    }
    return false;
}

bool SmokeNameLooksAddDefault0200Texture(const char* imageName)
{
    if (!imageName || !imageName[0])
    {
        return false;
    }

    idStr name = imageName;
    name.BackSlashesToSlashes();
    return name.Find("_add", false) >= 0 && SmokeNameHasDefault0200Code(name);
}

bool SmokeStageIsFilterBlend(const shaderStage_t* stage, bool& blackKey)
{
    blackKey = false;
    if (!stage)
    {
        return false;
    }

    const uint64 srcBlend = stage->drawStateBits & GLS_SRCBLEND_BITS;
    const uint64 dstBlend = stage->drawStateBits & GLS_DSTBLEND_BITS;
    if (srcBlend == GLS_SRCBLEND_DST_COLOR && dstBlend == GLS_DSTBLEND_ZERO)
    {
        blackKey = false;
        return true;
    }
    if (srcBlend == GLS_SRCBLEND_ZERO && dstBlend == GLS_DSTBLEND_SRC_COLOR)
    {
        blackKey = false;
        return true;
    }
    if (srcBlend == GLS_SRCBLEND_ZERO && dstBlend == GLS_DSTBLEND_ONE_MINUS_SRC_COLOR)
    {
        blackKey = true;
        return true;
    }
    if (srcBlend == GLS_SRCBLEND_ONE_MINUS_DST_COLOR && dstBlend == GLS_DSTBLEND_ONE)
    {
        blackKey = true;
        return true;
    }

    return false;
}

bool SmokeStageIsRenderMap(const shaderStage_t* stage)
{
    if (!stage)
    {
        return false;
    }

    return stage->texture.dynamic == DI_GUI_RENDER ||
        stage->texture.dynamic == DI_RENDER_TARGET ||
        stage->texture.dynamic == DI_MIRROR_RENDER ||
        stage->texture.dynamic == DI_REMOTE_RENDER ||
        stage->texture.dynamic == DI_XRAY_RENDER;
}

static RtSmokeTranslucentClassifierStageInput
CaptureSmokeTranslucentClassifierStageInput(const shaderStage_t* stage)
{
    RtSmokeTranslucentClassifierStageInput destination;
    if (!stage)
    {
        return destination;
    }
    destination.valid = true;
    destination.lighting = static_cast<int>(stage->lighting);
    destination.texgen = static_cast<int>(stage->texture.texgen);
    destination.drawStateBits = stage->drawStateBits;
    destination.conditionRegister = stage->conditionRegister;
    destination.isRenderMap = SmokeStageIsRenderMap(stage);
    destination.hasImage = stage->texture.image != nullptr;
    destination.looksAddDefault0200 =
        destination.hasImage &&
        SmokeNameLooksAddDefault0200Texture(stage->texture.image->GetName());
    destination.hasScreenTexgen =
        stage->texture.texgen == TG_SCREEN ||
        stage->texture.texgen == TG_SCREEN2 ||
        destination.isRenderMap;
    destination.isAdditiveBlend =
        SmokeDrawStateIsAdditiveBlend(stage->drawStateBits);
    destination.isAmbientStage = stage->lighting == SL_AMBIENT;
    destination.isDiffuseStage = stage->lighting == SL_DIFFUSE;
    const uint64 srcBlend = stage->drawStateBits & GLS_SRCBLEND_BITS;
    const uint64 dstBlend = stage->drawStateBits & GLS_DSTBLEND_BITS;
    destination.hasAmbientBlendStage =
        destination.isAmbientStage &&
        (dstBlend != GLS_DSTBLEND_ZERO ||
         srcBlend == GLS_SRCBLEND_DST_COLOR ||
         srcBlend == GLS_SRCBLEND_ONE_MINUS_DST_COLOR);
    return destination;
}

RtSmokeTranslucentClassifierInfo ComputePrototypeClassifier(const idMaterial* material) {
 if(!material)return {};
 RtSmokeTranslucentClassifierInput input;input.materialPresent=true;
 input.sort=material->GetSort();input.sortIsGuiOrSubview=input.sort<=SS_GUI;
 input.sortIsDecal=input.sort>=SS_DECAL && input.sort<SS_FAR;
 input.sortIsPostProcess=input.sort>=SS_POST_PROCESS;
 input.polygonOffsetDecal=material->TestMaterialFlag(MF_POLYGONOFFSET);
 input.stageCount=material->GetNumStages();
 return BuildSmokeTranslucentClassifierInfoFromSource(input,material->GetName(),input.stageCount,
   [material](int i){return CaptureSmokeTranslucentClassifierStageInput(material->GetStage(i));});
}

static thread_local const idMaterial *activeClassifierMaterial=nullptr;
static thread_local const RtSmokeTranslucentClassifierInfo *activeClassifierValue=nullptr;
class ClassifierScope {
 const idMaterial *previousMaterial_;const RtSmokeTranslucentClassifierInfo *previousValue_;
public:
 ClassifierScope(const idMaterial *m,const RtSmokeTranslucentClassifierInfo &v):previousMaterial_(activeClassifierMaterial),previousValue_(activeClassifierValue) {
   activeClassifierMaterial=m;activeClassifierValue=&v;
 }
 ~ClassifierScope(){activeClassifierMaterial=previousMaterial_;activeClassifierValue=previousValue_;}
 ClassifierScope(const ClassifierScope &)=delete;
};
RtSmokeTranslucentClassifierInfo BuildSmokeTranslucentClassifierInfo(const idMaterial *m) {
 return activeClassifierMaterial==m && activeClassifierValue?*activeClassifierValue:ComputePrototypeClassifier(m);
}

void ResolveSmokeMaterialAlphaInfo(const idMaterial* material, const RtSmokeTranslucentClassifierInfo& classifier, bool& hasAlphaTest, float& alphaCutoff)
{
    hasAlphaTest = false;
    alphaCutoff = 0.0f;
    if (!material)
    {
        return;
    }

    const float* constantRegisters = material->ConstantRegisters();
    const int registerCount = material->GetNumRegisters();
    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage || !stage->hasAlphaTest || stage->ignoreAlphaTest)
        {
            continue;
        }

        hasAlphaTest = true;
        alphaCutoff = 0.5f;
        if (constantRegisters && stage->alphaTestRegister >= 0 && stage->alphaTestRegister < registerCount)
        {
            alphaCutoff = idMath::ClampFloat(0.0f, 1.0f, constantRegisters[stage->alphaTestRegister]);
        }
        return;
    }

    // Coverage is a derived material-wide summary. An explicit stage alphatest is
    // authoritative regardless of whether the declaration ended up classified as
    // perforated or translucent, and must not depend on material-name categories.
    (void)classifier;
    if (material->Coverage() == MC_PERFORATED)
    {
        hasAlphaTest = true;
        alphaCutoff = 0.5f;
    }
}

bool IsSmokeDetailDecalCardMaterial(const idMaterial* material, const RtSmokeTranslucentClassifierInfo& classifier)
{
    if (!material)
    {
        return false;
    }
    // Detail decals are surface-locked coplanar cards: level-authored grime, trim,
    // panels, signage, scorch sitting on a wall/floor. Effect cards are excluded by
    // orientation/deform/particle signals ONLY -- a dynamic or additive surface-locked
    // decal is still a detail decal (docs/decal_cards 02 M1 / 07).
    if (material->Deform() != DFRM_NONE)
    {
        return false;
    }
    if (classifier.hasScreenTexgen || classifier.sortIsGuiOrSubview || classifier.sortIsPostProcess)
    {
        return false;
    }
    if (classifier.nameLooksParticle || classifier.nameLooksGui)
    {
        return false;
    }
    return classifier.sortIsDecal || classifier.polygonOffsetDecal;
}

bool IsSmokeAdditiveDecalMaterial(const idMaterial* material)
{
    if (!material)
    {
        return false;
    }

    const RtSmokeTranslucentClassifierInfo info = BuildSmokeTranslucentClassifierInfo(material);
    if (!info.hasAdditiveBlend)
    {
        return false;
    }

    if (info.hasScreenTexgen || info.hasAddDefault0200Texture || info.nameLooksGui || info.nameLooksParticle || info.nameLooksGlass)
    {
        return false;
    }

    // An opaque interaction surface may carry an ambient additive stage as its
    // authored emissive layer (for example striplightxl1).  That does not make
    // the surface a transparent additive card: its diffuse interaction still
    // owns coverage and must terminate visibility/continuation rays.  Keep
    // explicitly sorted or polygon-offset decals eligible because those really
    // are receiver-modifying layers even when the declaration retained opaque
    // coverage.
    if (material->Coverage() == MC_OPAQUE &&
        info.hasDiffuseStage &&
        !info.sortIsDecal &&
        !info.polygonOffsetDecal)
    {
        return false;
    }

    return material->Coverage() == MC_TRANSLUCENT ||
        info.hasAmbientStage ||
        info.sortIsDecal ||
        info.polygonOffsetDecal ||
        info.nameLooksDecal ||
        info.nameLooksSignage ||
        info.nameLooksGlow;
}

const char* SmokeTextureUsageName(textureUsage_t usage)
{
    switch (usage)
    {
        case TD_SPECULAR:
            return "TD_SPECULAR";
        case TD_DIFFUSE:
            return "TD_DIFFUSE";
        case TD_DEFAULT:
            return "TD_DEFAULT";
        case TD_BUMP:
            return "TD_BUMP";
        case TD_COVERAGE:
            return "TD_COVERAGE";
        default:
            return va("TD_%d", static_cast<int>(usage));
    }
}

const char* SmokeTextureColorFormatName(textureColor_t colorFormat)
{
    switch (colorFormat)
    {
        case CFM_DEFAULT:
            return "CFM_DEFAULT";
        case CFM_NORMAL_DXT5:
            return "CFM_NORMAL_DXT5";
        case CFM_YCOCG_DXT5:
            return "CFM_YCOCG_DXT5";
        case CFM_GREEN_ALPHA:
            return "CFM_GREEN_ALPHA";
        default:
            return va("CFM_%d", static_cast<int>(colorFormat));
    }
}

enum class RtSmokeTextureCodeHint
{
    Unknown,
    Specular0000,
    DiffuseAlpha0100,
    Normal0300,
    AlphaClip1000
};

const char* SmokeTextureCodeHintName(RtSmokeTextureCodeHint hint)
{
    switch (hint)
    {
        case RtSmokeTextureCodeHint::Specular0000:
            return "0000/specular";
        case RtSmokeTextureCodeHint::DiffuseAlpha0100:
            return "0100/diffuse-alpha";
        case RtSmokeTextureCodeHint::Normal0300:
            return "0300/normal";
        case RtSmokeTextureCodeHint::AlphaClip1000:
            return "1000/alpha-clip";
        default:
            return "unknown";
    }
}

RtSmokeTextureCodeHint SmokeTextureCodeHintFromImageName(const char* imageName)
{
    if (!imageName || !imageName[0])
    {
        return RtSmokeTextureCodeHint::Unknown;
    }

    idStr name = imageName;
    name.BackSlashesToSlashes();
    const int length = name.Length();
    for (int start = Max(0, length - 12); start <= length - 4; ++start)
    {
        const bool fourDigits =
            name[start + 0] >= '0' && name[start + 0] <= '9' &&
            name[start + 1] >= '0' && name[start + 1] <= '9' &&
            name[start + 2] >= '0' && name[start + 2] <= '9' &&
            name[start + 3] >= '0' && name[start + 3] <= '9';
        if (!fourDigits)
        {
            continue;
        }

        const bool boundedBefore = start == 0 || name[start - 1] == '_' || name[start - 1] == '-' || name[start - 1] == '/' || name[start - 1] == '.';
        const bool boundedAfter = start + 4 >= length || name[start + 4] == '_' || name[start + 4] == '-' || name[start + 4] == '.' || name[start + 4] == '/';
        if (!boundedBefore || !boundedAfter)
        {
            continue;
        }

        if (idStr::Cmpn(name.c_str() + start, "0000", 4) == 0)
        {
            return RtSmokeTextureCodeHint::Specular0000;
        }
        if (idStr::Cmpn(name.c_str() + start, "0100", 4) == 0)
        {
            return RtSmokeTextureCodeHint::DiffuseAlpha0100;
        }
        if (idStr::Cmpn(name.c_str() + start, "0300", 4) == 0)
        {
            return RtSmokeTextureCodeHint::Normal0300;
        }
        if (idStr::Cmpn(name.c_str() + start, "1000", 4) == 0)
        {
            return RtSmokeTextureCodeHint::AlphaClip1000;
        }
    }

    return RtSmokeTextureCodeHint::Unknown;
}

bool SmokeImageNameLooksSpecularSuffix(const char* imageName)
{
    if (!imageName || !imageName[0])
    {
        return false;
    }

    idStr name = imageName;
    name.BackSlashesToSlashes();
    name.ToLower();
    name.StripFileExtension();

    const char* text = name.c_str();
    const int length = name.Length();
    int segmentStart = 0;
    for (int index = length - 1; index >= 0; --index)
    {
        if (text[index] == '/')
        {
            segmentStart = index + 1;
            break;
        }
    }

    for (int index = segmentStart; index < length - 1; ++index)
    {
        if (text[index] != '_' || text[index + 1] != 's')
        {
            continue;
        }
        if (index + 2 == length)
        {
            return true;
        }
        const char afterSpecToken = text[index + 2];
        return afterSpecToken == '_' ||
            afterSpecToken == '-' ||
            (afterSpecToken >= '0' && afterSpecToken <= '9');
    }

    return false;
}

bool SmokeStageConditionCanBeActive(const idMaterial* material, const shaderStage_t* stage)
{
    if (!material || !stage)
    {
        return false;
    }

    const float* constantRegisters = material->ConstantRegisters();
    const int registerCount = material->GetNumRegisters();
    if (constantRegisters && stage->conditionRegister >= 0 && stage->conditionRegister < registerCount)
    {
        return constantRegisters[stage->conditionRegister] != 0.0f;
    }
    return true;
}

idImage* FindSmokeImageByTextureCode(const idMaterial* material, RtSmokeTextureCodeHint wantedHint, idStr& reason)
{
    if (!material || wantedHint == RtSmokeTextureCodeHint::Unknown || r_pathTracingForceTextureCodeUse.GetInteger() == 0)
    {
        return nullptr;
    }

    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage || !SmokeStageConditionCanBeActive(material, stage) || !stage->texture.image)
        {
            continue;
        }

        const RtSmokeTextureCodeHint hint = SmokeTextureCodeHintFromImageName(stage->texture.image->GetName());
        if (hint == wantedHint)
        {
            reason = va("stage %d texture code %s", stageIndex, SmokeTextureCodeHintName(hint));
            return stage->texture.image;
        }
    }

    return nullptr;
}

idImage* FindSmokeImageBySpecularSuffix(const idMaterial* material, idStr& reason)
{
    if (!material)
    {
        return nullptr;
    }

    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage || !SmokeStageConditionCanBeActive(material, stage) || !stage->texture.image)
        {
            continue;
        }

        if (SmokeImageNameLooksSpecularSuffix(stage->texture.image->GetName()))
        {
            reason = va("stage %d _s suffix", stageIndex);
            return stage->texture.image;
        }
    }

    return nullptr;
}

idImage* FindSmokeImageByUsageAndFormat(const idMaterial* material, textureUsage_t wantedUsage, textureColor_t wantedFormat, stageLighting_t wantedLighting, idStr& reason)
{
    if (!material)
    {
        return nullptr;
    }

    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage || !SmokeStageConditionCanBeActive(material, stage) || !stage->texture.image)
        {
            continue;
        }
        if (wantedLighting != SL_AMBIENT && stage->lighting != wantedLighting)
        {
            continue;
        }

        idImage* image = stage->texture.image;
        if (image->GetUsage() == wantedUsage || image->GetOpts().colorFormat == wantedFormat)
        {
            reason = va("stage %d %s/%s", stageIndex, SmokeTextureUsageName(image->GetUsage()), SmokeTextureColorFormatName(image->GetOpts().colorFormat));
            return image;
        }
    }

    return nullptr;
}

bool IsSmokePortalWindowFallbackMaterial(const idMaterial* material)
{
    if (!material || material->Coverage() != MC_TRANSLUCENT)
    {
        return false;
    }

    const RtSmokeTranslucentClassifierInfo classifier = BuildSmokeTranslucentClassifierInfo(material);
    return classifier.sortIsGuiOrSubview || classifier.sortIsPostProcess || classifier.hasScreenTexgen;
}

bool IsSmokeObjectGlassFallbackMaterial(const idMaterial* material)
{
    if (!material || material->Coverage() != MC_TRANSLUCENT)
    {
        return false;
    }

    const RtSmokeTranslucentClassifierInfo classifier = BuildSmokeTranslucentClassifierInfo(material);
    return classifier.nameLooksGlass && !IsSmokePortalWindowFallbackMaterial(material);
}

bool IsSmokeTranslucentOverlayCardMaterial(const idMaterial* material, const RtSmokeTranslucentClassifierInfo& classifier)
{
    if (!material || material->Coverage() != MC_TRANSLUCENT)
    {
        return false;
    }
    if (IsSmokePortalWindowFallbackMaterial(material))
    {
        return false;
    }
    if (classifier.hasAddDefault0200Texture)
    {
        return false;
    }

    return classifier.sortIsDecal ||
        classifier.polygonOffsetDecal ||
        classifier.nameLooksDecal ||
        (classifier.hasAmbientBlendStage && !classifier.hasDiffuseStage);
}

idImage* FindSmokeDiffuseImage(const idMaterial* material, idStr& reason)
{
    if (!material)
    {
        reason = "null material";
        return nullptr;
    }

    idImage* image = material->GetFastPathDiffuseImage();
    if (image)
    {
        reason = "fastPathDiffuse";
        return image;
    }

    image = FindSmokeImageByUsageAndFormat(material, TD_DIFFUSE, CFM_YCOCG_DXT5, SL_DIFFUSE, reason);
    if (image)
    {
        return image;
    }

    image = FindSmokeImageByTextureCode(material, RtSmokeTextureCodeHint::DiffuseAlpha0100, reason);
    if (image)
    {
        return image;
    }

    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage || !SmokeStageConditionCanBeActive(material, stage) || stage->lighting != SL_DIFFUSE || !stage->texture.image)
        {
            continue;
        }

        reason = va("stage %d SL_DIFFUSE", stageIndex);
        return stage->texture.image;
    }

    const RtSmokeTranslucentClassifierInfo classifier = BuildSmokeTranslucentClassifierInfo(material);
    if (r_pathTracingAllowGuiTextures.GetInteger() != 0 && (material->HasGui() || classifier.nameLooksGui || classifier.sortIsGuiOrSubview))
    {
        for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
        {
            const shaderStage_t* stage = material->GetStage(stageIndex);
            if (!stage || !SmokeStageConditionCanBeActive(material, stage) || !stage->texture.image)
            {
                continue;
            }

            if (stage->texture.texgen == TG_SCREEN ||
                stage->texture.texgen == TG_SCREEN2 ||
                SmokeStageIsRenderMap(stage))
            {
                reason = va("stage %d GUI screen/dynamic", stageIndex);
                return stage->texture.image;
            }
        }

        for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
        {
            const shaderStage_t* stage = material->GetStage(stageIndex);
            if (!stage || !SmokeStageConditionCanBeActive(material, stage) || !stage->texture.image)
            {
                continue;
            }

            if (stage->lighting == SL_AMBIENT || stage->lighting == SL_DIFFUSE)
            {
                reason = va("stage %d GUI ambient/diffuse", stageIndex);
                return stage->texture.image;
            }
        }
    }

    if (IsSmokeTranslucentOverlayCardMaterial(material, classifier))
    {
        for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
        {
            const shaderStage_t* stage = material->GetStage(stageIndex);
            if (!stage || !SmokeStageConditionCanBeActive(material, stage) || stage->lighting != SL_AMBIENT || !stage->texture.image)
            {
                continue;
            }

            reason = va("stage %d SL_AMBIENT translucent blend", stageIndex);
            return stage->texture.image;
        }
    }

    reason = "no fast-path or diffuse-stage image";
    return nullptr;
}

idImage* FindSmokeNormalImage(const idMaterial* material, idStr& reason)
{
    if (!material)
    {
        reason = "null material";
        return nullptr;
    }

    idImage* image = material->GetFastPathBumpImage();
    if (image)
    {
        reason = "fastPathBump";
        return image;
    }

    image = FindSmokeImageByUsageAndFormat(material, TD_BUMP, CFM_NORMAL_DXT5, SL_BUMP, reason);
    if (image)
    {
        return image;
    }

    image = FindSmokeImageByTextureCode(material, RtSmokeTextureCodeHint::Normal0300, reason);
    if (image)
    {
        return image;
    }

    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage || !SmokeStageConditionCanBeActive(material, stage) || stage->lighting != SL_BUMP || !stage->texture.image)
        {
            continue;
        }

        reason = va("stage %d SL_BUMP", stageIndex);
        return stage->texture.image;
    }

    reason = "no fast-path or bump-stage image";
    return nullptr;
}

idImage* FindSmokeSpecularImage(const idMaterial* material, idStr& reason)
{
    if (!material)
    {
        reason = "null material";
        return nullptr;
    }

    idImage* image = material->GetFastPathSpecularImage();
    if (image)
    {
        reason = "fastPathSpecular";
        return image;
    }

    image = FindSmokeImageByUsageAndFormat(material, TD_SPECULAR, CFM_DEFAULT, SL_SPECULAR, reason);
    if (image)
    {
        return image;
    }

    image = FindSmokeImageByTextureCode(material, RtSmokeTextureCodeHint::Specular0000, reason);
    if (image)
    {
        return image;
    }

    image = FindSmokeImageBySpecularSuffix(material, reason);
    if (image)
    {
        return image;
    }

    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage || !SmokeStageConditionCanBeActive(material, stage) || stage->lighting != SL_SPECULAR || !stage->texture.image)
        {
            continue;
        }

        reason = va("stage %d SL_SPECULAR", stageIndex);
        return stage->texture.image;
    }

    reason = "no fast-path or specular-stage image";
    return nullptr;
}

bool SmokeStageIsAdditiveOrGlowLike(const shaderStage_t* stage)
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

bool SmokeStageTextureIsAnimatedOrViewDependent(const shaderStage_t* stage)
{
    if (!stage)
    {
        return false;
    }

    return stage->texture.cinematic != nullptr ||
        stage->texture.dynamic != DI_STATIC ||
        stage->texture.dynamicFrameCount > 0 ||
        stage->texture.texgen == TG_SCREEN ||
        stage->texture.texgen == TG_SCREEN2 ||
        stage->texture.texgen == TG_GLASSWARP;
}

bool SmokeStageConstantColor(const idMaterial* material, const shaderStage_t* stage, idVec4& color)
{
    color = idVec4(1.0f, 1.0f, 1.0f, 1.0f);
    if (!material || !stage)
    {
        return false;
    }

    const float* constantRegisters = material->ConstantRegisters();
    const int registerCount = material->GetNumRegisters();
    if (!constantRegisters)
    {
        return false;
    }

    for (int component = 0; component < 4; ++component)
    {
        const int registerIndex = stage->color.registers[component];
        if (registerIndex < 0 || registerIndex >= registerCount)
        {
            return false;
        }
        color[component] = constantRegisters[registerIndex];
    }
    color.x = Max(0.0f, color.x);
    color.y = Max(0.0f, color.y);
    color.z = Max(0.0f, color.z);
    color.w = idMath::ClampFloat(0.0f, 1.0f, color.w);
    return true;
}

bool IsSmokeReflectiveEyewearMaterial(const idMaterial* material)
{
    if (!material || material->Coverage() != MC_PERFORATED)
    {
        return false;
    }

    idStr materialName = material->GetName();
    static const char* eyewearTokens[] = { "glasses", "goggles", "gogs", "visor" };
    if (!SmokeNameContainsAny(materialName, eyewearTokens, sizeof(eyewearTokens) / sizeof(eyewearTokens[0])))
    {
        return false;
    }

    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (stage && stage->lighting == SL_SPECULAR && stage->texture.image)
        {
            return true;
        }
    }
    return false;
}

bool IsSmokeAbsorbingBlackMaterial(const idMaterial* material)
{
    if (!material)
    {
        return false;
    }

    idStr materialName = material->GetName();
    materialName.BackSlashesToSlashes();
    return materialName.Icmp("textures/sfx/black") == 0;
}

bool FindSmokeMaterialFallbackAlbedo(const idMaterial* material, idVec4& albedo)
{
    albedo = idVec4(0.0f, 0.0f, 0.0f, 1.0f);
    if (!material)
    {
        return false;
    }

    if (IsSmokeReflectiveEyewearMaterial(material))
    {
        albedo = idVec4(0.08f, 0.10f, 0.11f, 1.0f);
        return true;
    }

    const RtSmokeTranslucentClassifierInfo classifier = BuildSmokeTranslucentClassifierInfo(material);
    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage)
        {
            continue;
        }

        if (stage->texture.texgen == TG_SKYBOX_CUBE || stage->texture.texgen == TG_WOBBLESKY_CUBE)
        {
            albedo = idVec4(0.0f, 0.0f, 0.0f, 1.0f);
            return true;
        }
    }

    if (!IsSmokePortalWindowFallbackMaterial(material))
    {
        return false;
    }

    albedo = idVec4(0.55f, 0.70f, 0.72f, 1.0f);
    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage || (stage->lighting != SL_AMBIENT && stage->lighting != SL_DIFFUSE))
        {
            continue;
        }

        idVec4 stageColor;
        if (!SmokeStageConstantColor(material, stage, stageColor))
        {
            continue;
        }

        if (stageColor.x <= 0.0f && stageColor.y <= 0.0f && stageColor.z <= 0.0f)
        {
            continue;
        }

        albedo = stageColor;
        return true;
    }

    return true;
}

idImage* FindSmokeSkyEnvironmentImage(const idMaterial* material, idVec4& skyColor)
{
    skyColor = idVec4(1.0f, 1.0f, 1.0f, 1.0f);
    if (!material)
    {
        return nullptr;
    }

    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage || !stage->texture.image ||
            (stage->texture.texgen != TG_SKYBOX_CUBE && stage->texture.texgen != TG_WOBBLESKY_CUBE))
        {
            continue;
        }

        idVec4 stageColor;
        if (SmokeStageConstantColor(material, stage, stageColor))
        {
            skyColor = stageColor;
        }
        return stage->texture.image;
    }
    return nullptr;
}

uint32_t CountSmokeEmissiveChoices(const idMaterial* material, idStr& reason, idVec4& emissiveColor, bool& lightCandidate)
{
    emissiveColor = idVec4(0.0f, 0.0f, 0.0f, 1.0f);
    lightCandidate = false;
    uint32_t count=0;
    if (!material)
    {
        reason = "null material";
        return 0;
    }

    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage)
        {
            continue;
        }

        const bool skyOrCubeTexgen =
            stage->texture.texgen == TG_DIFFUSE_CUBE ||
            stage->texture.texgen == TG_REFLECT_CUBE ||
            stage->texture.texgen == TG_REFLECT_CUBE2 ||
            stage->texture.texgen == TG_SKYBOX_CUBE ||
            stage->texture.texgen == TG_WOBBLESKY_CUBE;
        if (skyOrCubeTexgen)
        {
            reason = va("stage %d rejected sky/cube material emissive texgen", stageIndex);
            return 0;
        }
    }

    const RtSmokeTranslucentClassifierInfo classifier = BuildSmokeTranslucentClassifierInfo(material);
    const bool allowLightPromotion = !(classifier.hasScreenTexgen ||
        classifier.hasAddDefault0200Texture ||
        classifier.sortIsGuiOrSubview ||
        classifier.sortIsDecal ||
        classifier.sortIsPostProcess ||
        classifier.nameLooksGui ||
        classifier.nameLooksParticle ||
        classifier.nameLooksGlass ||
        classifier.nameLooksDecal);

    const bool nameLooksEmissive = !classifier.hasAddDefault0200Texture && (classifier.nameLooksGlow || classifier.nameLooksSignage);
    const float* constantRegisters = material->ConstantRegisters();
    const int registerCount = material->GetNumRegisters();
    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage || stage->lighting != SL_AMBIENT)
        {
            continue;
        }
        if (constantRegisters && stage->conditionRegister >= 0 && stage->conditionRegister < registerCount && constantRegisters[stage->conditionRegister] == 0.0f)
        {
            continue;
        }

        const bool additiveStage = SmokeStageIsAdditiveOrGlowLike(stage);
        bool filterBlackKey = false;
        const bool filterStage = SmokeStageIsFilterBlend(stage, filterBlackKey);
        const bool skyOrCubeTexgen =
            stage->texture.texgen == TG_DIFFUSE_CUBE ||
            stage->texture.texgen == TG_REFLECT_CUBE ||
            stage->texture.texgen == TG_REFLECT_CUBE2 ||
            stage->texture.texgen == TG_SKYBOX_CUBE ||
            stage->texture.texgen == TG_WOBBLESKY_CUBE;
        if (skyOrCubeTexgen)
        {
            reason = va("stage %d rejected sky/cube emissive texgen", stageIndex);
            continue;
        }
        const bool stageLooksEmissive = additiveStage || (nameLooksEmissive && classifier.hasAmbientBlendStage && !classifier.nameLooksDecal && !filterStage);
        if (!stageLooksEmissive)
        {
            continue;
        }
        if (SmokeStageTextureIsAnimatedOrViewDependent(stage))
        {
            reason = va("stage %d rejected animated/view-dependent emissive texture", stageIndex);
            continue;
        }

        idVec4 stageColor;
        if (SmokeStageConstantColor(material, stage, stageColor))
        {
            emissiveColor = stageColor;
        }
        else
        {
            emissiveColor = idVec4(1.0f, 1.0f, 1.0f, 1.0f);
        }

        if (stage->texture.image)
        {
            reason = va("stage %d SL_AMBIENT glow/additive", stageIndex);
            lightCandidate = allowLightPromotion;
            ++count; continue;
        }

        if (additiveStage && (emissiveColor.x > 0.0f || emissiveColor.y > 0.0f || emissiveColor.z > 0.0f))
        {
            reason = va("stage %d SL_AMBIENT constant glow/additive", stageIndex);
            lightCandidate = allowLightPromotion;
            ++count; continue;
        }
    }

    reason = "no emissive ambient/additive stage";
    return count;
}

idImage* FindSmokeEmissiveImage(const idMaterial* material, idStr& reason, idVec4& emissiveColor, bool& lightCandidate, int* selectedStage)
{
    emissiveColor = idVec4(0.0f, 0.0f, 0.0f, 1.0f);
    lightCandidate = false;
    if(selectedStage)*selectedStage=-1;
    if (!material)
    {
        reason = "null material";
        return nullptr;
    }

    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage)
        {
            continue;
        }

        const bool skyOrCubeTexgen =
            stage->texture.texgen == TG_DIFFUSE_CUBE ||
            stage->texture.texgen == TG_REFLECT_CUBE ||
            stage->texture.texgen == TG_REFLECT_CUBE2 ||
            stage->texture.texgen == TG_SKYBOX_CUBE ||
            stage->texture.texgen == TG_WOBBLESKY_CUBE;
        if (skyOrCubeTexgen)
        {
            reason = va("stage %d rejected sky/cube material emissive texgen", stageIndex);
            return nullptr;
        }
    }

    const RtSmokeTranslucentClassifierInfo classifier = BuildSmokeTranslucentClassifierInfo(material);
    const bool allowLightPromotion = !(classifier.hasScreenTexgen ||
        classifier.hasAddDefault0200Texture ||
        classifier.sortIsGuiOrSubview ||
        classifier.sortIsDecal ||
        classifier.sortIsPostProcess ||
        classifier.nameLooksGui ||
        classifier.nameLooksParticle ||
        classifier.nameLooksGlass ||
        classifier.nameLooksDecal);

    const bool nameLooksEmissive = !classifier.hasAddDefault0200Texture && (classifier.nameLooksGlow || classifier.nameLooksSignage);
    const float* constantRegisters = material->ConstantRegisters();
    const int registerCount = material->GetNumRegisters();
    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage || stage->lighting != SL_AMBIENT)
        {
            continue;
        }
        if (constantRegisters && stage->conditionRegister >= 0 && stage->conditionRegister < registerCount && constantRegisters[stage->conditionRegister] == 0.0f)
        {
            continue;
        }

        const bool additiveStage = SmokeStageIsAdditiveOrGlowLike(stage);
        bool filterBlackKey = false;
        const bool filterStage = SmokeStageIsFilterBlend(stage, filterBlackKey);
        const bool skyOrCubeTexgen =
            stage->texture.texgen == TG_DIFFUSE_CUBE ||
            stage->texture.texgen == TG_REFLECT_CUBE ||
            stage->texture.texgen == TG_REFLECT_CUBE2 ||
            stage->texture.texgen == TG_SKYBOX_CUBE ||
            stage->texture.texgen == TG_WOBBLESKY_CUBE;
        if (skyOrCubeTexgen)
        {
            reason = va("stage %d rejected sky/cube emissive texgen", stageIndex);
            continue;
        }
        const bool stageLooksEmissive = additiveStage || (nameLooksEmissive && classifier.hasAmbientBlendStage && !classifier.nameLooksDecal && !filterStage);
        if (!stageLooksEmissive)
        {
            continue;
        }
        if (SmokeStageTextureIsAnimatedOrViewDependent(stage))
        {
            reason = va("stage %d rejected animated/view-dependent emissive texture", stageIndex);
            continue;
        }

        idVec4 stageColor;
        if (SmokeStageConstantColor(material, stage, stageColor))
        {
            emissiveColor = stageColor;
        }
        else
        {
            emissiveColor = idVec4(1.0f, 1.0f, 1.0f, 1.0f);
        }

        if (stage->texture.image)
        {
            reason = va("stage %d SL_AMBIENT glow/additive", stageIndex);
            lightCandidate = allowLightPromotion;
            if(selectedStage)*selectedStage=stageIndex;
            return stage->texture.image;
        }

        if (additiveStage && (emissiveColor.x > 0.0f || emissiveColor.y > 0.0f || emissiveColor.z > 0.0f))
        {
            reason = va("stage %d SL_AMBIENT constant glow/additive", stageIndex);
            lightCandidate = allowLightPromotion;
            if(selectedStage)*selectedStage=stageIndex;
            return nullptr;
        }
    }

    reason = "no emissive ambient/additive stage";
    return nullptr;
}

idImage* FindSmokeAlphaImage(const idMaterial* material, idStr& reason)
{
    if (!material)
    {
        reason = "null material";
        return nullptr;
    }

    // The declaring alpha-test stage is the primary source. Do not require a
    // filename category or MC_PERFORATED: explicit stage behavior is authoritative.
    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage || !stage->hasAlphaTest || stage->ignoreAlphaTest || !stage->texture.image)
        {
            continue;
        }

        // YCoCg DXT5 consumes the stored alpha channel for color reconstruction.
        // Prefer a separately parsed coverage image below rather than treating it
        // as authored opacity.
        if (stage->texture.image->GetOpts().colorFormat != CFM_YCOCG_DXT5)
        {
            reason = va("stage %d authored alpha-test", stageIndex);
            return stage->texture.image;
        }
    }

    idImage* image = FindSmokeImageByUsageAndFormat(material, TD_COVERAGE, CFM_GREEN_ALPHA, SL_COVERAGE, reason);
    if (image)
    {
        return image;
    }

    for (int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex)
    {
        const shaderStage_t* stage = material->GetStage(stageIndex);
        if (!stage || stage->ignoreAlphaTest || !stage->texture.image)
        {
            continue;
        }
        if (stage->lighting == SL_COVERAGE)
        {
            reason = va("stage %d SL_COVERAGE", stageIndex);
            return stage->texture.image;
        }
    }

    if (material->Coverage() != MC_PERFORATED)
    {
        reason = "no authored alpha-test or coverage stage";
        return nullptr;
    }

    // Legacy filename-code support is retained only as a compatibility fallback
    // for perforated declarations whose parsed stages expose no usable alpha image.
    image = FindSmokeImageByTextureCode(material, RtSmokeTextureCodeHint::AlphaClip1000, reason);
    if (image)
    {
        return image;
    }

    reason = "no SL_COVERAGE image";
    return nullptr;
}

}
