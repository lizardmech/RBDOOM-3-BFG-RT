// Physical primary pass constant contract, same byte offsets as accepted CPU.
// Unused legacy constants remain padding until host controls are split separately.
#ifndef RB_UPT_PRIMARY_CONTROLS
#define RB_UPT_PRIMARY_CONTROLS
#ifdef __cplusplus
#include "upt_contract.hlsli"
namespace rb { namespace upt { namespace primary {
#define UPT_PC_PUBLIC
#define UPT_PC_FLOAT4 Float4
#define UPT_PC_UINT4 Uint4
#else
#define UPT_PC_PUBLIC public
#define UPT_PC_FLOAT4 float4
#define UPT_PC_UINT4 uint4
#endif
UPT_PC_PUBLIC struct UptPrimaryPassControls {
UPT_PC_PUBLIC UPT_PC_FLOAT4 CameraOriginAndTMax;
UPT_PC_PUBLIC UPT_PC_FLOAT4 CameraForwardAndTanX;
UPT_PC_PUBLIC UPT_PC_FLOAT4 CameraLeftAndTanY;
UPT_PC_PUBLIC UPT_PC_FLOAT4 CameraUpAndDebugMode;
UPT_PC_PUBLIC UPT_PC_FLOAT4 TextureInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 LightOriginAndRadius[32];
UPT_PC_PUBLIC UPT_PC_FLOAT4 LightColorAndIntensity[32];
UPT_PC_PUBLIC UPT_PC_FLOAT4 LightInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 PortalWindowInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 LightSpriteInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 ToyPathInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 EmissiveInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 EmissiveDistributionInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 BoundsOverlayInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 DoomAnalyticLightInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 DoomAnalyticLightRemapInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 RestirPTInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 IntegratorInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 IntegratorInfo2;
UPT_PC_PUBLIC UPT_PC_FLOAT4 PrevCameraOriginAndValid;
UPT_PC_PUBLIC UPT_PC_FLOAT4 PrevCameraForwardAndTanX;
UPT_PC_PUBLIC UPT_PC_FLOAT4 PrevCameraLeftAndTanY;
UPT_PC_PUBLIC UPT_PC_FLOAT4 PrevCameraUpAndTanY;
UPT_PC_PUBLIC UPT_PC_FLOAT4 SafetyInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 GeometryInfo0;
UPT_PC_PUBLIC UPT_PC_FLOAT4 GeometryInfo1;
UPT_PC_PUBLIC UPT_PC_FLOAT4 GeometryInfo2;
UPT_PC_PUBLIC UPT_PC_FLOAT4 GeometryInfo3;
UPT_PC_PUBLIC UPT_PC_FLOAT4 GeometryInfo4;
UPT_PC_PUBLIC UPT_PC_FLOAT4 DispatchTileInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 NeeInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 MotionVectorInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 RestirPTSurfaceInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 ReservedRestirPTDirectInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 ReservedRestirPTSparsityInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 ReservedRestirPTIndirectInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 RayReconstructionInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 RRProjectionDepthInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 ProducerReservedTail[20];
UPT_PC_PUBLIC UPT_PC_FLOAT4 DecalInfo;
UPT_PC_PUBLIC UPT_PC_FLOAT4 DecalInfo2;
UPT_PC_PUBLIC UPT_PC_FLOAT4 LiquidPoolInfo;
UPT_PC_PUBLIC UPT_PC_UINT4 StaticBucketRouteInfo;
};
#undef UPT_PC_PUBLIC
#undef UPT_PC_FLOAT4
#undef UPT_PC_UINT4
#ifdef __cplusplus
}}}
#endif
#endif
