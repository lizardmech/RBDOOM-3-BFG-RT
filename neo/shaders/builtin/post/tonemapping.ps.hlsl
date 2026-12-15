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

#pragma pack_matrix(row_major)

#include "vulkan.hlsli"
#include "tonemapping_cb.h"

// *INDENT-OFF*
#if SOURCE_ARRAY
Texture2DArray t_Source : register(t0);
#else
Texture2D t_Source : register(t0);
#endif
Buffer<uint> t_Exposure : register(t1);

Texture2D t_ColorLUT : register(t2);
SamplerState s_ColorLUTSampler : register(s0);

#if USE_PUSH_CONSTANTS
VK_PUSH_CONSTANT ConstantBuffer<ToneMappingConstants> g_ToneMapping : register( b0 );
#else
cbuffer c_ToneMapping : register( b0 )
{
    ToneMappingConstants g_ToneMapping;
};
#endif
// *INDENT-ON*

float3 ACESFilm( float3 x )
{
	float a = 2.51;
	float b = 0.03;
	float c = 2.43;
	float d = 0.59;
	float e = 0.14;
	return saturate( ( x * ( a * x + b ) ) / ( x * ( c * x + d ) + e ) );
}

float Luminance( float3 color )
{
	return 0.2126 * color.r + 0.7152 * color.g + 0.0722 * color.b;
}

float ReadAdaptedLuminance()
{
	// Only the PT manual draw sets this lane.
	if( g_ToneMapping.eyeAdaptationSpeedUp > 0.0 )
	{
		return g_ToneMapping.eyeAdaptationSpeedUp;
	}
	return asfloat( t_Exposure[0] );
}

float3 ConvertToLDR( float3 color )
{
	float srcLuminance = Luminance( color );

	if( srcLuminance <= 0 )
	{
		return 0;
	}

	float adaptedLuminance = ReadAdaptedLuminance();
	if( adaptedLuminance <= 0 )
	{
		adaptedLuminance = g_ToneMapping.minAdaptedLuminance;
	}

	float scaledLuminance = g_ToneMapping.exposureScale * srcLuminance / adaptedLuminance;
	float mappedLuminance = ( scaledLuminance * ( 1 + scaledLuminance * g_ToneMapping.whitePointInvSquared ) ) / ( 1 + scaledLuminance );

	return color * ( mappedLuminance / srcLuminance );
}

// Adapted from Minimal AgX by Benjamin Wrensch.
// AgX reference transform by Troy Sobotka (https://github.com/sobotka/AgX).
//
// Copyright (c) 2024 Missing Deadlines (Benjamin Wrensch)
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
float3 AgXDisplay( float3 exposed )
{
	// Rows are output channels in linear BT.709.
	const float3x3 inset = float3x3(
		0.842479062253094, 0.0784335999999992, 0.0792237451477643,
		0.0423282422610123, 0.878468636469772, 0.0791661274605434,
		0.0423756549057051, 0.0784336, 0.879142973793104 );
	const float3x3 outset = float3x3(
		1.19687900512017, -0.0980208811401368, -0.0990297440797205,
		-0.0528968517574562, 1.15190312990417, -0.0989611768448433,
		-0.0529716355144438, -0.0980434501171241, 1.15107367264116 );
	const float minEV = -12.47393;
	const float maxEV = 4.026069;
	const float3 logColor = log2( max( mul( inset, exposed ), exp2( minEV ) ) );
	const float3 x = saturate( ( logColor - minEV ) / ( maxEV - minEV ) );
	const float3 x2 = x * x;
	const float3 x4 = x2 * x2;
	const float3 contrast = 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4
	                         - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
	return saturate( mul( outset, contrast ) );
}

