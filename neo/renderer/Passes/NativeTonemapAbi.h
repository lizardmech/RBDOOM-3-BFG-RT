// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

// Deliberately limited to the scalar/vector ToneMappingConstants ABI. This is
// not a SPIR-V validator: unsupported layouts fail closed for these three native
// shaders. Numeric opcodes/decorations are from Khronos spirv.hpp (SPIR-V 1.0+).
namespace native_tonemap_abi
{
struct Contract
{
	uint32_t size;
	uint32_t offsets[16];
};

template<class T> inline Contract MakeContract()
{
	static_assert( std::is_standard_layout<T>::value, "ToneMappingConstants layout must be inspectable" );
	static_assert( sizeof( T ) == 80, "Review native tone mapping shader ABI before changing its size" );
	static_assert( sizeof( ( ( T* )nullptr )->viewOrigin ) == 8 && sizeof( ( ( T* )nullptr )->viewSize ) == 8 &&
		sizeof( ( ( T* )nullptr )->colorLUTTextureSize ) == 8 && sizeof( ( ( T* )nullptr )->colorLUTTextureSizeInv ) == 8,
		"ToneMappingConstants vector widths changed" );
	static_assert( std::is_same<decltype( ( ( T* )nullptr )->sourceSlice ), unsigned int>::value &&
		std::is_same<decltype( ( ( T* )nullptr )->viewOrigin.x ), int>::value &&
		std::is_same<decltype( ( ( T* )nullptr )->viewSize.x ), int>::value &&
		std::is_same<decltype( ( ( T* )nullptr )->colorLUTTextureSize.x ), float>::value &&
		std::is_same<decltype( ( ( T* )nullptr )->colorLUTTextureSizeInv.x ), float>::value,
		"ToneMappingConstants vector/scalar kinds changed" );
	static_assert( std::is_same<decltype( ( ( T* )nullptr )->logLuminanceScale ), float>::value &&
		std::is_same<decltype( ( ( T* )nullptr )->logLuminanceBias ), float>::value &&
		std::is_same<decltype( ( ( T* )nullptr )->histogramLowPercentile ), float>::value &&
		std::is_same<decltype( ( ( T* )nullptr )->histogramHighPercentile ), float>::value &&
		std::is_same<decltype( ( ( T* )nullptr )->eyeAdaptationSpeedUp ), float>::value &&
		std::is_same<decltype( ( ( T* )nullptr )->eyeAdaptationSpeedDown ), float>::value &&
		std::is_same<decltype( ( ( T* )nullptr )->minAdaptedLuminance ), float>::value &&
		std::is_same<decltype( ( ( T* )nullptr )->maxAdaptedLuminance ), float>::value &&
		std::is_same<decltype( ( ( T* )nullptr )->frameTime ), float>::value &&
		std::is_same<decltype( ( ( T* )nullptr )->exposureScale ), float>::value &&
		std::is_same<decltype( ( ( T* )nullptr )->whitePointInvSquared ), float>::value,
		"ToneMappingConstants float member kinds changed" );
	return { uint32_t( sizeof( T ) ), {
		uint32_t( offsetof( T, viewOrigin ) ), uint32_t( offsetof( T, viewSize ) ),
		uint32_t( offsetof( T, logLuminanceScale ) ), uint32_t( offsetof( T, logLuminanceBias ) ),
		uint32_t( offsetof( T, histogramLowPercentile ) ), uint32_t( offsetof( T, histogramHighPercentile ) ),
		uint32_t( offsetof( T, eyeAdaptationSpeedUp ) ), uint32_t( offsetof( T, eyeAdaptationSpeedDown ) ),
		uint32_t( offsetof( T, minAdaptedLuminance ) ), uint32_t( offsetof( T, maxAdaptedLuminance ) ),
		uint32_t( offsetof( T, frameTime ) ), uint32_t( offsetof( T, exposureScale ) ),
		uint32_t( offsetof( T, whitePointInvSquared ) ), uint32_t( offsetof( T, sourceSlice ) ),
		uint32_t( offsetof( T, colorLUTTextureSize ) ), uint32_t( offsetof( T, colorLUTTextureSizeInv ) ) } };
}

struct Result
{
	const char* error = nullptr;
	uint32_t members = 0;
	uint32_t size = 0;
	explicit operator bool() const { return error == nullptr; }
};

class Reader
{
public:
	std::vector<uint32_t> words;
	std::vector<size_t> definitions;

