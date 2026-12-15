/*
* Copyright (c) 2014-2021, NVIDIA CORPORATION. All rights reserved.
* Copyright (C) 2022-2025 Robert Beckebans (id Tech 4x integration)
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

#include "precompiled.h"
#pragma hdrstop

#include "renderer/RenderCommon.h"
#include "TonemapPass.h"
#include "TonemapPass_cb.h"

#include <sys/DeviceManager.h>
#include "libs/stb/stb_image.h"

#include <cmath>
#include <memory>
#include <vector>

extern DeviceManager* deviceManager;

static idCVar r_PTtonemap( "r_PTtonemap", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER | CVAR_NOCHEAT,
                           "PT tonemap (0 = ACES, 1 = AgX Default)", 0, 1 );
static idCVar r_PTcontrast( "r_PTcontrast", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT | CVAR_NOCHEAT,
                            "PT colour contrast about 0.5 after tonemapping", 0.0f, 2.0f );
static idCVar r_PTsaturation( "r_PTsaturation", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT | CVAR_NOCHEAT,
                              "PT colour saturation after contrast", 0.0f, 2.0f );
static idCVar r_PTlut( "r_PTlut", "", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_NOCHEAT,
                       "PT display-space PNG LUT strip path relative to base (empty disables)" );
static idCVar r_PTlutreload( "r_PTlutreload", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_NOCHEAT,
                             "Reload the selected PT PNG strip on the next PT tonemap" );

static float PtGradeValue( const idCVar& control )
{
	const float value = control.GetFloat();
	return std::isfinite( value ) ? idMath::ClampFloat( 0.0f, 2.0f, value ) : 1.0f;
}

TonemapPass::TonemapPass()
	: isLoaded( false )
	, colorLut( nullptr )
	, colorLutSize( 0 )
	, commonPasses( nullptr )
	, pcEnabledHistogram( false )
	, pcEnabledExposure( false )
	, pcEnabledTonemap( false )
{
}

void TonemapPass::Init( nvrhi::DeviceHandle _device, CommonRenderPasses* _commonPasses, const CreateParameters& _params, nvrhi::IFramebuffer* _sampleFramebuffer )
{
	assert( _params.histogramBins <= 256 );

	device = _device;
	commonPasses = _commonPasses;

	auto histogramShaderInfo = ( _params.isTextureArray ) ? renderProgManager.GetProgramInfo( BUILTIN_HISTOGRAM_TEX_ARRAY_CS ) : renderProgManager.GetProgramInfo( BUILTIN_HISTOGRAM_CS );
	auto exposureShaderInfo = renderProgManager.GetProgramInfo( BUILTIN_EXPOSURE_CS );
	auto tonemapShaderInfo = renderProgManager.GetProgramInfo( BUILTIN_TONEMAPPING );

	histogramShader = histogramShaderInfo.cs;
	exposureShader = exposureShaderInfo.cs;
	tonemapShader = tonemapShaderInfo.ps;

	// Determine if push constants can be used
	size_t pcSize = sizeof( ToneMappingConstants );
	pcEnabledHistogram = histogramShaderInfo.usesPushConstants;
	pcEnabledExposure = exposureShaderInfo.usesPushConstants;
	pcEnabledTonemap = tonemapShaderInfo.usesPushConstants;

	if( !pcEnabledHistogram || !pcEnabledExposure || !pcEnabledTonemap )
	{
		nvrhi::BufferDesc constantBufferDesc;
		constantBufferDesc.byteSize = pcSize;
		constantBufferDesc.debugName = "ToneMappingConstants";
		constantBufferDesc.isConstantBuffer = true;
		constantBufferDesc.isVolatile = true;
		constantBufferDesc.maxVersions = _params.numConstantBufferVersions;
		toneMappingCb = device->createBuffer( constantBufferDesc );
	}

	nvrhi::BufferDesc storageBufferDesc;
	storageBufferDesc.byteSize = sizeof( uint ) * _params.histogramBins;
	storageBufferDesc.format = nvrhi::Format::R32_UINT;
	storageBufferDesc.canHaveUAVs = true;
	storageBufferDesc.debugName = "HistogramBuffer";
	storageBufferDesc.initialState = nvrhi::ResourceStates::UnorderedAccess;
	storageBufferDesc.keepInitialState = true;
	storageBufferDesc.canHaveTypedViews = true;
	histogramBuffer = device->createBuffer( storageBufferDesc );

	if( _params.exposureBufferOverride )
	{
		exposureBuffer = _params.exposureBufferOverride;
	}
	else
	{
		storageBufferDesc.byteSize = sizeof( uint );
		storageBufferDesc.format = nvrhi::Format::R32_UINT;
		storageBufferDesc.debugName = "ExposureBuffer";
		exposureBuffer = device->createBuffer( storageBufferDesc );
	}

	storageBufferDesc.byteSize = sizeof( uint );
	storageBufferDesc.debugName = "PTExposureBuffer";
	ptExposureBuffer = device->createBuffer( storageBufferDesc );
	lastPtMeterTime = 0;

	colorLut = globalImages->blackImage;

	if( _params.colorLUT )
	{
		int w = _params.colorLUT->GetOpts().width;
		int h = _params.colorLUT->GetOpts().height;

		colorLutSize = h;

		if( w != h * h )
		{
			common->Error( "Color LUT texture size must be: width = (n*n), height = (n)" );
			colorLutSize = 0.f;
		}
		else
		{
			colorLut = _params.colorLUT;
		}
	}

	// histogram pipeline
	{
		nvrhi::BindingLayoutDesc histogramLayout;
		histogramLayout.visibility = nvrhi::ShaderType::Compute;
		if( pcEnabledHistogram )
		{
			histogramLayout.bindings =
			{
				nvrhi::BindingLayoutItem::PushConstants( 0, pcSize ),
				nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
				nvrhi::BindingLayoutItem::TypedBuffer_UAV( 0 )
			};
		}
		else
		{
			histogramLayout.bindings =
			{
				nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
				nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
				nvrhi::BindingLayoutItem::TypedBuffer_UAV( 0 )
			};
		}

		histogramBindingLayout = device->createBindingLayout( histogramLayout );

		nvrhi::ComputePipelineDesc computePipelineDesc;
		computePipelineDesc.CS = histogramShader;
		computePipelineDesc.bindingLayouts = { histogramBindingLayout };
		histogramPipeline = device->createComputePipeline( computePipelineDesc );
	}

	// exposure pipeline
	{
		nvrhi::BindingLayoutDesc layoutDesc;
		layoutDesc.visibility = nvrhi::ShaderType::Compute;
		if( pcEnabledExposure )
		{
			layoutDesc.bindings =
			{
				nvrhi::BindingLayoutItem::PushConstants( 0, pcSize ),
				nvrhi::BindingLayoutItem::TypedBuffer_SRV( 0 ),
				nvrhi::BindingLayoutItem::TypedBuffer_UAV( 0 )
			};
		}
		else
		{
			// Use volatile constant buffer for exposure
			layoutDesc.bindings =
			{
				nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
				nvrhi::BindingLayoutItem::TypedBuffer_SRV( 0 ),
				nvrhi::BindingLayoutItem::TypedBuffer_UAV( 0 )
			};
		}

		nvrhi::BindingSetDesc bindingSetDesc;
		if( pcEnabledExposure )
		{
			bindingSetDesc.bindings =
			{
				nvrhi::BindingSetItem::PushConstants( 0, pcSize ),
				nvrhi::BindingSetItem::TypedBuffer_SRV( 0, histogramBuffer ),
				nvrhi::BindingSetItem::TypedBuffer_UAV( 0, exposureBuffer )
			};
		}
		else
		{
			bindingSetDesc.bindings =
			{
				nvrhi::BindingSetItem::ConstantBuffer( 0, toneMappingCb ),
				nvrhi::BindingSetItem::TypedBuffer_SRV( 0, histogramBuffer ),
				nvrhi::BindingSetItem::TypedBuffer_UAV( 0, exposureBuffer )
			};
		}
		exposureBindingLayout = device->createBindingLayout( layoutDesc );
		exposureBindingSet = device->createBindingSet( bindingSetDesc, exposureBindingLayout );
		if( ptExposureBuffer )
		{
			bindingSetDesc.bindings[2] = nvrhi::BindingSetItem::TypedBuffer_UAV( 0, ptExposureBuffer );
			ptExposureBindingSet = device->createBindingSet( bindingSetDesc, exposureBindingLayout );
		}

		nvrhi::ComputePipelineDesc computePipelineDesc;
		computePipelineDesc.CS = exposureShader;
		computePipelineDesc.bindingLayouts = { exposureBindingLayout };
		exposurePipeline = device->createComputePipeline( computePipelineDesc );
	}

	{
		nvrhi::BindingLayoutDesc layoutDesc;
		layoutDesc.visibility = nvrhi::ShaderType::Pixel;
		if( pcEnabledTonemap )
		{
			layoutDesc.bindings =
			{
				nvrhi::BindingLayoutItem::PushConstants( 0, pcSize ),
				nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
				nvrhi::BindingLayoutItem::TypedBuffer_SRV( 1 ),
				nvrhi::BindingLayoutItem::Texture_SRV( 2 ),
				nvrhi::BindingLayoutItem::Sampler( 0 )
			};
		}
		else
		{
			layoutDesc.bindings =
			{
				nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
				nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
				nvrhi::BindingLayoutItem::TypedBuffer_SRV( 1 ),
				nvrhi::BindingLayoutItem::Texture_SRV( 2 ),
				nvrhi::BindingLayoutItem::Sampler( 0 )
			};
		}
		renderBindingLayout = device->createBindingLayout( layoutDesc );

		nvrhi::GraphicsPipelineDesc pipelineDesc;
		pipelineDesc.primType = nvrhi::PrimitiveType::TriangleStrip;
		pipelineDesc.VS = tonemapShaderInfo.vs;
		pipelineDesc.PS = tonemapShaderInfo.ps;
		pipelineDesc.bindingLayouts = { renderBindingLayout };

		pipelineDesc.renderState.rasterState.setCullNone();
		pipelineDesc.renderState.depthStencilState.depthTestEnable = false;
		pipelineDesc.renderState.depthStencilState.stencilEnable = false;

		renderPipeline = device->createGraphicsPipeline( pipelineDesc, _sampleFramebuffer );
	}

	isLoaded = true;
}

void TonemapPass::UpdatePtColorLut( nvrhi::ICommandList* commandList )
{
	const char* path = r_PTlut.GetString();
	if( ptColorLutPath.Cmp( path ) == 0 && !r_PTlutreload.GetBool() )
	{
		return;
	}

	ptColorLutPath = path;
	r_PTlutreload.SetBool( false );
	ptColorLutBindingSet = nullptr;
	ptColorLut = nullptr;
	if( ptColorLutPath.IsEmpty() )
	{
		return;
	}

	constexpr int maxStripSize = 64;
	constexpr int maxPngBytes = 2 * 1024 * 1024;
	constexpr byte pngSignature[] = { 137, 80, 78, 71, 13, 10, 26, 10 };
	std::unique_ptr<idFile> file( fileSystem->OpenFileRead( ptColorLutPath.c_str(), false ) );
	const int length = file ? file->Length() : 0;
	int width = 0, height = 0, channels = 0;
	std::vector<byte> encoded;
	if( length >= int( sizeof( pngSignature ) ) && length <= maxPngBytes )
	{
		encoded.resize( length );
		if( file->Read( encoded.data(), length ) != length ||
			memcmp( encoded.data(), pngSignature, sizeof( pngSignature ) ) != 0 ||
			!stbi_info_from_memory( encoded.data(), length, &width, &height, &channels ) ||
			height < 2 || height > maxStripSize || width != height * height )
		{
			encoded.clear();
		}
	}

	std::unique_ptr<stbi_uc, decltype( &stbi_image_free )> pixels(
		encoded.empty() ? nullptr : stbi_load_from_memory( encoded.data(), length, &width, &height, &channels, STBI_rgb_alpha ),
		stbi_image_free );
	if( !pixels )
	{
		common->Warning( "PT LUT '%s' ignored. Expected a readable N*N by N PNG with N from 2 to %d and size at most 2 MiB",
		                 ptColorLutPath.c_str(), maxStripSize );
		return;
	}

	nvrhi::TextureDesc desc;
	desc.width = width;
	desc.height = height;
	desc.format = nvrhi::Format::RGBA8_UNORM;
	desc.debugName = "PT colour LUT";
	desc.setInitialState( nvrhi::ResourceStates::ShaderResource ).setKeepInitialState( true );
	ptColorLut = device->createTexture( desc );
	if( !ptColorLut )
	{
		common->Warning( "Could not create PT LUT '%s'", ptColorLutPath.c_str() );
		return;
	}

	commandList->writeTexture( ptColorLut, 0, 0, pixels.get(), size_t( width ) * 4 );
}

void TonemapPass::Render(
	nvrhi::ICommandList* commandList,
	const ToneMappingParameters& params,
	const viewDef_t* viewDef,
	nvrhi::ITexture* sourceTexture,
	nvrhi::FramebufferHandle _targetFb )
{
	if( params.ptDisplayGrade )
	{
		UpdatePtColorLut( commandList );
	}
	const auto createBindingSet = [&]( nvrhi::ITexture* lut ) {
		nvrhi::BindingSetDesc desc;
		desc.bindings = {
			pcEnabledTonemap ? nvrhi::BindingSetItem::PushConstants( 0, sizeof( ToneMappingConstants ) )
			                 : nvrhi::BindingSetItem::ConstantBuffer( 0, toneMappingCb ),
			nvrhi::BindingSetItem::Texture_SRV( 0, sourceTexture ),
			nvrhi::BindingSetItem::TypedBuffer_SRV( 1, params.ptDisplayGrade && ptExposureBindingSet
				? ptExposureBuffer.Get() : exposureBuffer.Get() ),
			nvrhi::BindingSetItem::Texture_SRV( 2, lut ),
			nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearClampSampler )
		};
		return device->createBindingSet( desc, renderBindingLayout );
	};

	nvrhi::BindingSetHandle renderBindingSet;
	if( params.ptDisplayGrade && ptColorLut )
	{
		if( !ptColorLutBindingSet ||
			sourceTexture != ptColorLutBindingSet->getDesc()->bindings[1].resourceHandle ||
			ptColorLut.Get() != ptColorLutBindingSet->getDesc()->bindings[3].resourceHandle )
		{
			ptColorLutBindingSet = createBindingSet( ptColorLut.Get() );
		}
		renderBindingSet = ptColorLutBindingSet;
		if( !renderBindingSet )
		{
			common->Warning( "Could not bind PT LUT '%s'", ptColorLutPath.c_str() );
			ptColorLut = nullptr;
		}
	}
	const bool usePtLut = renderBindingSet != nullptr;
	if( !usePtLut && params.ptDisplayGrade )
	{
		if( !ptRenderBindingSet || sourceTexture != ptRenderBindingSet->getDesc()->bindings[1].resourceHandle )
			ptRenderBindingSet = createBindingSet( colorLut->GetTextureHandle() );
		renderBindingSet = ptRenderBindingSet;
		if( !renderBindingSet ) return;
	}
	else if( !usePtLut )
	{
		const size_t renderHash = std::hash<nvrhi::ITexture*>()( sourceTexture );
		for( int i = renderBindingHash.First( renderHash ); i != -1; i = renderBindingHash.Next( i ) )
		{
			nvrhi::BindingSetHandle bindingSet = renderBindingSets[i];
			if( sourceTexture == bindingSet->getDesc()->bindings[1].resourceHandle )
			{
				renderBindingSet = bindingSet;
				break;
			}
		}
		if( !renderBindingSet )
		{
			renderBindingSet = createBindingSet( colorLut->GetTextureHandle() );
			if( !renderBindingSet )
			{
				return;
			}
			renderBindingSets.Append( renderBindingSet );
			renderBindingHash.Add( renderHash, renderBindingSets.Num() - 1 );
		}
	}

	{
		nvrhi::GraphicsState state;
		state.pipeline = renderPipeline;
		state.framebuffer = _targetFb;
		state.bindings = { renderBindingSet };
		nvrhi::Viewport viewport{ ( float )viewDef->viewport.x1,
								  ( float )viewDef->viewport.x2 + 1,
								  ( float )viewDef->viewport.y1,
								  ( float )viewDef->viewport.y2 + 1,
								  viewDef->viewport.zmin,
								  viewDef->viewport.zmax };
		state.viewport.addViewportAndScissorRect( viewport );

		const int lutSize = params.ptDisplayGrade
		                    ? ( usePtLut ? int( ptColorLut->getDesc().height ) : 0 )
		                    : ( params.enableColorLUT ? colorLutSize : 0 );

		ToneMappingConstants toneMappingConstants = {};
		toneMappingConstants.exposureScale = ::exp2f( r_exposure.GetFloat() );
		toneMappingConstants.whitePointInvSquared = 1.f / powf( params.whitePoint, 2.f );
		toneMappingConstants.minAdaptedLuminance = r_hdrMinLuminance.GetFloat();
		toneMappingConstants.maxAdaptedLuminance = r_hdrMaxLuminance.GetFloat();
		toneMappingConstants.sourceSlice = 0;
		const float lutWidth = float( lutSize * lutSize );
		const float lutHeight = float( lutSize );
		toneMappingConstants.colorLUTTextureSize = idVec2( lutWidth, lutHeight );
		// The scalar/idVec2 overload mutates its vector operand, and default idVec2 leaves it uninitialized.
		toneMappingConstants.colorLUTTextureSizeInv = lutSize > 0
		        ? idVec2( 1.f / lutWidth, 1.f / lutHeight ) : idVec2( 0.f, 0.f );
		if( params.ptDisplayGrade )
		{
			// In the draw only, this lane selects a fixed adapted luminance.
			// 0.5 keeps the reference gain at 1 for EV -1.
			if( !r_hdrAutoExposure.GetBool() || !ptExposureBindingSet )
			{
				toneMappingConstants.eyeAdaptationSpeedUp = 0.5f;
			}
			const float contrast = PtGradeValue( r_PTcontrast );
			const float saturation = PtGradeValue( r_PTsaturation );
			// Only this draw uses the exposure pass's otherwise unused slots for grading.
			// The separate histogram and exposure dispatches keep their native values.
			toneMappingConstants.logLuminanceScale = contrast;
			toneMappingConstants.logLuminanceBias = saturation;
			// In the pixel pass 0 is legacy, 1 is graded PT ACES, and 2 is PT AgX.
			toneMappingConstants.frameTime = ( usePtLut || contrast != 1.f || saturation != 1.f ) ? 1.f : 0.f;
			if( r_PTtonemap.GetInteger() == 1 )
			{
				toneMappingConstants.frameTime = 2.f;
			}
		}

		if( !pcEnabledTonemap )
		{
			commandList->writeBuffer( toneMappingCb, &toneMappingConstants, sizeof( toneMappingConstants ) );
		}

		commandList->setGraphicsState( state );

		if( pcEnabledTonemap )
		{
			commandList->setPushConstants( &toneMappingConstants, sizeof( toneMappingConstants ) );
		}

		nvrhi::DrawArguments args;
		args.instanceCount = 1;
		args.vertexCount = 4;
		commandList->draw( args );
	}
}

void TonemapPass::SimpleRender( nvrhi::ICommandList* commandList, const ToneMappingParameters& params, const viewDef_t* viewDef, nvrhi::ITexture* sourceTexture, nvrhi::FramebufferHandle _fbHandle )
{
	commandList->beginMarker( "ToneMapping" );
	if( !params.ptDisplayGrade || ( r_hdrAutoExposure.GetBool() && ptExposureBindingSet ) )
	{
		ResetHistogram( commandList );
		AddFrameToHistogram( commandList, viewDef, sourceTexture, params.ptDisplayGrade );
		ComputeExposure( commandList, params );
	}
	else
	{
		lastPtMeterTime = 0;
	}
	Render( commandList, params, viewDef, sourceTexture, _fbHandle );
	commandList->endMarker();
}

static constexpr float minLuminance = -10.f;
static constexpr float maxLuminance = 4.f;

void TonemapPass::ResetHistogram( nvrhi::ICommandList* commandList )
{
	commandList->clearBufferUInt( histogramBuffer, 0 );
}

void TonemapPass::AddFrameToHistogram( nvrhi::ICommandList* commandList, const viewDef_t* viewDef, nvrhi::ITexture* sourceTexture, bool pt )
{
	size_t renderHash = std::hash<nvrhi::ITexture*>()( sourceTexture );
	nvrhi::BindingSetHandle bindingSet;
	if( pt && ptHistogramBindingSet && sourceTexture == ptHistogramBindingSet->getDesc()->bindings[1].resourceHandle )
		bindingSet = ptHistogramBindingSet;
	for( int i = pt ? -1 : histogramBindingHash.First( renderHash ); i != -1; i = histogramBindingHash.Next( i ) )
	{
		nvrhi::BindingSetHandle foundSet = histogramBindingSets[i];
		if( sourceTexture == foundSet->getDesc()->bindings[1].resourceHandle )
		{
			bindingSet = foundSet;
			break;
		}
	}

	if( !bindingSet )
	{
		nvrhi::BindingSetDesc bindingSetDesc;
		if( pcEnabledHistogram )
		{
			bindingSetDesc.bindings =
			{
				nvrhi::BindingSetItem::PushConstants( 0, sizeof( ToneMappingConstants ) ),
				nvrhi::BindingSetItem::Texture_SRV( 0, sourceTexture ),
				nvrhi::BindingSetItem::TypedBuffer_UAV( 0, histogramBuffer )
			};
		}
		else
		{
			bindingSetDesc.bindings =
			{
				nvrhi::BindingSetItem::ConstantBuffer( 0, toneMappingCb ),
				nvrhi::BindingSetItem::Texture_SRV( 0, sourceTexture ),
				nvrhi::BindingSetItem::TypedBuffer_UAV( 0, histogramBuffer )
			};
		}

		bindingSet = device->createBindingSet( bindingSetDesc, histogramBindingLayout );
		if( !bindingSet ) return;
		if( pt )
			ptHistogramBindingSet = bindingSet;
		else
		{
			histogramBindingSets.Append( bindingSet );
			histogramBindingHash.Add( renderHash, histogramBindingSets.Num() - 1 );
		}
	}

	nvrhi::ViewportState viewportState;
	nvrhi::Viewport viewport{ ( float )viewDef->viewport.x1,
							  ( float )viewDef->viewport.x2,
							  ( float )viewDef->viewport.y1,
							  ( float )viewDef->viewport.y2,
							  viewDef->viewport.zmin,
							  viewDef->viewport.zmax };
	// Normalized sampling scales fallback beauty to the LDR viewport. The
	// histogram reads integer source coordinates, so use the HDR extent.
	if( pt )
		viewport = nvrhi::Viewport( sourceTexture->getDesc().width, sourceTexture->getDesc().height );
	viewportState.addViewportAndScissorRect( viewport );

	for( uint viewportIndex = 0; viewportIndex < viewportState.scissorRects.size(); viewportIndex++ )
	{
		ToneMappingConstants toneMappingConstants = {};
		const float low = pt ? minLuminance : r_hdrMinLuminance.GetFloat();
		const float high = pt ? maxLuminance : r_hdrMaxLuminance.GetFloat();
		toneMappingConstants.logLuminanceScale = 1.f / ( pt ? high - low : low - high );
		toneMappingConstants.logLuminanceBias = -low * toneMappingConstants.logLuminanceScale;
		toneMappingConstants.exposureScale = pt ? 1.f : 0.f;

		nvrhi::Rect& scissor = viewportState.scissorRects[viewportIndex];
		toneMappingConstants.viewOrigin = idVec2i( scissor.minX, scissor.minY );
		toneMappingConstants.viewSize = idVec2i( scissor.maxX - scissor.minX, scissor.maxY - scissor.minY );
		toneMappingConstants.sourceSlice = 0;

		if( !pcEnabledHistogram )
		{
			commandList->writeBuffer( toneMappingCb, &toneMappingConstants, sizeof( toneMappingConstants ) );
		}

		nvrhi::ComputeState state;
		state.pipeline = histogramPipeline;
		state.bindings = { bindingSet };
		commandList->setComputeState( state );

		if( pcEnabledHistogram )
		{
			commandList->setPushConstants( &toneMappingConstants, sizeof( toneMappingConstants ) );
		}

		idVec2i numGroups = ( toneMappingConstants.viewSize + idVec2i( 15, 15 ) ) / idVec2i( 16, 16 );
		commandList->dispatch( numGroups.x, numGroups.y, 1 );
	}
}

void TonemapPass::ComputeExposure( nvrhi::ICommandList* commandList, const ToneMappingParameters& params )
{
	ToneMappingConstants toneMappingConstants = {};
	toneMappingConstants.logLuminanceScale = maxLuminance - minLuminance;
	toneMappingConstants.logLuminanceBias = minLuminance;
	toneMappingConstants.histogramLowPercentile = Min( 0.99f, Max( 0.f, params.histogramLowPercentile ) );
	toneMappingConstants.histogramHighPercentile = Min( 1.f, Max( toneMappingConstants.histogramLowPercentile, params.histogramHighPercentile ) );
	toneMappingConstants.eyeAdaptationSpeedUp = r_hdrAdaptionRate.GetFloat();
	toneMappingConstants.eyeAdaptationSpeedDown = r_hdrAdaptionRate.GetFloat() / 2.f;
	toneMappingConstants.minAdaptedLuminance = r_hdrMinLuminance.GetFloat();
	toneMappingConstants.maxAdaptedLuminance = r_hdrMaxLuminance.GetFloat();
	if( params.ptDisplayGrade )
	{
		const uint64_t now = Sys_Microseconds();
		const bool continuous = lastPtMeterTime != 0 && lastPtMeterFrame + 1 == params.ptFrame;
		toneMappingConstants.exposureScale = 1.f;
		toneMappingConstants.frameTime = continuous ? float( now - lastPtMeterTime ) * 1e-6f : -1.f;
		toneMappingConstants.minAdaptedLuminance = Max( 1e-6f, toneMappingConstants.minAdaptedLuminance );
		toneMappingConstants.maxAdaptedLuminance = Max( toneMappingConstants.minAdaptedLuminance,
			toneMappingConstants.maxAdaptedLuminance );
		lastPtMeterTime = now;
		lastPtMeterFrame = params.ptFrame;
	}
	else
	{
		lastPtMeterTime = 0;
		toneMappingConstants.frameTime = Sys_Milliseconds() / 1000.0f;
	}

	if( !pcEnabledExposure )
	{
		commandList->writeBuffer( toneMappingCb, &toneMappingConstants, sizeof( toneMappingConstants ) );
	}

	nvrhi::ComputeState state;
	state.pipeline = exposurePipeline;
	state.bindings = { params.ptDisplayGrade ? ptExposureBindingSet : exposureBindingSet };
	commandList->setComputeState( state );

	if( pcEnabledExposure )
	{
		commandList->setPushConstants( &toneMappingConstants, sizeof( toneMappingConstants ) );
	}

	commandList->dispatch( 1 );
}