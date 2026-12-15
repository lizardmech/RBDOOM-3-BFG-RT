#include "../renderer/clean/NativeDeclEpoch121.h"
#include "../renderer/clean/NativeDeclBindingLinks.h"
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

#ifndef __DECLSKIN_H__
#define __DECLSKIN_H__
namespace renderer_clean { class NativeSourceProvider; }

/*
===============================================================================

	idDeclSkin

===============================================================================
*/

typedef struct
{
	const idMaterial* 		from;			// 0 == any unmatched shader
	const idMaterial* 		to;
} skinMapping_t;

class idDeclSkin : public idDecl
{
public:
	idDeclSkin();
	virtual ~idDeclSkin();
	idDeclSkin( const idDeclSkin& ) = delete;
	idDeclSkin& operator=( const idDeclSkin& ) = delete;
	virtual size_t			Size() const;
	virtual bool			SetDefaultText();
	virtual const char* 	DefaultDefinition() const;
	virtual bool			Parse( const char* text, const int textLength, bool allowBinaryVersion );
	virtual void			FreeData();

	const idMaterial* 		RemapShaderBySkin( const idMaterial* shader ) const;
	// Retained-only proofs, after noncreating parsed manager membership and
	// under the joined native read lease. They do not replace native remapping.
	uint64_t CleanLifetimeIdentity() const noexcept { return cleanLifetimeIdentity; }
	uint64_t CleanMutationVersion() const noexcept { return cleanMutationVersion; }
	bool CleanMutationComplete() const noexcept {
		return cleanLifetimeIdentity && cleanMutationVersion && !cleanMutationDepth;
	}
	bool CleanRemapReady() const noexcept { return CleanMutationComplete() && cleanRemapReady; }

	// model associations are just for the preview dialog in the editor
	const int				GetNumModelAssociations() const;
	const char* 			GetAssociatedModel( int index ) const;

private:
	friend class idDeclLocal;
	friend class idDeclManagerLocal;
	friend class renderer_clean::NativeSourceProvider;
	void WithdrawCleanBinding() const noexcept {cleanBindingLinks.Withdraw(renderer_clean::WriterCall121::SkinChanged);}
	class CleanMutationScope
	{
		idDeclSkin& skin;
		renderer_clean::NativeDeclEpoch121::Scope publicationEpoch121;
	public:
		explicit CleanMutationScope( idDeclSkin& owner ) noexcept : skin(owner) {
			skin.WithdrawCleanBinding();
			skin.cleanRemapReady = false;
			if( skin.cleanMutationVersion )
				skin.cleanMutationVersion = skin.cleanMutationVersion == UINT64_MAX ? 0 : skin.cleanMutationVersion + 1;
			if( skin.cleanMutationDepth == UINT32_MAX ) skin.cleanMutationVersion = 0;
			else ++skin.cleanMutationDepth;
		}
		~CleanMutationScope() { if( skin.cleanMutationDepth ) --skin.cleanMutationDepth; }
		CleanMutationScope( const CleanMutationScope& ) = delete;
		CleanMutationScope& operator=( const CleanMutationScope& ) = delete;
	};
	uint64_t cleanLifetimeIdentity = 0, cleanMutationVersion = 1;
	uint32_t cleanMutationDepth = 0;
	bool cleanRemapReady = false;
	idList<skinMapping_t, TAG_IDLIB_LIST_DECL>	mappings;
	idStrList				associatedModels;
	mutable renderer_clean::NativeDeclBindingLinks cleanBindingLinks;
};

#endif /* !__DECLSKIN_H__ */