	bool Init( const void* binary, size_t bytes )
	{
		// Native DXC modules are < 20 KiB here. Bound memory and all subsequent
		// instruction scans, even for an untrusted selected blob.
		if( !binary || bytes < 20 || bytes % 4 || bytes > 1024 * 1024 ) return false;
		words.resize( bytes / 4 );
		std::memcpy( words.data(), binary, bytes ); // NVSP payload need not be aligned.
		if( words[0] != 0x07230203 || words[1] < 0x00010000 || words[1] > 0x00010600 ||
			( words[1] & 0xff ) || words[4] != 0 || words[3] < 2 || words[3] > words.size() ) return false;
		definitions.resize( words[3], 0 );
		for( size_t p = 5; p < words.size(); )
		{
			const uint32_t count = words[p] >> 16, op = words[p] & 0xffff;
			if( !count || count > words.size() - p ) return false;
			uint32_t id = 0;
			if( op == 21 || op == 22 || op == 23 || op == 30 || op == 32 )
			{
				if( ( op == 21 && count != 4 ) || ( op == 22 && count != 3 ) ||
					( op == 23 && count != 4 ) || ( op == 30 && count < 2 ) ||
					( op == 32 && count != 4 ) ) return false;
				id = words[p + 1];
			}
			if( op == 59 )
			{
				if( count != 4 && count != 5 ) return false;
				id = words[p + 2];
				if( !ValidId( words[p + 1] ) ) return false;
			}
			if( id )
			{
				if( !ValidId( id ) || definitions[id] ) return false;
				definitions[id] = p;
			}
			else if( op == 21 || op == 22 || op == 23 || op == 30 || op == 32 || op == 59 ) return false;
			if( op == 71 && ( count < 3 || !ValidId( words[p + 1] ) ) ) return false;
			if( op == 72 && ( count < 4 || !ValidId( words[p + 1] ) ) ) return false;
			p += count;
		}
		return true;
	}

	bool ValidId( uint32_t id ) const { return id && id < definitions.size(); }
	size_t Definition( uint32_t id, uint32_t op ) const
	{
		if( !ValidId( id ) ) return 0;
		const size_t p = definitions[id];
		return p && ( words[p] & 0xffff ) == op ? p : 0;
	}

	bool Decoration( uint32_t id, uint32_t decoration, uint32_t& value, bool& found, int member = -1 ) const
	{
		found = false;
		for( size_t p = 5; p < words.size(); p += words[p] >> 16 )
		{
			const uint32_t count = words[p] >> 16, op = words[p] & 0xffff;
			if( member < 0 && op == 71 && words[p + 1] == id && words[p + 2] == decoration )
			{
				if( found || count != ( decoration == 2 ? 3u : 4u ) ) return false;
				value = decoration == 2 ? 1 : words[p + 3];
				found = true;
			}
			if( member >= 0 && op == 72 && words[p + 1] == id &&
				words[p + 2] == uint32_t( member ) && words[p + 3] == decoration )
			{
				if( found || count != 5 ) return false;
				value = words[p + 4];
				found = true;
			}
		}
		return true;
	}

	bool MemberIndices( uint32_t id, uint32_t members ) const
	{
		for( size_t p = 5; p < words.size(); p += words[p] >> 16 )
		{
			if( ( words[p] & 0xffff ) == 72 && words[p + 1] == id && words[p + 2] >= members ) return false;
		}
		return true;
	}

