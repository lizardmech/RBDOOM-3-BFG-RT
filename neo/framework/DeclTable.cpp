/*
===========================================================================

Doom 3 BFG Edition GPL Source Code
Copyright (C) 1993-2012 id Software LLC, a ZeniMax Media company.

This file is part of the Doom 3 BFG Edition GPL Source Code ("Doom 3 BFG Edition Source Code").

Doom 3 BFG Edition Source Code is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Doom 3 BFG Edition Source Code is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Doom 3 BFG Edition Source Code.  If not, see <http://www.gnu.org/licenses/>.

In addition, the Doom 3 BFG Edition Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the Doom 3 BFG Edition Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/

#include "precompiled.h"
#pragma hdrstop

#include <climits>
#include <cmath>
#include <cstring>


/*
=================
idDeclTable::TableLookup
=================
*/
float idDeclTable::TableLookup( float index ) const
{
	float result;
	TableLookupInternal<false>( index, result );
	return result;
}

bool idDeclTable::CleanDataReady( uint64_t maxSamples ) const noexcept
{
	const int count = values.Num();
	if( !cleanDataReady || !maxSamples || count < 2 || uint64_t(count) > maxSamples ||
		values.NumAllocated() < count || !values.Ptr() ) return false;
	for( int i = 0; i < count; ++i )
		if( !std::isfinite(values[i]) ) return false;
	return std::memcmp(&values[0],&values[count - 1],sizeof(float)) == 0;
}

const char* idDeclTable::ExplainCleanDataFailure( uint64_t maxSamples, uint64_t& storedSamples ) const noexcept
{
	const int count = values.Num();
	storedSamples = count < 0 ? 0 : uint64_t( count );
	if( !cleanDataReady ) return "payload_not_completed";
	if( !maxSamples ) return "sample_capacity_unconfigured";
	if( count < 2 ) return "insufficient_stored_samples";
	if( uint64_t( count ) > maxSamples ) return "sample_capacity_exceeded";
	if( values.NumAllocated() < count || !values.Ptr() ) return "incomplete_sample_storage";
	for( int i = 0; i < count; ++i )
		if( !std::isfinite( values[i] ) ) return "nonfinite_stored_sample";
	if( std::memcmp( &values[0], &values[count - 1], sizeof( float ) ) != 0 ) return "wrap_sentinel_mismatch";
	return nullptr;
}

bool idDeclTable::CleanTableLookup( float index, uint64_t maxSamples, float& result ) const
{
	result = 0.0f;
	return CleanDataReady(maxSamples) && TableLookupInternal<true>(index,result);
}

template<bool Checked>
bool idDeclTable::TableLookupInternal( float index, float& result ) const
{
	int iIndex;
	float iFrac;

	int domain = values.Num() - 1;

	if( domain <= 1 )
	{
		result = 1.0f;
		return true;
	}

	if( clamp )
	{
		index *= ( domain - 1 );
		if( index >= domain - 1 )
		{
			if constexpr( Checked )
				if( domain - 1 < 0 || domain - 1 >= values.Num() ) return false;
			result = values[domain - 1];
			return true;
		}
		else if( index <= 0 )
		{
			if constexpr( Checked )
				if( values.Num() <= 0 ) return false;
			result = values[0];
			return true;
		}
		if constexpr( Checked )
			if( !std::isfinite(index) || double(index) < double(INT_MIN) || double(index) > double(INT_MAX) ) return false;
		iIndex = idMath::Ftoi( index );
		iFrac = index - iIndex;
	}
	else
	{
		index *= domain;
		if constexpr( Checked )
			if( !std::isfinite(index) ) return false;

		if( index < 0 )
		{
			index += domain * idMath::Ceil( -index / domain );
		}

		if constexpr( Checked )
		{
			if( !std::isfinite(index) ) return false;
			const float floored = idMath::Floor(index);
			// float(INT_MAX) rounds to 2^31; compare in double before the
			// original native conversion, without changing the lookup math.
			if( !std::isfinite(floored) || double(floored) < double(INT_MIN) || double(floored) > double(INT_MAX) ) return false;
			iIndex = idMath::Ftoi(floored);
		}
		else iIndex = idMath::Ftoi( idMath::Floor( index ) );
		iFrac = index - iIndex;
		if constexpr( Checked )
			if( domain <= 0 ) return false;
		iIndex = iIndex % domain;
	}
	if constexpr( Checked )
		if( iIndex < 0 || iIndex >= domain || iIndex >= values.Num() || !std::isfinite(iFrac) ) return false;

	if( !snap )
	{
		// we duplicated the 0 index at the end at creation time, so we
		// don't need to worry about wrapping the filter
		if constexpr( Checked )
			if( iIndex >= values.Num() - 1 ) return false;
		result = values[iIndex] * ( 1.0f - iFrac ) + values[iIndex + 1] * iFrac;
	}
	else result = values[iIndex];
	if constexpr( Checked ) return std::isfinite(result);
	return true;
}

/*
=================
idDeclTable::Size
=================
*/
size_t idDeclTable::Size() const
{
	return sizeof( idDeclTable ) + values.Allocated();
}

/*
=================
idDeclTable::FreeData
=================
*/
void idDeclTable::FreeData()
{
	cleanDataReady = false;
	snap = false;
	clamp = false;
	values.Clear();
}

/*
=================
idDeclTable::DefaultDefinition
=================
*/
const char* idDeclTable::DefaultDefinition() const
{
	return "{ { 0 } }";
}

/*
=================
idDeclTable::Parse
=================
*/
bool idDeclTable::Parse( const char* text, const int textLength, bool allowBinaryVersion )
{
	cleanDataReady = false;
	idLexer src;
	idToken token;
	float v;

	src.LoadMemory( text, textLength, GetFileName(), GetLineNum() );
	src.SetFlags( DECL_LEXER_FLAGS );
	src.SkipUntilString( "{" );

	snap = false;
	clamp = false;
	values.Clear();

	while( 1 )
	{
		if( !src.ReadToken( &token ) )
		{
			break;
		}

		if( token == "}" )
		{
			break;
		}

		if( token.Icmp( "snap" ) == 0 )
		{
			snap = true;
		}
		else if( token.Icmp( "clamp" ) == 0 )
		{
			clamp = true;
		}
		else if( token.Icmp( "{" ) == 0 )
		{

			while( 1 )
			{
				bool errorFlag;

				v = src.ParseFloat( &errorFlag );
				if( errorFlag )
				{
					// we got something non-numeric
					MakeDefault();
					cleanDataReady = false;
					return false;
				}

				values.Append( v );

				src.ReadToken( &token );
				if( token == "}" )
				{
					break;
				}
				if( token == "," )
				{
					continue;
				}
				src.Warning( "expected comma or brace" );
				MakeDefault();
				cleanDataReady = false;
				return false;
			}

		}
		else
		{
			src.Warning( "unknown token '%s'", token.c_str() );
			MakeDefault();
			cleanDataReady = false;
			return false;
		}
	}

	// copy the 0 element to the end, so lerping doesn't
	// need to worry about the wrap case
	float val = values[0];		// template bug requires this to not be in the Append()?
	values.Append( val );

	cleanDataReady = true;
	return true;
}
