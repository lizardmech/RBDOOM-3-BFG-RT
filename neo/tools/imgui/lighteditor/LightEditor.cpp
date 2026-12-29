/*
===========================================================================

Doom 3 GPL Source Code
Copyright (C) 1999-2011 id Software LLC, a ZeniMax Media company.
Copyright (C) 2015 Daniel Gibson
Copyright (C) 2020-2023 Robert Beckebans

This file is part of the Doom 3 GPL Source Code ("Doom 3 Source Code").

Doom 3 Source Code is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Doom 3 Source Code is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Doom 3 Source Code.  If not, see <http://www.gnu.org/licenses/>.

In addition, the Doom 3 Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the Doom 3 Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/

#include "precompiled.h"
#pragma hdrstop

#include "LightEditor.h"

#include "../imgui/BFGimgui.h"

#include "renderer/Material.h"
#include "renderer/Image.h"

namespace ImGuiTools
{

void LightInfo::Defaults()
{
	lightType = LIGHT_POINT;

	strTexture = "";
	equalRadius = true;
	explicitStartEnd = false;
	lightStart.Zero();
	lightEnd.Zero();
	lightUp.Zero();
	lightRight.Zero();
	lightTarget.Zero();
	lightCenter.Zero();
	color[0] = color[1] = color[2] = 1.0f;

	lightRadius.Zero();
	castShadows = true;
	skipSpecular = false;
	hasCenter = false;
	lightStyle = -1;

	hasLightOrigin = false;
	angles.Zero();
	scale.Set( 1, 1, 1 );
}


void LightInfo::DefaultPoint()
{
	idVec3 oldColor = color;
	bool oldHasLightOrigin = hasLightOrigin;
	Defaults();
	color = oldColor;
	hasLightOrigin = oldHasLightOrigin;

	lightType = LIGHT_POINT;
	lightRadius[0] = lightRadius[1] = lightRadius[2] = 300;
	equalRadius = true;
}

void LightInfo::DefaultProjected()
{
	idVec3 oldColor = color;
	bool oldHasLightOrigin = hasLightOrigin;
	Defaults();
	color = oldColor;
	hasLightOrigin = oldHasLightOrigin;

	lightType = LIGHT_SPOT;
	lightTarget[2] = -256;
	lightUp[1] = -128;
	lightRight[0] = -128;
}

void LightInfo::DefaultSun()
{
	idVec3 oldColor = color;
	bool oldHasLightOrigin = hasLightOrigin;
	Defaults();
	color = oldColor;
	hasLightOrigin = oldHasLightOrigin;

	lightType = LIGHT_SUN;
	lightCenter.Set( 4, 4, 32 );
	lightRadius[0] = lightRadius[1] = 2048;
	lightRadius[2] = 1024;
	equalRadius = false;
}

void LightInfo::FromDict( const idDict* e )
{
	if( e->GetVector( "light_origin", "", origin ) )
	{
		hasLightOrigin = true;
	}
	else
	{
		e->GetVector( "origin", "", origin );
	}

	lightRadius.Zero();
	lightTarget.Zero();
	lightRight.Zero();
	lightUp.Zero();
	lightStart.Zero();
	lightEnd.Zero();
	lightCenter.Zero();

	castShadows = !e->GetBool( "noshadows" );
	skipSpecular = e->GetBool( "nospecular" );

	strTexture = e->GetString( "texture" );

	bool isParallel = e->GetBool( "parallel" );

	if( !e->GetVector( "_color", "", color ) )
	{
		// NOTE: like the game, imgui uses color values between 0.0 and 1.0
		//       even though it displays them as 0 to 255
		color[0] = color[1] = color[2] = 1.0f;
	}

	if( e->GetVector( "light_right", "", lightRight ) )
	{
		// projected light
		lightType = LIGHT_SPOT;
		e->GetVector( "light_target", "", lightTarget );
		e->GetVector( "light_up", "", lightUp );
		if( e->GetVector( "light_start", "", lightStart ) )
		{
			// explicit start and end points
			explicitStartEnd = true;
			if( !e->GetVector( "light_end", "", lightEnd ) )
			{
				// no end, use target
				lightEnd = lightTarget;
			}
		}
		else
		{
			explicitStartEnd = false;

			// create a start a quarter of the way to the target
			lightStart = lightTarget * 0.25;
			lightEnd = lightTarget;
		}
	}
	else
	{
		lightType = isParallel ? LIGHT_SUN : LIGHT_POINT;

		if( e->GetVector( "light_radius", "", lightRadius ) )
		{
			equalRadius = ( lightRadius.x == lightRadius.y && lightRadius.x == lightRadius.z );
		}
		else
		{
			float radius = e->GetFloat( "light" );
			if( radius == 0 )
			{
				radius = 300;
			}
			lightRadius[0] = lightRadius[1] = lightRadius[2] = radius;
			equalRadius = true;
		}

		if( e->GetVector( "light_center", "", lightCenter ) )
		{
			hasCenter = true;
		}
	}

	// RB: Quake 1 light styles
	lightStyle = e->GetInt( "style", -1 );

	// get the rotation matrix in either full form, or single angle form
	idMat3 axis;

	if( !e->GetMatrix( "light_rotation", "1 0 0 0 1 0 0 0 1", axis ) )
	{
		if( !e->GetMatrix( "rotation", "1 0 0 0 1 0 0 0 1", axis ) )
		{
			// RB: TrenchBroom interop
			// support "angles" like in Quake 3

			if( e->GetAngles( "angles", "0 0 0", angles ) )
			{
				angles[ 0 ] = idMath::AngleNormalize360( angles[ 0 ] );
				angles[ 1 ] = idMath::AngleNormalize360( angles[ 1 ] );
				angles[ 2 ] = idMath::AngleNormalize360( angles[ 2 ] );

				axis = angles.ToMat3();
			}
			else
			{
				e->GetFloat( "angle", "0", angles[ 1 ] );

				angles[ 0 ] = 0;
				angles[ 1 ] = idMath::AngleNormalize360( angles[ 1 ] );
				angles[ 2 ] = 0;

				axis = angles.ToMat3();
			}
		}
	}

	// fix degenerate identity matrices
	axis[0].FixDegenerateNormal();
	axis[1].FixDegenerateNormal();
	axis[2].FixDegenerateNormal();

	angles = axis.ToAngles();
	scale.Set( 1, 1, 1 );
}

// the returned idDict is supposed to be used by idGameEdit::EntityChangeSpawnArgs()
// and thus will contain pairs with value "" if the key should be removed from entity
void LightInfo::ToDict( idDict* e )
{
	if( hasLightOrigin )
	{
		e->SetVector( "light_origin", origin );
	}
	else
	{
		e->SetVector( "origin", origin );
	}

	// idGameEdit::EntityChangeSpawnArgs() will delete key/value from entity,
	// if value is "" => use DELETE_VAL for readability
	static const char* DELETE_VAL = "";

	e->Set( "light", DELETE_VAL ); // we always use "light_radius" instead

	e->Set( "noshadows", ( !castShadows ) ? "1" : "0" );
	e->Set( "nospecular", ( skipSpecular ) ? "1" : "0" );

	if( strTexture.Length() > 0 )
	{
		e->Set( "texture", strTexture );
	}
	else
	{
		e->Set( "texture", DELETE_VAL );
	}

	// NOTE: e->SetVector() uses precision of 2, not enough for color
	e->Set( "_color", color.ToString( 4 ) );

	if( lightType == LIGHT_POINT || lightType == LIGHT_SUN )
	{
		if( !equalRadius )
		{
			e->SetVector( "light_radius", lightRadius );
		}
		else
		{
			idVec3 tmp( lightRadius[0] ); // x, y and z have the same value
			e->SetVector( "light_radius", tmp );
		}

		if( hasCenter )
		{
			e->SetVector( "light_center", lightCenter );
		}
		else
		{
			e->Set( "light_center", DELETE_VAL );
		}

		e->Set( "parallel", ( lightType == LIGHT_SUN ) ? "1" : DELETE_VAL );

		// get rid of all the projected light specific stuff
		e->Set( "light_target", DELETE_VAL );
		e->Set( "light_up", DELETE_VAL );
		e->Set( "light_right", DELETE_VAL );
		e->Set( "light_start", DELETE_VAL );
		e->Set( "light_end", DELETE_VAL );
	}
	else
	{
		e->SetVector( "light_target", lightTarget );
		e->SetVector( "light_up", lightUp );
		e->SetVector( "light_right", lightRight );
		if( explicitStartEnd )
		{
			e->SetVector( "light_start", lightStart );
			e->SetVector( "light_end", lightEnd );
		}
		else
		{
			e->Set( "light_start", DELETE_VAL );
			e->Set( "light_end", DELETE_VAL );
		}

		// get rid of the pointlight specific stuff
		e->Set( "light_radius", DELETE_VAL );
		e->Set( "light_center", DELETE_VAL );
		e->Set( "parallel", DELETE_VAL );
	}

	// RB: Quake 1 light styles
	if( lightStyle != -1 && lightType != LIGHT_SUN )
	{
		e->SetInt( "style", lightStyle );
	}
	else
	{
		e->Set( "style", DELETE_VAL );
	}

	e->Set( "rotation", DELETE_VAL );
	e->Set( "light_rotation", DELETE_VAL );

	if( hasLightOrigin )
	{
		e->SetAngles( "light_angles", angles );
	}
	else
	{
		if( angles.yaw != 0.0f || angles.pitch != 0.0f || angles.roll != 0.0f )
		{
			e->SetAngles( "angles", angles );
		}
		else
		{
			e->Set( "angles", DELETE_VAL );
		}
	}
}

LightInfo::LightInfo()
{
	Defaults();
}


// ########### LightEditor #############

LightEditor& LightEditor::Instance()
{
	static LightEditor instance;
	return instance;
}


// static
void LightEditor::ReInit( const idDict* dict, idEntity* light )
{
	Instance().Init( dict, light );
}

void LightEditor::Init( const idDict* dict, idEntity* light )
{
	Reset();

	if( textureNames.Num() == 0 )
	{
		LoadLightTextures();
	}

	if( styleNames.Num() == 0 )
	{
		LoadLightStyles();
	}

	if( dict )
	{
		original.FromDict( dict );
		cur.FromDict( dict );

		gameEdit->EntityGetOrigin( light, entityPos );

		const char* name = dict->GetString( "name", NULL );
		if( name )
		{
			entityName = name;
			//title.Format( "Light Editor: %s at (%s)", name, entityPos.ToString() );
		}
		else
		{
			//idassert( 0 && "LightEditor::Init(): Given entity has no 'name' property?!" );
			entityName = gameEdit->GetUniqueEntityName( "light" );

			//title.Format( "Light Editor: <unnamed> light at (%s)", entityPos.ToString() );
		}

		title = "Light Editor";

		currentTextureIndex = 0;
		currentTexture = NULL;
		if( original.strTexture.Length() > 0 )
		{
			const char* curTex = original.strTexture.c_str();
			for( int i = 0; i < textureNames.Num(); ++i )
			{
				if( textureNames[i] == curTex )
				{
					currentTextureIndex = i + 1; // remember, 0 is "<No Texture>"
					LoadCurrentTexture();
					break;
				}
			}
		}

		// RB: light styles
		if( original.lightStyle >= 0 )
		{
			currentStyleIndex = original.lightStyle + 1;
		}
	}

	this->lightEntity = light;
	ptAvailable = dict && light && renderer_clean::ReadPtFixture( light, ptEdit, true );
	ptEditing = ptAvailable;
}

void LightEditor::Reset()
{
	LeavePtFixture();
	ptAvailable = false;
	title = "Light Editor: no Light selected!";
	entityPos.x = idMath::INFINITUM;
	entityPos.y = idMath::INFINITUM;
	entityPos.z = idMath::INFINITUM;

	original.Defaults();
	cur.Defaults();

	lightEntity = NULL;
	currentTextureIndex = 0;
	currentTexture = NULL;
	currentTextureMaterial = NULL;
	currentStyleIndex = 0;

	mCurrentGizmoOperation = ImGuizmo::TRANSLATE;
	mCurrentGizmoMode = ImGuizmo::WORLD;

	useSnap = false;
	//snap = { 1.f, 1.f, 1.f };
	//bounds[] = { -0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f };
	//boundsSnap[] = { 0.1f, 0.1f, 0.1f };
	boundSizing = false;
	boundSizingSnap = false;

	shortcutSaveMapEnabled = true;
	shortcutDuplicateLightEnabled = true;
}

namespace
{
class idSort_textureNames : public idSort_Quick< idStr, idSort_textureNames >
{
public:
	int Compare( const idStr& a, const idStr& b ) const
	{
		return a.Icmp( b );
	}
};
} //anon. namespace

void LightEditor::LoadLightTextures()
{
	textureNames.Clear();

	int count = declManager->GetNumDecls( DECL_MATERIAL );

	for( int i = 0; i < count; i++ )
	{
		// just get the name of the light material
		const idMaterial* mat = declManager->MaterialByIndex( i, false );

		idStr matName = mat->GetName();
		matName.ToLower();

		if( matName.Icmpn( "lights/", strlen( "lights/" ) ) == 0 || matName.Icmpn( "fogs/", strlen( "fogs/" ) ) == 0 )
		{
			// actually load the material
			const idMaterial* material = declManager->FindMaterial( matName, false );
			if( material != NULL )
			{
				// check if the material has textures or is just a leftover from the development
				idImage* editorImage = mat->GetLightEditorImage();
				if( !editorImage->IsLoaded() )
				{
					editorImage->DeferredLoadImage();
				}

				if( !editorImage->IsDefaulted() )
				{
					textureNames.Append( matName );
				}
			}
		}
	}

	textureNames.SortWithTemplate( idSort_textureNames() );
}

// static
bool LightEditor::TextureItemsGetter( void* data, int idx, const char** outText )
{
	LightEditor* self = static_cast<LightEditor*>( data );
	if( idx == 0 )
	{
		*outText = "<No Texture>";
		return true;
	}

	// as index 0 has special purpose, the "real" index is one less
	--idx;

	if( idx < 0 || idx >= self->textureNames.Num() )
	{
		*outText = "<Invalid Index!>";
		return false;
	}

	*outText = self->textureNames[idx].c_str();

	return true;
}

void LightEditor::LoadCurrentTexture()
{
	currentTexture = NULL;

	if( currentTextureIndex > 0 && cur.strTexture.Length() > 0 )
	{
		const idMaterial* mat = declManager->FindMaterial( cur.strTexture, false );
		if( mat != NULL )
		{
			currentTexture = mat->GetLightEditorImage();
			if( currentTexture )
			{
				// RB: create extra 2D material of the image for UI rendering

				// HACK that deserves being called a hack
				idStr uiName( "lighteditor/" );
				uiName += currentTexture->GetName();

				currentTextureMaterial = declManager->FindMaterial( uiName, true );
			}
		}
	}
}

void LightEditor::LoadLightStyles()
{
	styleNames.Clear();

	const idDeclEntityDef* decl = static_cast<const idDeclEntityDef*>( declManager->FindType( DECL_ENTITYDEF, "light", false ) );
	if( decl == NULL )
	{
		return;
	}

	int numStyles = decl->dict.GetInt( "num_styles", "0" );
	if( numStyles > 0 )
	{
		for( int i = 0; i < numStyles; i++ )
		{
			idStr style = decl->dict.GetString( va( "light_style%d", i ) );
			styleNames.Append( style );
		}
	}
	else
	{
		// RB: it's not defined in entityDef light so use predefined Quake 1 table
		for( int i = 0; i < 12; i++ )
		{
			idStr style( predef_lightstylesinfo[ i ] );
			styleNames.Append( style );
		}
	}
}

// static
bool LightEditor::StyleItemsGetter( void* data, int idx, const char** outText )
{
	LightEditor* self = static_cast<LightEditor*>( data );
	if( idx == 0 )
	{
		*outText = "<No Lightstyle>";
		return true;
	}

	// as index 0 has special purpose, the "real" index is one less
	--idx;

	if( idx < 0 || idx >= self->styleNames.Num() )
	{
		*outText = "<Invalid Index!>";
		return false;
	}

	*outText = self->styleNames[idx].c_str();

	return true;
}

void LightEditor::TempApplyChanges()
{
	if( lightEntity != NULL )
	{
		idDict d;
		cur.ToDict( &d );

		gameEdit->EntityChangeSpawnArgs( lightEntity, &d );
		gameEdit->EntityUpdateChangeableSpawnArgs( lightEntity, NULL );
	}
}

void LightEditor::SaveChanges( bool saveMap )
{
	idDict d;
	cur.ToDict( &d );
	if( entityName[0] != '\0' )
	{
		gameEdit->MapCopyDictToEntity( entityName, &d );
	}
	else if( entityPos.x != idMath::INFINITUM )
	{
		entityName = gameEdit->GetUniqueEntityName( "light" );
		d.Set( "name", entityName );

		// RB: this is really HACKY
		gameEdit->MapCopyDictToEntityAtOrigin( entityPos, &d );
	}

	original = cur;

	if( saveMap )
	{
		gameEdit->MapSave();
	}
}

void LightEditor::CancelChanges()
{
	if( lightEntity != NULL )
	{
		idDict d;
		original.ToDict( &d );

		gameEdit->EntityChangeSpawnArgs( lightEntity, &d );
		gameEdit->EntityUpdateChangeableSpawnArgs( lightEntity, NULL );
	}
}

void LightEditor::DuplicateLight()
{
	if( lightEntity != NULL )
	{
		// store current light properties to game idMapFile
		SaveChanges( false );

		// spawn the new light
		idDict d;
		cur.ToDict( &d );
		d.DeleteEmptyKeys();

		entityName = gameEdit->GetUniqueEntityName( "light" );
		d.Set( "name", entityName );
		d.Set( "classname", "light" );

		idEntity* light = NULL;
		gameEdit->SpawnEntityDef( d, &light );

		if( light )
		{
			gameEdit->MapAddEntity( &d );
			gameEdit->ClearEntitySelection();
			gameEdit->AddSelectedEntity( light );

			Init( &d, light );
		}
	}
}

// a kinda ugly hack to get a float* (as used by imgui) from idVec3
static float* vecToArr( idVec3& v )
{
	return &v.x;
}



// Inverse of the PT primary ray: viewaxis rows are forward, left and up.
// Draw in the unjittered game viewport, independent of the native light gizmo.
static void DrawPtGuide( const renderView_t& view, const idVec3 points[6],
						 const renderer_clean::PtFixtureEdit& edit, uint64_t clips )
{
	if( !( view.fov_x > 0 && view.fov_x < 179 && view.fov_y > 0 && view.fov_y < 179 ) )
	{
		return;
	}

	const float tx = idMath::Tan( DEG2RAD( view.fov_x ) * 0.5f );
	const float ty = idMath::Tan( DEG2RAD( view.fov_y ) * 0.5f );
	ImGuiViewport* viewport = ImGui::GetMainViewport();
	ImDrawList* draw = ImGui::GetBackgroundDrawList( viewport );
	auto project = [&]( const idVec3& p, float z )
	{
		return ImVec2( viewport->Pos.x + viewport->Size.x * ( 0.5f - 0.5f * ( p * view.viewaxis[1] ) / ( z * tx ) ),
					   viewport->Pos.y + viewport->Size.y * ( 0.5f - 0.5f * ( p * view.viewaxis[2] ) / ( z * ty ) ) );
	};

	auto line = [&]( const idVec3& first, const idVec3& last, ImU32 color, bool tip = false )
	{
		idVec3 a = first - view.vieworg;
		idVec3 b = last - view.vieworg;
		float za = a * view.viewaxis[0];
		float zb = b * view.viewaxis[0];
		// Clip crossing segments before the perspective divide.
		const float minZ = 0.1f;
		if( za < minZ && zb < minZ )
		{
			return;
		}
		if( za < minZ )
		{
			a += ( b - a ) * ( ( minZ - za ) / ( zb - za ) );
			za = minZ;
		}
		if( zb < minZ )
		{
			b += ( a - b ) * ( ( minZ - zb ) / ( za - zb ) );
			zb = minZ;
		}
		const ImVec2 start = project( a, za );
		const ImVec2 end = project( b, zb );
		draw->AddLine( start, end, color, 2.0f );
		if( tip && zb > minZ )
		{
			draw->AddCircleFilled( end, 3.0f, color );
		}
	};

	const idVec3 u = ( points[1] - points[0] ) / edit.width;
	const idVec3 v = ( points[3] - points[0] ) / edit.Height();
	for( int i = 0; i < edit.Count(); ++i )
	{
		const idVec3 delta = u * edit.X( i ) + v * edit.Y( i );
		const ImU32 color = ( clips & ( uint64_t( 1 ) << i ) ) ? IM_COL32( 255, 45, 45, 255 ) : IM_COL32( 62, 224, 255, 255 );
		if( edit.Disc() )
		{
			const float radius = .5f * edit.width;
			const idVec3 center = points[4] + delta;
			idVec3 first = center + u * radius;
			for( int j = 1; j <= 48; ++j )
			{
				const float a = j * ( idMath::TWO_PI / 48.f );
				const idVec3 next = center + ( u * idMath::Cos( a ) + v * idMath::Sin( a ) ) * radius;
				line( first, next, color );
				first = next;
			}
		}
		else for( int j = 0; j < 4; ++j )
			line( points[j] + delta, points[( j + 1 ) % 4] + delta, color );
		line( points[4] + delta, points[5] + delta, IM_COL32( 255, 179, 42, 255 ), true );
	}
}

static void PtBeamPlot( const renderer_clean::PtBeam& beam, float degrees )
{
	using renderer_clean::PtBeam;
	const ImVec2 pos = ImGui::GetCursorScreenPos();
	const float w = ImGui::GetContentRegionAvail().x;
	if( w <= 8.f ) return;
	const float h = ImGui::GetTextLineHeight() * 4.f;
	ImGui::Dummy( ImVec2( w, h ) );
	ImDrawList* draw = ImGui::GetWindowDrawList();
	draw->AddRectFilled( pos, ImVec2( pos.x + w, pos.y + h ), ImGui::GetColorU32( ImGuiCol_FrameBg ), 3 );
	auto point = [&]( float angle, float value ) {
		return ImVec2( pos.x + 4 + ( w - 8 ) * ( .5f + angle / 180.f ), pos.y + 4 + ( h - 8 ) * ( 1 - value ) );
	};
	auto guide = [&]( float full, float value, ImU32 color ) {
		draw->AddLine( point( -90, value ), point( 90, value ), IM_COL32( 190, 200, 210, 60 ) );
		for( int side = -1; side <= 1; side += 2 )
		{
			const float a = side * full * .5f;
			draw->AddLine( point( a, value ), point( a, 0 ), color );
			draw->AddCircleFilled( point( a, value ), 3, color );
		}
	};
	auto intensity = [&]( float a ) { return float( beam.Relative( std::cos( 2 * PtBeam::Rad * a ) ) ); };
	for( int i = -180; i <= 180; ++i )
	{
		const float a = .5f * i;
		draw->PathLineTo( point( a, intensity( a ) ) );
	}
	draw->PathStroke( IM_COL32( 230, 239, 245, 255 ), 0, 1.6f );
	guide( degrees, .5f, IM_COL32( 255, 194, 74, 255 ) );
	guide( beam.Field(), .1f, IM_COL32( 65, 211, 246, 255 ) );
	if( ImGui::IsItemHovered() )
	{
		const float a = idMath::ClampFloat( -90, 90, 180.f * ( ImGui::GetMousePos().x - pos.x - 4 ) / ( w - 8 ) - 90.f );
		ImGui::SetTooltip( "%.1f deg off axis   %.1f%% of peak before recess", std::abs( a ), 100.f * intensity( a ) );
	}
}

// The editor writes only the selected override's local offset or aim. Never
// feed a PT drag through the native light editor's spawnarg apply/cancel path.
static bool PtPlacementGizmo( renderer_clean::PtFixtureEdit& edit, const idVec3& origin,
							  const idMat3& basis, bool rotate, bool local )
{
	viewDef_t view{};
	auto* vp = ImGui::GetMainViewport();
	idMat3 inverse = basis;
	if( !gameEdit->PlayerGetRenderView( view.renderView ) || vp->Size.x < 1 || vp->Size.y < 1 ||
		!inverse.InverseSelf() || !( view.renderView.fov_x > 0 && view.renderView.fov_x < 179 &&
		view.renderView.fov_y > 0 && view.renderView.fov_y < 179 ) )
		return false;
	view.viewport.x1 = view.viewport.y1 = 0;
	view.viewport.x2 = int( vp->Size.x ) - 1;
	view.viewport.y2 = int( vp->Size.y ) - 1;
	R_SetupViewMatrix( &view );
	R_SetupProjectionMatrix( &view, false );
	const idMat3 world = idAngles( edit.angles[0], edit.angles[1], edit.angles[2] ).ToMat3() * basis;
	const idVec3 center = origin + idVec3( edit.offset[0], edit.offset[1], edit.offset[2] ) * basis;
	idMat4 m = idMat4( world, center ).Transpose();
	// BFGimguiImpl's BeginFrame supplies the full-screen, no-input gizmo drawlist.
	ImGuizmo::SetID( 1271 );
	ImGuizmo::SetRect( vp->Pos.x, vp->Pos.y, vp->Size.x, vp->Size.y );
	ImGuizmo::SetOrthographic( false );
	if( !ImGuizmo::Manipulate( view.worldSpace.modelViewMatrix, view.unjitteredProjectionMatrix,
			rotate ? ImGuizmo::ROTATE : ImGuizmo::TRANSLATE, local ? ImGuizmo::LOCAL : ImGuizmo::WORLD,
			m.ToFloatPtr() ) )
		return false;
	const idMat4 result = m.Transpose();
	if( rotate )
	{
		const auto aim = ( result.ToMat3() * inverse ).ToAngles();
		for( int i = 0; i < 3; ++i ) edit.angles[i] = aim[i];
	}
	else
	{
		const auto offset = ( result.GetTranslation() - origin ) * inverse;
		for( int i = 0; i < 3; ++i ) edit.offset[i] = offset[i];
	}
	return true;
}

void LightEditor::LeavePtFixture()
{
	if( ptEditing && ImGuizmo::IsUsing() )
	{
		ImGuizmo::Enable( false );
		ImGuizmo::Enable( true );
	}
	if( ptPreview )
	{
		renderer_clean::CancelPtFixturePreview();
	}
	ptPreview = false;
	ptEditing = false;
	ptStatus = nullptr;
}

void LightEditor::ShowFinder( bool show )
{
	if( !show ) renderer_clean::ClosePtFixturePresets();
	ptFinder = show;
	if( !isShown )
	{
		SetReleaseToolMouse( ptFinder );
	}
}

void LightEditor::DrawFinder()
{
	if( !cvarSystem->GetCVarBool( "r_pt" ) )
	{
		if( ptFinder ) ShowFinder( false );
		return;
	}
	bool open = ptFinder;
	renderer_clean::DrawPtLightFinder( open );
	if( open != ptFinder ) ShowFinder( open );
}

void LightEditor::ShowIt( bool show )
{
	if( !show )
	{
		LeavePtFixture();
		SetReleaseToolMouse( ptFinder && cvarSystem->GetCVarBool( "r_pt" ) );
	}
	isShown = show;
}

void LightEditor::DrawPtFixture()
{
	if( ImGui::GetIO().KeysDown[K_ESCAPE] )
	{
		ShowIt( false );
		return;
	}
	if( ImGui::Button( "Raster controls" ) )
	{
		// Only switch tabs. Keep the selected spawn's draft and live preview.
		ptEditing = false;
		return;
	}
	ImGui::SameLine();
	const bool reset = ImGui::Button( "Reset PT to stock" );
	ImGui::SeparatorText( entityName.c_str() );
	ImGui::TextWrapped( "Raster texture: %s", cur.strTexture.Length() ? cur.strTexture.c_str() : "(default)" );
	ImGui::TextWrapped( "Save to keep changes. Closing or switching lights discards the draft." );
	renderer_clean::DrawPtJointLights( lightEntity );

	using renderer_clean::PtShape;
	renderer_clean::PtFixtureEdit edit = reset ? renderer_clean::PtFixtureEdit{} : ptEdit;
	char linked[256] = {};
	bool mute = !edit.muteLinked.empty();
	bool changed = reset;
	changed |= ImGui::Checkbox( "Disable light", &edit.disabled );
	if( edit.disabled ) ImGui::TextWrapped( "PT light off. Re-enable to restore its controls." );
	ImGui::BeginDisabled( edit.disabled );
	const bool sphereMode = !edit.IsPlanar() && !edit.IsFlashlight();
	if( ImGui::RadioButton( "Sphere", sphereMode ) && !sphereMode )
	{
		edit.shape = PtShape::Sphere;
		changed = true;
	}
	ImGui::SameLine();
	if( ImGui::RadioButton( "Rectangle", edit.IsRectangle() ) && !edit.IsRectangle() )
	{
		edit.shape = PtShape::Rectangle;
		changed = true;
	}
	ImGui::SameLine();
	ImGui::BeginDisabled( edit.pairPanel );
	if( ImGui::RadioButton( "Disc", edit.Disc() ) && !edit.Disc() )
	{
		edit.shape = PtShape::Disc;
		changed = true;
	}
	ImGui::SameLine();
	if( ImGui::RadioButton( "Flashlight", edit.IsFlashlight() ) && !edit.IsFlashlight() )
	{
		edit.shape = PtShape::Flashlight;
		changed = true;
	}
	ImGui::EndDisabled();
	if( edit.IsFlashlight() )
	{
		changed |= renderer_clean::DrawPtFixtureBeam( edit );
	}
	else if( !edit.IsPlanar() )
	{
		const ImGuiSliderFlags clamp = ImGuiSliderFlags_AlwaysClamp;
		ImGui::TextDisabled( "Ctrl+click sliders to type a value" );
		bool sphere = ImGui::DragFloat( "Sphere radius", &edit.sphereRadius, 0.125f, .25f, 64, "%.3f", clamp );
		sphere |= ImGui::DragFloat( "Intensity", &edit.sphereIntensity, .01f, 0, 64, "%.3fx", clamp );
		sphere |= ImGui::Checkbox( "Legacy radius power", &edit.sphereLegacyPower );
		ImGui::SeparatorText( "Placement" );
		ImGui::Checkbox( "Local axes", &ptLocal );
		ImGui::TextUnformatted( "Offset from analytic origin (X, Y, Z)" );
		ImGui::SetNextItemWidth( -1.0f );
		sphere |= ImGui::InputFloat3( "##sphereOffset", edit.offset, "%.5f" );
		idVec3 origin;
		idMat3 basis;
		if( !edit.disabled && renderer_clean::PtFixtureBasis( lightEntity, origin, basis, nullptr, 0, true ) )
			sphere |= PtPlacementGizmo( edit, origin, basis, false, ptLocal );
		if( sphere )
		{
			edit.shape = PtShape::Sphere;
			changed = true;
		}
		ImGui::TextWrapped( "Radius controls softness at constant power. Legacy power uses the raster light volume." );
	}
	else
	{
		if( edit.CanPair() && edit.artwork.empty() ) ImGui::TextWrapped( "Pair aligned emitting artwork to avoid duplicate illumination." );
		ImGui::SeparatorText( "Placement" );
		if( ImGui::RadioButton( "Move", !ptRotate ) ) ptRotate = false;
		ImGui::SameLine();
		if( ImGui::RadioButton( "Rotate", ptRotate ) ) ptRotate = true;
		ImGui::SameLine();
		ImGui::Checkbox( "Local axes", &ptLocal );
		const ImGuiSliderFlags clamp = ImGuiSliderFlags_AlwaysClamp;
		ImGui::TextUnformatted( "Local offset (X, Y, Z)" );
		ImGui::SetNextItemWidth( -1.0f );
		changed |= ImGui::InputFloat3( "##offset", edit.offset, "%.5f" );
		ImGui::TextUnformatted( "Aim (pitch, yaw, roll in degrees)" );
		ImGui::SetNextItemWidth( -1.0f );
		changed |= ImGui::InputFloat3( "##aim", edit.angles, "%.5f" );
		ImGui::TextDisabled( "Ctrl+click sliders to type a value" );
		changed |= ImGui::DragFloat( edit.Disc() ? "Diameter" : "Width", &edit.width, 0.25f, 0.25f, 4096, "%.2f", clamp );
		if( !edit.Disc() ) changed |= ImGui::DragFloat( "Length", &edit.length, 0.25f, 0.25f, 4096, "%.2f", clamp );
		ImGui::SeparatorText( "Array" );
		ImGui::BeginDisabled( edit.pairPanel );
		changed |= ImGui::SliderInt( "X count", &edit.countX, 1, edit.MaxAxis, "%d", clamp );
		changed |= ImGui::SliderInt( "Y count", &edit.countY, 1, edit.MaxAxis, "%d", clamp );
		if( edit.countX > 1 ) changed |= ImGui::DragFloat( "X spacing", &edit.spacingX, .25f, .25f, 4096, "%.3f", clamp );
		if( edit.countY > 1 ) changed |= ImGui::DragFloat( "Y spacing", &edit.spacingY, .25f, .25f, 4096, "%.3f", clamp );
		ImGui::EndDisabled();
		if( edit.pairPanel ) ImGui::TextWrapped( "Unpair the quad before choosing Disc or an array." );
		if( edit.Count() > 1 )
		{
			ImGui::TextDisabled( "Centred grid / centre-to-centre spacing" );
			changed |= ImGui::Checkbox( "Full intensity per light", &edit.perLight );
			ImGui::Text( "%d lights at %.3fx each", edit.Count(), edit.CellIntensity() );
		}
		ImGui::SeparatorText( "Light" );
		changed |= ImGui::DragFloat( "Recess", &edit.depth, 0.25f, 0, 1024, "%.2f", clamp );
		changed |= ImGui::DragFloat( "Intensity", &edit.intensity, 0.01f, 0, 64, "%.2fx", clamp );
		changed |= ImGui::Checkbox( "Legacy radius power", &edit.legacyPower );
		if( ImGui::IsItemHovered() )
			ImGui::SetTooltip( "Off uses a common power scale. Both modes keep scripted colour, flicker and on/off." );
		ImGui::TextDisabled( "Cyan aperture / red intersection / amber normal" );
		using renderer_clean::PtBeam;
		if( ImGui::SliderFloat( "Beam (50%)", &edit.beamDegrees, PtBeam::Narrow, PtBeam::Wide, "%.1f deg", clamp ) )
		{
			if( edit.fieldDegrees > 0 )
			{
				edit.beamDegrees = PtBeam::Tick( edit.beamDegrees );
				if( edit.fieldDegrees < PtBeam::MinField( edit.beamDegrees ) )
					edit.fieldDegrees = PtBeam::MinField( edit.beamDegrees );
			}
			changed = true;
		}
		if( ImGui::IsItemHovered() )
			ImGui::SetTooltip( "Full angle at half intensity before recess clipping. Auto field at 120 degrees is diffuse." );
		float field = edit.fieldDegrees > 0 ? edit.fieldDegrees :
			PtBeam::Evaluate( edit.beamDegrees, 0, edit.width, edit.length, 0 ).Field();
		if( ImGui::SliderFloat( "Field (10%)", &field, PtBeam::MinField( edit.beamDegrees ), PtBeam::MaxField, "%.1f deg", clamp ) )
		{
			edit.beamDegrees = PtBeam::Tick( edit.beamDegrees );
			edit.fieldDegrees = PtBeam::Tick( field );
			changed = true;
		}
		if( ImGui::IsItemHovered() )
			ImGui::SetTooltip( "Full angle at 10%% intensity. Increase for softer spill. Manual angles use half-degree steps." );
		ImGui::BeginDisabled( edit.fieldDegrees == 0 );
		if( ImGui::SmallButton( "Auto field" ) )
		{
			edit.fieldDegrees = 0;
			changed = true;
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::TextDisabled( "%s / before recess", edit.fieldDegrees > 0 ? "Manual" : "Auto" );
		changed |= ImGui::SliderFloat( "Recovery", &edit.recoveryPercent, 0.f, 100.f, "%.1f%%", clamp );
		if( ImGui::IsItemHovered() )
			ImGui::SetTooltip( "Fraction of blocked power redistributed into the exiting beam. Zero is an absorbing recess." );
		const auto beam = PtBeam::Evaluate( edit.beamDegrees, edit.recoveryPercent, edit.width, edit.length, edit.depth, edit.fieldDegrees, edit.Disc() );
		PtBeamPlot( beam, edit.beamDegrees );
		ImGui::Text( "Output %.1f%% of input   |   Peak %.2fx", 100.*beam.transmission*beam.Recovery(),
			beam.Peak()*beam.Recovery() );
		if( beam.limited ) ImGui::TextWrapped( "Recovery limited to 64x gain. Reduce recess or narrow the beam." );
		if( !edit.artwork.empty() )
		{
			ImGui::TextWrapped( "Preset linked to %d panel(s). Visible artwork stays lit.", int( edit.artwork.size() ) );
			if( ImGui::Button( "Unlink panel lighting" ) )
			{
				edit.UnlinkArtwork();
				changed = true;
			}
		}
		else if( edit.CanPair() )
		{
			ImGui::BeginDisabled( mute );
			changed |= ImGui::Checkbox( "Pair aligned emissive quad", &edit.pairPanel );
			ImGui::EndDisabled();
		}
		if( edit.pairPanel )
		{
			ImGui::TextWrapped( "Needs two matching, admitted triangles. An unmatched aperture keeps stock lighting." );
		}
		// Let active numeric fields process a click away before ImGuizmo
		// checks IsAnyItemActive, so a drag can begin on that same click.
		idVec3 origin;
		idMat3 basis;
		if( renderer_clean::PtFixtureBasis( lightEntity, origin, basis, linked, sizeof( linked ) ) )
		{
			if( *linked )
			{
				ImGui::TextWrapped( "Shares sound with %s. Its light is edited separately.", linked );
			}
			if( !edit.pairPanel && edit.artwork.empty() && ( *linked || mute ) )
			{
				if( ImGui::Checkbox( "Mute linked stock light", &mute ) )
				{
					edit.muteLinked = mute ? linked : "";
					changed = true;
				}
				if( mute ) ImGui::TextWrapped( "Save to retain the mute for %s. Its sound stays active.", edit.muteLinked.c_str() );
			}
			if( !edit.disabled ) changed |= PtPlacementGizmo( edit, origin, basis, ptRotate, ptLocal );
		}
	}

	ImGui::EndDisabled();
	if( changed )
	{
		if( !edit.IsPlanar() || edit.countX != ptEdit.countX || edit.countY != ptEdit.countY )
			edit.UnlinkArtwork();
		if( renderer_clean::PreviewPtFixture( lightEntity, edit ) )
		{
			ptEdit = edit;
			ptPreview = true;
			ptStatus = nullptr;
		}
		else
		{
			ptStatus = mute ? "Check values and link. Only a stock companion can be muted." :
				"Preview rejected. Check the light and values.";
		}
	}

	ImGui::Spacing();
	const auto feedback = renderer_clean::PtFixturePreviewState();
	const auto state = feedback.state;
	const bool ready = state == renderer_clean::PtPreviewState::Captured;
	if( ptPreview )
	{
		ImGui::TextWrapped( "%s", ready ? "Preview captured" :
			state == renderer_clean::PtPreviewState::Pending ? "Waiting for PT capture" :
			feedback.reason );
		if( ready && ptEdit.HasOverride() )
		{
			if( feedback.submitted )
			{
				ImGui::Text( "Submitted light peak %.4g", feedback.submittedPeak );
				if( !ptEdit.disabled && ptEdit.IsPlanar() && !ptEdit.muteLinked.empty() ) ImGui::TextWrapped( "%s", feedback.muted ?
					"Linked stock light muted. Ready to save." : "Linked light unavailable for isolation." );
			}
			else ImGui::TextDisabled( "Waiting for renderer submission" );
			if( !feedback.inPortal ) ImGui::TextWrapped( "Outside current portal eligibility." );
			if( feedback.soundDriven )
				ImGui::TextWrapped( "%s", feedback.hasSound ? "Sound-driven animation" : "Sound-driven light has no emitter." );
			if( feedback.fixedPeak > 0 )
				ImGui::Text( "Input peak %.4g   |   Legacy gain %.2fx", feedback.fixedPeak, feedback.legacyPeak / feedback.fixedPeak );
			else
				ImGui::TextWrapped( "Native light output is zero this frame." );
		}
	}
	ImGui::BeginDisabled( !ptPreview || !renderer_clean::PtFixtureReadyToSave( ptEdit, feedback ) );
	if( ImGui::Button( ptEdit.HasOverride() ? "Save PT override" : "Save reset to stock" ) )
	{
		if( renderer_clean::SavePtFixture( lightEntity, ptEdit ) )
		{
			renderer_clean::CancelPtFixturePreview();
			ptPreview = false;
			ptStatus = ptEdit.HasOverride() ? "PT override saved" : "Stock lighting restored";
		}
		else
		{
			ptStatus = "Save failed. Changes remain in preview.";
		}
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled( !ptPreview );
	if( ImGui::Button( "Discard" ) )
	{
		renderer_clean::CancelPtFixturePreview();
		ptPreview = false;
		ptStatus = nullptr;
		ptAvailable = renderer_clean::ReadPtFixture( lightEntity, ptEdit );
		ptEditing = ptAvailable;
	}
	ImGui::EndDisabled();
	if( ptStatus )
	{
		ImGui::TextWrapped( "%s", ptStatus );
	}

	idVec3 points[6];
	renderView_t view;
	uint64_t clips = 0;
	if( ptEditing && !ptEdit.disabled && ptEdit.IsPlanar() && renderer_clean::PtFixtureGuide( lightEntity, ptEdit, points, clips )
			&& gameEdit->PlayerGetRenderView( view ) )
	{
		renderer_clean::DrawPtOrigins( lightEntity, &points[4] );
		DrawPtGuide( view, points, ptEdit, clips );
		if( clips ) ImGui::TextColored( ImVec4( 1, .3f, .3f, 1 ), "Aperture intersects or sits behind geometry" );
	}
	else if( ptEditing && !ptEdit.disabled && ptEdit.IsFlashlight() )
		renderer_clean::DrawPtBeamGuide( lightEntity, ptEdit );
	else if( ptEditing ) renderer_clean::DrawPtOrigins( lightEntity, nullptr,
		ptEdit.disabled ? 0.f : ptEdit.sphereRadius, ptEdit.offset );
}

void LightEditor::Draw()
{
	// A renderer switch ends a PT drag without touching native spawn args.
	// Neither the native Cancel shortcut nor the gizmo may consume this input.
	if( ( ptEditing || ptPreview ) && !cvarSystem->GetCVarBool( "r_pt" ) )
	{
		ShowIt( false );
		return;
	}
	bool changes = false;
	bool showTool = isShown;

	if( ImGui::Begin( title, &showTool ) && showTool )
	{
		if( ptAvailable && !ptEditing && cvarSystem->GetCVarBool( "r_pt" ) && ImGui::Button( ptPreview ? "Resume PT draft" : "Edit PT fixture" ) )
		{
			renderer_clean::PtFixtureEdit saved;
			ptAvailable = renderer_clean::ReadPtFixture( lightEntity, saved );
			if( !ptPreview ) ptEdit = saved;
			ptEditing = ptAvailable;
		}
		// Isolate PT input from native shortcuts, gizmo and spawn-arg writes.
		if( ptEditing )
		{
			DrawPtFixture();
			ImGui::End();
			return;
		}

		// RB: handle arrow key inputs like in TrenchBroom
		ImGuiIO& io = ImGui::GetIO();

		// FIXME, escape does not work
		if( io.KeysDown[K_ESCAPE] )
		{
			CancelChanges();
			showTool = false;
		}

		// TODO use view direction like just global values
		if( io.KeyCtrl )
		{
			if( io.KeysDown[K_S] && shortcutSaveMapEnabled )
			{
				SaveChanges( true );
				shortcutSaveMapEnabled = false;
			}
			else if( io.KeysDown[K_D] && shortcutDuplicateLightEnabled )
			{
				DuplicateLight();
				shortcutDuplicateLightEnabled = false;
			}
		}
		else if( io.KeyAlt )
		{
			if( io.KeysDown[K_R] )
			{
				// reset rotation like in Blender
				cur.angles.Zero();
				changes = true;
			}
			else if( io.KeysDown[K_UPARROW] )
			{
				cur.origin.z += 1;
				changes = true;
			}
			else if( io.KeysDown[K_DOWNARROW] )
			{
				cur.origin.z -= 1;
				changes = true;
			}
		}
		else if( io.KeysDown[K_RIGHTARROW] )
		{
			cur.origin.x += 1;
			changes = true;
		}
		else if( io.KeysDown[K_LEFTARROW] )
		{
			cur.origin.x -= 1;
			changes = true;
		}
		else if( io.KeysDown[K_UPARROW] )
		{
			cur.origin.y += 1;
			changes = true;
		}
		else if( io.KeysDown[K_DOWNARROW] )
		{
			cur.origin.y -= 1;
			changes = true;
		}

		// reenable commands if keys were released
		if( ( !io.KeyCtrl || !io.KeysDown[K_S] ) && !shortcutSaveMapEnabled )
		{
			shortcutSaveMapEnabled = true;
		}

		if( ( !io.KeyCtrl || !io.KeysDown[K_D] ) && !shortcutDuplicateLightEnabled )
		{
			shortcutDuplicateLightEnabled = true;
		}

		if( !entityName.IsEmpty() )
		{
			ImGui::SeparatorText( entityName.c_str() );
		}

		ImGui::SeparatorText( "Light Volume" );

		ImGui::Spacing();

		int lightSelectionRadioBtn = cur.lightType;

		changes |= ImGui::RadioButton( "Point Light", &lightSelectionRadioBtn, 0 );
		ImGui::SameLine();
		changes |= ImGui::RadioButton( "Spot Light", &lightSelectionRadioBtn, 1 );
		ImGui::SameLine();
		changes |= ImGui::RadioButton( "Sun Light", &lightSelectionRadioBtn, 2 );

		ImGui::Indent();

		ImGui::Spacing();

		if( lightSelectionRadioBtn == LIGHT_POINT || lightSelectionRadioBtn == LIGHT_SUN )
		{
			if( lightSelectionRadioBtn == LIGHT_POINT && lightSelectionRadioBtn != cur.lightType )
			{
				cur.DefaultPoint();
				changes = true;
			}
			else if( lightSelectionRadioBtn == LIGHT_SUN && lightSelectionRadioBtn != cur.lightType )
			{
				cur.DefaultSun();
				changes = true;
			}

			ImGui::PushItemWidth( -1.0f ); // align end of Drag* with right window border

			changes |= ImGui::Checkbox( "Equilateral Radius", &cur.equalRadius );
			ImGui::Text( "Radius:" );
			ImGui::Indent();
			if( cur.equalRadius )
			{
				if( ImGui::DragFloat( "##radEquil", &cur.lightRadius.x, 1.0f, 0.0f, 10000.0f, "%.1f" ) )
				{
					cur.lightRadius.z = cur.lightRadius.y = cur.lightRadius.x;
					changes = true;
				}
			}
			else
			{
				changes |= ImGui::DragVec3( "##radXYZ", cur.lightRadius );
			}
			ImGui::Unindent();

			ImGui::Spacing();

			//changes |= ImGui::Checkbox( "Parallel", &cur.isParallel );

			//ImGui::Spacing();

			changes |= ImGui::Checkbox( "Center", &cur.hasCenter );
			if( cur.hasCenter )
			{
				ImGui::Indent();
				changes |= ImGui::DragVec3( "##centerXYZ", cur.lightCenter, 1.0f, 0.0f, 10000.0f, "%.1f" );
				ImGui::Unindent();
			}
			ImGui::PopItemWidth(); // back to default alignment on right side
		}
		else if( lightSelectionRadioBtn == LIGHT_SPOT )
		{
			if( cur.lightType != lightSelectionRadioBtn )
			{
				cur.DefaultProjected();
				changes = true;
			}

			changes |= ImGui::DragVec3( "Target", cur.lightTarget, 1.0f, 0.0f, 0.0f, "%.1f" );
			changes |= ImGui::DragVec3( "Right", cur.lightRight, 1.0f, 0.0f, 0.0f, "%.1f" );
			changes |= ImGui::DragVec3( "Up", cur.lightUp, 1.0f, 0.0f, 0.0f, "%.1f" );

			ImGui::Spacing();

			changes |= ImGui::Checkbox( "Explicit start/end points", &cur.explicitStartEnd );

			ImGui::Spacing();
			if( cur.explicitStartEnd )
			{
				changes |= ImGui::DragVec3( "Start", cur.lightStart, 1.0f, 0.0f, 0.0f, "%.1f" );
				changes |= ImGui::DragVec3( "End", cur.lightEnd, 1.0f, 0.0f, 0.0f, "%.1f" );
			}
		}

		cur.lightType = ELightType( lightSelectionRadioBtn );

		ImGui::Unindent();

		ImGui::SeparatorText( "Transform" );

		if( io.KeysDown[K_G] )
		{
			mCurrentGizmoOperation = ImGuizmo::TRANSLATE;
		}

		if( io.KeysDown[K_R] )
		{
			mCurrentGizmoOperation = ImGuizmo::ROTATE;
		}

		//if( ImGui::IsKeyPressed( ImGuiKey_S ) )
		if( io.KeysDown[K_S] )
		{
			mCurrentGizmoOperation = ImGuizmo::SCALE;
		}

		if( mCurrentGizmoOperation != ImGuizmo::SCALE )
		{
			if( ImGui::RadioButton( "Local", mCurrentGizmoMode == ImGuizmo::LOCAL ) )
			{
				mCurrentGizmoMode = ImGuizmo::LOCAL;
			}
			ImGui::SameLine();
			if( ImGui::RadioButton( "World", mCurrentGizmoMode == ImGuizmo::WORLD ) )
			{
				mCurrentGizmoMode = ImGuizmo::WORLD;
			}
		}
		else
		{
			mCurrentGizmoMode = ImGuizmo::LOCAL;
		}

		if( ImGui::RadioButton( "Translate", mCurrentGizmoOperation == ImGuizmo::TRANSLATE ) )
		{
			mCurrentGizmoOperation = ImGuizmo::TRANSLATE;
		}
		ImGui::SameLine();
		if( ImGui::RadioButton( "Rotate", mCurrentGizmoOperation == ImGuizmo::ROTATE ) )
		{
			mCurrentGizmoOperation = ImGuizmo::ROTATE;
		}
		ImGui::SameLine();
		if( ImGui::RadioButton( "Scale", mCurrentGizmoOperation == ImGuizmo::SCALE ) )
		{
			mCurrentGizmoOperation = ImGuizmo::SCALE;
		}
		//if( ImGui::RadioButton( "Universal", mCurrentGizmoOperation == ImGuizmo::UNIVERSAL ) )
		//{
		//	mCurrentGizmoOperation = ImGuizmo::UNIVERSAL;
		//}

		changes |= ImGui::DragVec3( "Origin", cur.origin, 1.0f, 0.0f, 0.0f, "%.1f" );
		changes |= ImGui::InputFloat3( "Angles", cur.angles.ToFloatPtr() );
		//changes |= ImGui::DragVec3( "Angles", cur.origin, 1.0f, 0.0f, 0.0f, "%.1f" );

		ImGui::SeparatorText( "Snapping" );

		ImGui::Checkbox( "Use Snapping", &useSnap );
		//ImGui::SameLine();

		if( useSnap )
		{
			switch( mCurrentGizmoOperation )
			{
				case ImGuizmo::TRANSLATE:
					ImGui::InputFloat3( "Grid Snap", &gridSnap[0] );
					break;
				case ImGuizmo::ROTATE:
					ImGui::InputFloat( "Angle Snap", &angleSnap );
					break;
				case ImGuizmo::SCALE:
					ImGui::InputFloat( "Scale Snap", &scaleSnap );
					break;
			}
		}

#if 0
		ImGui::Checkbox( "Bound Sizing", &boundSizing );
		if( boundSizing )
		{
			ImGui::PushID( 3 );
			ImGui::Checkbox( "##BoundSizing", &boundSizingSnap );
			ImGui::SameLine();
			ImGui::InputFloat3( "Snap", boundsSnap );
			ImGui::PopID();
		}
#endif

		ImGui::SeparatorText( "Color & Texturing" );

		changes |= ImGui::ColorEdit3( "Color", vecToArr( cur.color ) );

		ImGui::Spacing();

		if( ImGui::Combo( "Texture", &currentTextureIndex, TextureItemsGetter, this, textureNames.Num() + 1 ) )
		{
			changes = true;

			// -1 because 0 is "<No Texture>"
			cur.strTexture = ( currentTextureIndex > 0 ) ? textureNames[currentTextureIndex - 1] : "";
			LoadCurrentTexture();
		}

		if( currentTextureMaterial != nullptr && currentTexture != nullptr )
		{
			ImVec2 size( currentTexture->GetUploadWidth(), currentTexture->GetUploadHeight() );

			ImGui::Image( ( void* )currentTextureMaterial, size, ImVec2( 0, 0 ), ImVec2( 1, 1 ),
						  ImColor( 255, 255, 255, 255 ), ImColor( 255, 255, 255, 128 ) );
		}

		ImGui::SeparatorText( "Flicker Style" );

		if( ImGui::Combo( "Style", &currentStyleIndex, StyleItemsGetter, this, styleNames.Num() + 1 ) )
		{
			changes = true;

			// -1 because 0 is "<No Lightstyle>"
			cur.lightStyle = ( currentStyleIndex > 0 ) ? currentStyleIndex - 1 : -1;
		}

		ImGui::SeparatorText( "Misc Options" );

		changes |= ImGui::Checkbox( "Cast Shadows", &cur.castShadows );
		changes |= ImGui::Checkbox( "Skip Specular", &cur.skipSpecular );

		// TODO: allow multiple lights selected at the same time + "apply different" button?
		//       then only the changed attribute (e.g. color) would be set to all lights,
		//       but they'd keep their other individual properties (eg radius)

		ImGui::Spacing();

		if( ImGui::Button( "Apply" ) )
		{
			SaveChanges( false );
			showTool = false;
		}
		else if( ImGui::SameLine(), ImGui::Button( "Cancel" ) )
		{
			CancelChanges();
			showTool = false;
		}

		viewDef_t viewDef;
		if( gameEdit->PlayerGetRenderView( viewDef.renderView ) )
		{
			ImGui::Separator();

			ImGui::Text( "X: %f Y: %f", io.MousePos.x, io.MousePos.y );
			if( ImGuizmo::IsUsing() )
			{
				ImGui::Text( "Using gizmo" );
			}
			else
			{
				ImGui::Text( ImGuizmo::IsOver() ? "Over gizmo" : "" );
				ImGui::SameLine();
				ImGui::Text( ImGuizmo::IsOver( ImGuizmo::TRANSLATE ) ? "Over translate gizmo" : "" );
				ImGui::SameLine();
				ImGui::Text( ImGuizmo::IsOver( ImGuizmo::ROTATE ) ? "Over rotate gizmo" : "" );
				ImGui::SameLine();
				ImGui::Text( ImGuizmo::IsOver( ImGuizmo::SCALE ) ? "Over scale gizmo" : "" );
			}
		}

		static bool use_work_area = true;
		static ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
										| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;// | ImGuiWindowFlags_MenuBar;

		// We demonstrate using the full viewport area or the work area (without menu-bars, task-bars etc.)
		// Based on your use case you may want one or the other.
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos( use_work_area ? viewport->WorkPos : viewport->Pos );
		ImGui::SetNextWindowSize( use_work_area ? viewport->WorkSize : viewport->Size );

		if( ImGui::Begin( "Example: Fullscreen window", &showTool, flags ) )
		{
			if( ImGui::BeginMainMenuBar() )
			{
				if( ImGui::BeginMenu( "File" ) )
				{
					//ShowExampleMenuFile();
					if( ImGui::MenuItem( "Save Map", "Ctrl+S" ) )
					{
						SaveChanges( true );
					}
					ImGui::EndMenu();
				}
				if( ImGui::BeginMenu( "Edit" ) )
				{
					//if( ImGui::MenuItem( "Undo", "CTRL+Z" ) ) {}
					//if( ImGui::MenuItem( "Redo", "CTRL+Y", false, false ) ) {} // Disabled item

					//ImGui::Separator();

					//if( ImGui::MenuItem( "Cut", "CTRL+X" ) ) {}
					//if( ImGui::MenuItem( "Copy", "CTRL+C" ) ) {}
					//if( ImGui::MenuItem( "Paste", "CTRL+V" ) ) {}

					if( ImGui::MenuItem( "Duplicate", "CTRL+D" ) )
					{
						DuplicateLight();
					}

					//if( ImGui::MenuItem( "Delete", "Backspace" ) )
					//{
					// TODO
					//	goto exitLightEditor;
					//}
					ImGui::EndMenu();
				}
				ImGui::EndMainMenuBar();
			}

			// backup state before moving the light
			if( !ImGuizmo::IsUsing() )
			{
				curNotMoving = cur;
			}

			//
			// GIZMO
			//

			//ImGuiIO& io = ImGui::GetIO();
			ImGuizmo::SetRect( 0, 0, io.DisplaySize.x, io.DisplaySize.y );
			ImGuizmo::SetOrthographic( false );
			ImGuizmo::SetDrawlist();

			ImGuizmo::SetID( 0 );


			//viewDef_t viewDef;
			//if( gameEdit->PlayerGetRenderView( viewDef.renderView ) )
			{
				R_SetupViewMatrix( &viewDef );
				R_SetupProjectionMatrix( &viewDef, false );

				float* cameraView = viewDef.worldSpace.modelViewMatrix;
				float* cameraProjection = viewDef.unjitteredProjectionMatrix;

				idMat3 rotateMatrix = cur.angles.ToMat3();
				idMat3 scaleMatrix = mat3_identity;
				scaleMatrix[0][0] = 16;
				scaleMatrix[1][1] = 16;
				scaleMatrix[2][2] = 16;

				idMat4 objectMatrix( scaleMatrix * rotateMatrix,  cur.origin );
				ImGuizmo::DrawCubes( cameraView, cameraProjection, objectMatrix.Transpose().ToFloatPtr(), 1 );

				scaleMatrix[0][0] = 1;
				scaleMatrix[1][1] = 1;
				scaleMatrix[2][2] = 1;

				idMat4 gizmoMatrix( scaleMatrix * rotateMatrix,  cur.origin );
				idMat4 manipMatrix = gizmoMatrix.Transpose();

				const float* snap = NULL;
				if( useSnap )
				{
					switch( mCurrentGizmoOperation )
					{
						case ImGuizmo::TRANSLATE:
							snap = &gridSnap[0];
							break;
						case ImGuizmo::ROTATE:
							snap = &angleSnap;
							break;
						case ImGuizmo::SCALE:
							snap = &scaleSnap;
							break;
					}
				}

				ImGuizmo::Manipulate( cameraView, cameraProjection, mCurrentGizmoOperation, mCurrentGizmoMode, manipMatrix.ToFloatPtr(), NULL, useSnap ? snap : NULL, boundSizing ? bounds : NULL, boundSizingSnap ? boundsSnap : NULL );

				if( ImGuizmo::IsUsing() )
				{
					//if( mCurrentGizmoOperation == ImGuizmo::TRANSLATE )
					{
						gizmoMatrix = manipMatrix.Transpose();
						cur.origin = gizmoMatrix.GetTranslation();

						changes = true;
					}

					if( ( mCurrentGizmoOperation & ImGuizmo::SCALE ) == 0 )
					{
						idMat3 axis = gizmoMatrix.ToMat3();
						cur.angles = axis.ToAngles();

						changes = true;
					}

					if( mCurrentGizmoOperation == ImGuizmo::SCALE )
					{
						// Use DecomposeMatrixToComponents just for the scaling
						float matrixTranslation[3], matrixRotation[3], matrixScale[3];
						ImGuizmo::DecomposeMatrixToComponents( &manipMatrix[0][0], matrixTranslation, matrixRotation, matrixScale );

						cur.scale.x = matrixScale[0];
						cur.scale.y = matrixScale[1];
						cur.scale.z = matrixScale[2];

						if( matrixScale[0] != 1.0f || matrixScale[1] != 1.0f || matrixScale[2] != 1.0f )
						{
							if( cur.lightType == LIGHT_SPOT )
							{
								cur.lightRight = curNotMoving.lightRight * matrixScale[0];
								cur.lightUp = curNotMoving.lightUp * matrixScale[1];
								cur.lightTarget = curNotMoving.lightTarget * matrixScale[2];
							}
							else //if( cur.lightType == LIGHT_POINT )
							{
								cur.lightRadius.x = curNotMoving.lightRadius.x * matrixScale[0];
								cur.lightRadius.y = curNotMoving.lightRadius.y * matrixScale[1];
								cur.lightRadius.z = curNotMoving.lightRadius.z * matrixScale[2];

								if( matrixScale[0] != matrixScale[1] || matrixScale[1] != matrixScale[2] )
								{
									cur.equalRadius = false;
								}
							}

							changes = true;
						}
					}
				}
			}
		}
		ImGui::End();
	}
	ImGui::End();

	if( changes )
	{
		TempApplyChanges();
	}

//exitLightEditor:

	if( isShown && !showTool )
	{
		ShowIt( false );
	}
}

} //namespace ImGuiTools