	// Kind 1 = uint32, 2 = float32, 3 = uint32x2, 4 = float32x2.
	uint32_t Kind( uint32_t id ) const
	{
		size_t p = Definition( id, 21 );
		if( p ) return words[p + 2] == 32 && words[p + 3] == 0 ? 1u : 0u;
		p = Definition( id, 22 );
		if( p ) return words[p + 2] == 32 ? 2u : 0u;
		p = Definition( id, 23 );
		if( !p || words[p + 3] != 2 ) return 0;
		const uint32_t component = words[p + 2];
		const size_t scalarInt = Definition( component, 21 ), scalarFloat = Definition( component, 22 );
		if( scalarInt && words[scalarInt + 2] == 32 && words[scalarInt + 3] == 0 ) return 3;
		if( scalarFloat && words[scalarFloat + 2] == 32 ) return 4;
		return 0;
	}
};

inline Result Validate( const void* binary, size_t bytes, bool pushConstants, const Contract& contract )
{
	Reader r;
	Result result;
	if( !r.Init( binary, bytes ) ) { result.error = "malformed or unsupported SPIR-V envelope"; return result; }
	uint32_t target = 0, candidates = 0, pushBlocks = 0;
	for( size_t p = 5; p < r.words.size(); p += r.words[p] >> 16 )
	{
		if( ( r.words[p] & 0xffff ) != 59 ) continue; // OpVariable
		const uint32_t storage = r.words[p + 3], variable = r.words[p + 2];
		if( storage == 9 ) ++pushBlocks;
		bool selected = storage == 9 && pushConstants;
		if( storage == 2 && !pushConstants ) // Uniform, native b0 shifted to 256.
		{
			uint32_t binding = 0, set = 0;
			bool hasBinding = false, hasSet = false;
			if( !r.Decoration( variable, 33, binding, hasBinding ) || !r.Decoration( variable, 34, set, hasSet ) )
			{ result.error = "invalid uniform descriptor decorations"; return result; }
			selected = hasBinding && hasSet && binding == 256 && set == 0;
		}
		if( !selected ) continue;
		++candidates;
		const size_t pointer = r.Definition( r.words[p + 1], 32 );
		if( !pointer || r.words[pointer + 2] != storage )
		{ result.error = "invalid tone mapping buffer pointer"; return result; }
		target = r.words[pointer + 3];
	}
	if( candidates != 1 || pushBlocks != ( pushConstants ? 1u : 0u ) )
	{ result.error = "missing or ambiguous tone mapping buffer"; return result; }
	uint32_t block = 0;
	bool found = false;
	if( !r.Decoration( target, 2, block, found ) || !found )
	{ result.error = "tone mapping buffer is not a direct Block"; return result; }
	if( !pushConstants )
	{
		const size_t wrapper = r.Definition( target, 30 );
		uint32_t offset = 0;
		if( !wrapper || ( r.words[wrapper] >> 16 ) != 3 || !r.MemberIndices( target, 1 ) ||
			!r.Decoration( target, 35, offset, found, 0 ) || !found || offset != 0 )
		{ result.error = "unsupported tone mapping uniform wrapper"; return result; }
		target = r.words[wrapper + 2];
	}
	const size_t structure = r.Definition( target, 30 );
	if( !structure ) { result.error = "tone mapping buffer is not a struct"; return result; }
	result.members = ( r.words[structure] >> 16 ) - 2;
	if( result.members > 128 ) { result.error = "tone mapping member count exceeds audit bound"; return result; }
	if( !r.MemberIndices( target, result.members ) )
	{ result.error = "tone mapping member decoration index exceeds struct"; return result; }
	bool matches = result.members == 16;
	for( uint32_t member = 0; member < result.members; ++member )
	{
		uint32_t offset = 0;
		const uint32_t kind = r.Kind( r.words[structure + 2 + member] );
		if( !kind || !r.Decoration( target, 35, offset, found, int( member ) ) || !found || offset > 1024 * 1024 )
		{ result.error = "unsupported tone mapping member type or offset"; return result; }
		const uint32_t extent = offset + ( kind >= 3 ? 8u : 4u );
		if( extent > result.size ) result.size = extent;
		const uint32_t expectedKind = member < 2 ? 3u : ( member == 13 ? 1u : ( member >= 14 ? 4u : 2u ) );
		if( member >= 16 || kind != expectedKind || offset != contract.offsets[member] ) matches = false;
	}
	if( !matches || result.size != contract.size ) result.error = "tone mapping member types/offsets/extent differ from native C++ ABI";
	return result;
}
} // namespace native_tonemap_abi