float3 ExposeForAgX( float3 color )
{
	color = float3(
		isfinite( color.r ) ? max( color.r, 0.0 ) : 0.0,
		isfinite( color.g ) ? max( color.g, 0.0 ) : 0.0,
		isfinite( color.b ) ? max( color.b, 0.0 ) : 0.0 );
	float adaptedLuminance = ReadAdaptedLuminance();
	if( !isfinite( adaptedLuminance ) || adaptedLuminance <= 0.0 )
	{
		adaptedLuminance = g_ToneMapping.minAdaptedLuminance;
	}
	if( !isfinite( adaptedLuminance ) || adaptedLuminance <= 0.0 )
	{
		adaptedLuminance = 0.02;
	}
	const float scale = isfinite( g_ToneMapping.exposureScale ) ? g_ToneMapping.exposureScale : 1.0;
	// At 512 in any channel the positive inset already reaches maxEV in every channel.
	return min( color * ( scale / max( adaptedLuminance, 1e-6 ) ), 512.0 );
}

float3 ApplyColorLUT( float3 color )
{
	const float size = g_ToneMapping.colorLUTTextureSize.y;

	color = saturate( color );

	float r = color.r * ( size - 1 ) + 0.5;
	float g = color.g * ( size - 1 ) + 0.5;

	float b = color.b * ( size - 1 );

	float2 uv1 = float2( ( floor( b ) + 0 ) * size + r, g ) * g_ToneMapping.colorLUTTextureSizeInv.xy;
	float2 uv2 = float2( ( floor( b ) + 1 ) * size + r, g ) * g_ToneMapping.colorLUTTextureSizeInv.xy;

	float3 c1 = t_ColorLUT.SampleLevel( s_ColorLUTSampler, uv1, 0 ).rgb;
	float3 c2 = t_ColorLUT.SampleLevel( s_ColorLUTSampler, uv2, 0 ).rgb;

	return lerp( c1, c2, frac( b ) );
}


void main(
	in float4 pos : SV_Position,
	in float2 uv : UV,
	out float4 o_rgba : SV_Target )
{
#if SOURCE_ARRAY
	float4 HdrColor = t_Source[uint3( pos.xy, g_ToneMapping.sourceSlice )];
#else
	float4 HdrColor = t_Source[pos.xy];
#endif
	o_rgba.a = HdrColor.a;

	// frameTime and the two log-luminance fields carry grading only in this pixel pass.
	const bool ptAgX = g_ToneMapping.frameTime == 2.0;
	const bool ptGrade = g_ToneMapping.frameTime > 0;
	const bool hasLut = g_ToneMapping.colorLUTTextureSize.x > 0;
	[branch]
	if( ptAgX )
	{
		o_rgba.rgb = AgXDisplay( ExposeForAgX( HdrColor.rgb ) );
	}
	else
	{
		o_rgba.rgb = ConvertToLDR( HdrColor.rgb );
		if( hasLut && !ptGrade )
		{
			o_rgba.rgb = ApplyColorLUT( o_rgba.rgb );
		}
		else
		{
			// Tonemapping curve is applied after exposure.
			o_rgba.rgb = ACESFilm( o_rgba.rgb );
		}
	}

	const float hdrGamma = 2.2;
	bool encodeDisplay = !ptAgX;
	if( ptGrade )
	{
		const float contrast = g_ToneMapping.logLuminanceScale;
		const float saturation = g_ToneMapping.logLuminanceBias;
		if( ptAgX && ( contrast != 1.0 || saturation != 1.0 ) )
		{
			// AgX already gives display codes. Grade in display-linear as with ACES.
			o_rgba.rgb = pow( o_rgba.rgb, hdrGamma );
			encodeDisplay = true;
		}
		if( contrast != 1.0 )
		{
			o_rgba.rgb = saturate( ( o_rgba.rgb - 0.5 ) * contrast + 0.5 );
		}
		if( saturation != 1.0 )
		{
			const float luminance = Luminance( o_rgba.rgb );
			o_rgba.rgb = saturate( lerp( luminance.xxx, o_rgba.rgb, saturation ) );
		}
	}

	// Gamma correction since we are not rendering to an sRGB render target.
	if( encodeDisplay )
	{
		float gamma = 1.0 / hdrGamma;
		o_rgba.r = pow( o_rgba.r, gamma );
		o_rgba.g = pow( o_rgba.g, gamma );
		o_rgba.b = pow( o_rgba.b, gamma );
	}
	if( ptGrade && hasLut )
	{
		o_rgba.rgb = ApplyColorLUT( o_rgba.rgb );
	}
}
