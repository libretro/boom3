/*
===========================================================================

Doom 3 GPL Source Code
Copyright (C) 1999-2011 id Software LLC, a ZeniMax Media company.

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

#include "sys/platform.h"
#include "renderer/tr_local.h"
#include "renderer/VertexCache.h"

#include "renderer/Model_local.h"
#include "renderer/ModelManager.h"
#include "renderer/quake4_fx.h"

static const char *parametricParticle_SnapshotName = "_ParametricParticle_Snapshot_";

/*
====================
idRenderModelPrt::idRenderModelPrt
====================
*/
idRenderModelPrt::idRenderModelPrt() {
	particleSystem = NULL;
}

/*
====================
idRenderModelPrt::InitFromFile
====================
*/
void idRenderModelPrt::InitFromFile( const char *fileName ) {
	name = fileName;
	particleSystem = static_cast<const idDeclParticle *>( declManager->FindType( DECL_PARTICLE, fileName ) );
	SetSofteningRadii();  // # 3878
}

/*
=================
idRenderModelPrt::TouchData
=================
*/
void idRenderModelPrt::TouchData( void ) {
	// Ensure our particle system is added to the list of referenced decls
	particleSystem = static_cast<const idDeclParticle *>( declManager->FindType( DECL_PARTICLE, name ) );
}

/*
====================
idRenderModelPrt::InstantiateDynamicModel
====================
*/
idRenderModel *idRenderModelPrt::InstantiateDynamicModel( const struct renderEntity_s *renderEntity, const struct viewDef_s *viewDef, idRenderModel *cachedModel ) {
	idRenderModelStatic	*staticModel;

	if ( cachedModel && !r_useCachedDynamicModels.GetBool() ) {
		delete cachedModel;
		cachedModel = NULL;
	}

	// this may be triggered by a model trace or other non-view related source, to which we should look like an empty model
	if ( renderEntity == NULL || viewDef == NULL ) {
		delete cachedModel;
		return NULL;
	}

	if ( r_skipParticles.GetBool() ) {
		delete cachedModel;
		return NULL;
	}

	/*
	// if the entire system has faded out
	if ( renderEntity->shaderParms[SHADERPARM_PARTICLE_STOPTIME] && viewDef->renderView.time * 0.001f >= renderEntity->shaderParms[SHADERPARM_PARTICLE_STOPTIME] ) {
		delete cachedModel;
		return NULL;
	}
	*/

	if ( cachedModel != NULL ) {

		assert( dynamic_cast<idRenderModelStatic *>(cachedModel) != NULL );
		assert( idStr::Icmp( cachedModel->Name(), parametricParticle_SnapshotName ) == 0 );

		staticModel = static_cast<idRenderModelStatic *>(cachedModel);

	} else {

		staticModel = new idRenderModelStatic;
		staticModel->InitEmpty( parametricParticle_SnapshotName );
	}

	particleGen_t g;

	ParticleGenSetView( &g, renderEntity, &viewDef->renderView );
	g.origin.Zero();
	g.axis.Identity();

	for ( int stageNum = 0; stageNum < particleSystem->stages.Num(); stageNum++ ) {
		idParticleStage *stage = particleSystem->stages[stageNum];

		if ( !stage->material ) {
			continue;
		}
		if ( !stage->cycleMsec ) {
			continue;
		}
		if ( stage->hidden ) {		// just for gui particle editor use
			staticModel->DeleteSurfaceWithId( stageNum );
			continue;
		}

		idRandom steppingRandom, steppingRandom2;

		int stageAge = g.renderView->time + renderEntity->shaderParms[SHADERPARM_TIMEOFFSET] * 1000 - stage->timeOffset * 1000;
		int	stageCycle = stageAge / stage->cycleMsec;

		// some particles will be in this cycle, some will be in the previous cycle
		steppingRandom.SetSeed( (int)( ( (unsigned int)stageCycle << 10 ) & idRandom::MAX_RAND ) ^ (int)( renderEntity->shaderParms[SHADERPARM_DIVERSITY] * idRandom::MAX_RAND )  );
		steppingRandom2.SetSeed( (int)( ( (unsigned int)( stageCycle - 1 ) << 10 ) & idRandom::MAX_RAND ) ^ (int)( renderEntity->shaderParms[SHADERPARM_DIVERSITY] * idRandom::MAX_RAND )  );

		int	count = stage->totalParticles * stage->NumQuadsPerParticle();

		int surfaceNum;
		modelSurface_t *surf;

		if ( staticModel->FindSurfaceWithId( stageNum, surfaceNum ) ) {
			/* the quads' indexes are the same every frame, so their
			   buffer stays; only the vertexes are replaced */
			struct vertCache_s *indexCache;
			surf = &staticModel->surfaces[surfaceNum];
			indexCache = surf->geometry->indexCache;
			surf->geometry->indexCache = NULL;
			R_FreeStaticTriSurfVertexCaches( surf->geometry );
			surf->geometry->indexCache = indexCache;
		} else {
			glIndex_t *indexes;
			int quad;
			surf = &staticModel->surfaces.Alloc();
			surf->id = stageNum;
			surf->shader = stage->material;
			surf->geometry = R_AllocStaticTriSurf();
			// made again every frame, so its vertexes go through the frame's ring
			surf->geometry->streamedVerts = true;
			R_AllocStaticTriSurfVerts( surf->geometry, 4 * count );
			R_AllocStaticTriSurfIndexes( surf->geometry, 6 * count );
			R_AllocStaticTriSurfPlanes( surf->geometry, 6 * count );
			/* every quad the surface can hold, written once: a frame
			   draws the first 6 per particle quad it made */
			indexes = surf->geometry->indexes;
			for ( quad = 0; quad < count; quad++ ) {
				const glIndex_t v = quad * 4;
				indexes[0] = v;
				indexes[1] = v + 2;
				indexes[2] = v + 3;
				indexes[3] = v;
				indexes[4] = v + 3;
				indexes[5] = v + 1;
				indexes += 6;
			}
		}

		int numVerts = 0;
		idDrawVert *verts = surf->geometry->verts;

		for ( int index = 0; index < stage->totalParticles; index++ ) {
			g.index = index;

			// bump the random
			steppingRandom.RandomInt();
			steppingRandom2.RandomInt();

			// calculate local age for this index
			int	bunchOffset = stage->particleLife * 1000 * stage->spawnBunching * index / stage->totalParticles;

			int particleAge = stageAge - bunchOffset;
			int	particleCycle = particleAge / stage->cycleMsec;
			if ( particleCycle < 0 ) {
				// before the particleSystem spawned
				continue;
			}
			if ( stage->cycles && particleCycle >= stage->cycles ) {
				// cycled systems will only run cycle times
				continue;
			}

			if ( particleCycle == stageCycle ) {
				g.random = steppingRandom;
			} else {
				g.random = steppingRandom2;
			}

			int	inCycleTime = particleAge - particleCycle * stage->cycleMsec;

			if ( renderEntity->shaderParms[SHADERPARM_PARTICLE_STOPTIME] &&
				g.renderView->time - inCycleTime >= renderEntity->shaderParms[SHADERPARM_PARTICLE_STOPTIME]*1000 ) {
				// don't fire any more particles
				continue;
			}

			// supress particles before or after the age clamp
			g.frac = (float)inCycleTime / ( stage->particleLife * 1000 );
			if ( g.frac < 0.0f ) {
				// yet to be spawned
				continue;
			}
			if ( g.frac > 1.0f ) {
				// this particle is in the deadTime band
				continue;
			}

			// this is needed so aimed particles can calculate origins at different times
			g.originalRandom = g.random;

			g.age = g.frac * stage->particleLife;

			// if the particle doesn't get drawn because it is faded out or beyond a kill region, don't increment the verts
			numVerts += stage->CreateParticle( &g, verts + numVerts );
		}

		// numVerts must be a multiple of 4
		assert( ( numVerts & 3 ) == 0 && numVerts <= 4 * count );

		const int numIndexes = numVerts / 4 * 6;

		/* the index buffer serves every frame that draws no more quads
		   than it holds; a larger frame has the surface's drawing upload
		   the longer run */
		if ( surf->geometry->indexCache
			&& surf->geometry->indexCache->size / ( surf->geometry->indexCache->indexType == GL_UNSIGNED_SHORT
				? (int)sizeof( unsigned short ) : (int)sizeof( glIndex_t ) ) < numIndexes ) {
			vertexCache.Free( surf->geometry->indexCache );
			surf->geometry->indexCache = NULL;
		}

		surf->geometry->tangentsCalculated = false;
		surf->geometry->facePlanesCalculated = false;
		surf->geometry->numVerts = numVerts;
		surf->geometry->numIndexes = numIndexes;
		surf->geometry->bounds = stage->bounds;		// just always draw the particles
	}

	return staticModel;
}

/*
====================
idRenderModelPrt::IsDynamicModel
====================
*/
dynamicModel_t idRenderModelPrt::IsDynamicModel() const {
	return DM_CONTINUOUS;
}

/*
====================
idRenderModelPrt::Bounds
====================
*/
idBounds idRenderModelPrt::Bounds( const struct renderEntity_s *ent ) const {
	return particleSystem->bounds;
}

/*
====================
idRenderModelPrt::DepthHack
====================
*/
float idRenderModelPrt::DepthHack() const {
	return particleSystem->depthHack;
}

/*
====================
idRenderModelPrt::Memory
====================
*/
int idRenderModelPrt::Memory() const {
	int total = 0;

	total += idRenderModelStatic::Memory();

	if ( particleSystem ) {
		total += sizeof( *particleSystem );

		for ( int i = 0; i < particleSystem->stages.Num(); i++ ) {
			total += sizeof( particleSystem->stages[i] );
		}
	}

	return total;
}

/*
====================
idRenderModelPrt::SetSofteningRadii

Calculate "depth" of each particle stage that represents a 3d volume, so the particle can
be allowed to overdraw solid geometry by the right amount, and the particle "thickness" (visibility)
can be adjusted by how much of it is visible in front of the background surface.

"depth" is by default 0.8 of the particle radius, and particles less than 2 units in size won't be softened.
The particles that represent 3d volumes are the view-aligned ones. Others have depth set to 0.

Cache these values rather than calculate them for each stage every frame.
Added for soft particles -- SteveL #3878.
====================
*/
void idRenderModelPrt::SetSofteningRadii()
{
	softeningRadii.AssureSize( particleSystem->stages.Num() );

	for ( int i = 0; i < particleSystem->stages.Num(); ++i )
	{
		const idParticleStage* ps = particleSystem->stages[i];
		// DG: for now softeningRadius isn't configurable to avoid breaking the game DLL's ABI
		//     => always behave like if ps->softeningRadius == -2, which means "auto"
		//        (doesn't make a difference, so far only TDM particles set the softeningRadius)
		/* if ( ps->softeningRadius > -2.0f )	// User has specified a setting
		{
			softeningRadii[i] = ps->softeningRadius;
		}
		else */ if ( ps->orientation == POR_VIEW ) // Only view-aligned particle stages qualify for softening
		{
			float diameter = Max( ps->size.from, ps->size.to );
			float scale = Max( ps->aspect.from, ps->aspect.to );
			diameter *= Max( scale, 1.0f ); // aspect applies to 1 axis only. If it's < 1, the other axis will still be at scale 1
			if ( diameter > 2.0f )	// Particle is big enough to soften
			{
				softeningRadii[i] = diameter * 0.8f / 2.0f;
			}
			else // Particle is small. Disable both softening and modelDepthHack
			{
				softeningRadii[i] = 0.0f;
			}
		}
		else // Particle isn't view-aligned, and no user setting. Don't change anything.
		{
			softeningRadii[i] = -1;
		}
	}
}

/*
====================
idRenderModelPrt::SofteningRadius

Return the max radius of the individual quads that make up this stage.
Added for soft particles #3878.
====================
*/
float idRenderModelPrt::SofteningRadius( const int stage ) const {
	assert( particleSystem );
	assert( stage > -1 && stage < softeningRadii.Num() );
	return softeningRadii[stage];
}

/*
===============================================================================

	Quake 4's effects

	What an effect is and where its particles are is in quake4_fx.c. Here it
	is a model, that a render entity has with a quake4fx_run_t.

===============================================================================
*/

static const char *quake4Fx_SnapshotName = "_Quake4Fx_Snapshot_";

static float R_Quake4FxTable( const void *table, float x ) {
	return static_cast<const idDeclTable *>( table )->TableLookup( x );
}

static void R_Quake4FxEnvelope( quake4fx_envelope_t *envelope ) {
	envelope->table = NULL;
	if ( envelope->used ) {
		const idDecl *table = declManager->FindType( DECL_TABLE, envelope->name, false );
		if ( !table ) {
			table = declManager->FindType( DECL_TABLE, "linear", false );
		}
		envelope->table = static_cast<const idDeclTable *>( table );
	}
}

// what a material makes of the alpha: one that adds has no use for it
static bool R_Quake4FxAdds( const quake4fx_segment_t *segment, const idMaterial *material ) {
	if ( segment->add ) {
		return true;
	}
	if ( !material->GetNumStages() ) {
		return false;
	}
	const int blend = material->GetStage( 0 )->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS );
	return blend == ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE );
}

idRenderModelQuake4Fx::idRenderModelQuake4Fx() {
	effect = NULL;
}

idRenderModelQuake4Fx::~idRenderModelQuake4Fx() {
	PurgeModel();
}

void idRenderModelQuake4Fx::InitFromFile( const char *fileName ) {
	name = fileName;
	LoadModel();
}

void idRenderModelQuake4Fx::PurgeModel() {
	purged = true;
	quake4fx_free( effect );
	effect = NULL;
	drawn.Clear();
	shapes.Clear();
}

void idRenderModelQuake4Fx::LoadModel() {
	char *	text;
	char	called[ QUAKE4FX_NAME ];
	char	error[ 64 ];

	PurgeModel();
	purged = false;

	const int length = fileSystem->ReadFile( name, (void **)&text, NULL );
	if ( length <= 0 ) {
		common->Warning( "Couldn't load effect '%s'", name.c_str() );
		MakeDefaultModel();
		return;
	}
	effect = quake4fx_parse( text, length, called, sizeof( called ), error, sizeof( error ) );
	fileSystem->FreeFile( text );
	if ( !effect ) {
		common->Warning( "effect '%s' %s", name.c_str(), error );
		MakeDefaultModel();
		return;
	}

	drawn.SetNum( effect->numSegments * 2 );
	shapes.SetNum( effect->numSegments );
	for ( int i = 0; i < effect->numSegments; i++ ) {
		quake4fx_segment_t &segment = effect->segments[ i ];

		for ( int j = 0; j < QUAKE4FX_PROPERTIES; j++ ) {
			R_Quake4FxEnvelope( &segment.envelope[ j ] );
		}
		R_Quake4FxEnvelope( &segment.jitterTable );
		drawn[ i * 2 ] = segment.quads && segment.material[ 0 ] ? declManager->FindMaterial( segment.material ) : NULL;
		drawn[ i * 2 + 1 ] = segment.trailQuads ? declManager->FindMaterial( segment.trailMaterial ) : NULL;
		shapes[ i ] = NULL;
		if ( segment.particle == QUAKE4FX_MODEL ) {
			// there are some whose model is not in the game
			if ( drawn[ i * 2 ] && segment.other[ 0 ] && fileSystem->ReadFile( segment.other, NULL, NULL ) > 0 ) {
				shapes[ i ] = renderModelManager->FindModel( segment.other );
			}
			if ( !shapes[ i ] ) {
				drawn[ i * 2 ] = NULL;
			}
		}
	}
	TouchData();
}

void idRenderModelQuake4Fx::TouchData() {
	if ( !effect ) {
		return;
	}
	for ( int i = 0; i < effect->numSegments; i++ ) {
		const quake4fx_segment_t &segment = effect->segments[ i ];

		if ( drawn[ i * 2 ] ) {
			declManager->FindMaterial( segment.material );
		}
		if ( drawn[ i * 2 + 1 ] ) {
			declManager->FindMaterial( segment.trailMaterial );
		}
		if ( shapes[ i ] ) {
			renderModelManager->FindModel( segment.other );
		}
		// what the game does when it runs
		switch ( segment.kind ) {
			case QUAKE4FX_SOUND:
				declManager->FindSound( segment.other );
				break;
			case QUAKE4FX_LIGHT_SEGMENT:
			case QUAKE4FX_DECAL_SEGMENT:
				declManager->FindMaterial( segment.material );
				break;
			default:
				break;
		}
	}
}

dynamicModel_t idRenderModelQuake4Fx::IsDynamicModel() const {
	return DM_CONTINUOUS;
}

int idRenderModelQuake4Fx::Memory() const {
	return sizeof( *this ) + drawn.Allocated() + ( effect ? sizeof( *effect ) + effect->numSegments * sizeof( *effect->segments ) : 0 );
}

idBounds idRenderModelQuake4Fx::Bounds( const struct renderEntity_s *ent ) const {
	idBounds	bounds( vec3_origin );
	const float	radius = effect && effect->size > 1.0f ? effect->size : 8.0f;

	if ( ent && ent->quake4Fx ) {
		const quake4fx_run_t *	run = ent->quake4Fx;
		const idVec3			end( run->end[ 0 ], run->end[ 1 ], run->end[ 2 ] );

		bounds.AddPoint( ( end - ent->origin ) * ent->axis.Transpose() );
		// as far back as what it left behind can be
		for ( int i = 0; i < run->numPlaces; i++ ) {
			const float *origin = run->places[ i ].origin;
			bounds.AddPoint( ( idVec3( origin[ 0 ], origin[ 1 ], origin[ 2 ] ) - ent->origin ) * ent->axis.Transpose() );
		}
	}
	return bounds.Expand( radius );
}

/*
====================
R_Quake4FxSurface

A new surface, at the place its effect has it: they are blended in that order,
whichever of them was there first
====================
*/
static modelSurface_t &R_Quake4FxSurface( idRenderModelStatic *staticModel, int id ) {
	modelSurface_t	surf;
	int				i;

	for ( i = 0; i < staticModel->surfaces.Num() && staticModel->surfaces[ i ].id < id; i++ ) {
	}
	memset( &surf, 0, sizeof( surf ) );
	surf.id = id;
	staticModel->surfaces.Insert( surf, i );
	return staticModel->surfaces[ i ];
}

/*
====================
R_Quake4FxShapes

Particles that are models: all those of a segment in one surface
====================
*/
static void R_Quake4FxShapes( idRenderModelStatic *staticModel, const quake4fx_view_t *view, int id, const idRenderModel *shape, const idMaterial *material ) {
	quake4fx_solid_t		solids[ QUAKE4FX_MAX_MODELS ];
	const int				most = idMath::ClampInt( 1, QUAKE4FX_MAX_MODELS, view->def->segments[ id >> 1 ].quads );
	const srfTriangles_t *	from = shape->NumSurfaces() ? shape->Surface( 0 )->geometry : NULL;
	srfTriangles_t *		tri;
	int						surfaceNum;

	if ( !from || !from->verts || !from->indexes ) {
		return;
	}
	const int num = quake4fx_solids( view, id >> 1, R_Quake4FxAdds( &view->def->segments[ id >> 1 ], material ), solids, most );

	if ( staticModel->FindSurfaceWithId( id, surfaceNum ) ) {
		tri = staticModel->surfaces[ surfaceNum ].geometry;
		struct vertCache_s *indexCache = tri->indexCache;
		tri->indexCache = NULL;
		R_FreeStaticTriSurfVertexCaches( tri );
		tri->indexCache = indexCache;
	} else {
		if ( !num ) {
			return;
		}
		modelSurface_t &surf = R_Quake4FxSurface( staticModel, id );
		surf.shader = material;
		surf.geometry = tri = R_AllocStaticTriSurf();
		tri->streamedVerts = true;
		R_AllocStaticTriSurfVerts( tri, from->numVerts * most );
		R_AllocStaticTriSurfIndexes( tri, from->numIndexes * most );
		R_AllocStaticTriSurfPlanes( tri, from->numIndexes * most );
		for ( int i = 0; i < most; i++ ) {
			for ( int j = 0; j < from->numIndexes; j++ ) {
				tri->indexes[ i * from->numIndexes + j ] = from->indexes[ j ] + i * from->numVerts;
			}
		}
	}

	tri->bounds.Clear();
	idDrawVert *out = tri->verts;
	for ( int i = 0; i < num; i++ ) {
		const quake4fx_solid_t &solid = solids[ i ];
		const idVec3 origin( solid.origin[ 0 ], solid.origin[ 1 ], solid.origin[ 2 ] );
		const idVec3 size( solid.size[ 0 ], solid.size[ 1 ], solid.size[ 2 ] );
		const idMat3 axis( solid.axis[ 0 ], solid.axis[ 1 ], solid.axis[ 2 ], solid.axis[ 3 ], solid.axis[ 4 ], solid.axis[ 5 ], solid.axis[ 6 ], solid.axis[ 7 ], solid.axis[ 8 ] );

		for ( int j = 0; j < from->numVerts; j++, out++ ) {
			*out = from->verts[ j ];
			const idVec3 at( out->xyz.x * size.x, out->xyz.y * size.y, out->xyz.z * size.z );
			out->xyz = origin + at * axis;
			out->normal = idVec3( out->normal ) * axis;
			out->tangents[ 0 ] = idVec3( out->tangents[ 0 ] ) * axis;
			out->tangents[ 1 ] = idVec3( out->tangents[ 1 ] ) * axis;
			memcpy( out->color, solid.color, 4 );
			tri->bounds.AddPoint( out->xyz );
		}
	}
	if ( tri->indexCache
		&& tri->indexCache->size / ( tri->indexCache->indexType == GL_UNSIGNED_SHORT
			? (int)sizeof( unsigned short ) : (int)sizeof( glIndex_t ) ) < num * from->numIndexes ) {
		vertexCache.Free( tri->indexCache );
		tri->indexCache = NULL;
	}
	tri->tangentsCalculated = from->tangentsCalculated;
	tri->facePlanesCalculated = false;
	tri->numVerts = num * from->numVerts;
	tri->numIndexes = num * from->numIndexes;
}

idRenderModel *idRenderModelQuake4Fx::InstantiateDynamicModel( const struct renderEntity_s *ent, const struct viewDef_s *viewDef, idRenderModel *cachedModel ) {
	// in the order of a strip's vertexes, those the renderer's are written from
	static quake4fx_vertex_t	quads[ QUAKE4FX_MAX_QUADS * 4 ];
	idRenderModelStatic *		staticModel;
	quake4fx_view_t				view;

	if ( ent == NULL || viewDef == NULL || !effect || !ent->quake4Fx || r_skipParticles.GetBool() ) {
		delete cachedModel;
		return NULL;
	}

	if ( cachedModel ) {
		staticModel = static_cast<idRenderModelStatic *>( cachedModel );
	} else {
		staticModel = new idRenderModelStatic;
		staticModel->InitEmpty( quake4Fx_SnapshotName );
	}

	const quake4fx_run_t *	run = ent->quake4Fx;
	const renderView_t &	eye = viewDef->renderView;
	const idMat3			toLocal = ent->axis.Transpose();
	const float				time = eye.time * 0.001f;
	const idVec3			end = ( idVec3( run->end[ 0 ], run->end[ 1 ], run->end[ 2 ] ) - ent->origin ) * toLocal;
	const idVec3			gravity = idVec3( 0.0f, 0.0f, -1066.0f ) * toLocal;
	const idVec3			from = ( eye.vieworg - ent->origin ) * toLocal;
	const idVec3			left = eye.viewaxis[ 1 ] * toLocal;
	const idVec3			up = eye.viewaxis[ 2 ] * toLocal;

	memset( &view, 0, sizeof( view ) );
	view.def = effect;
	view.table = R_Quake4FxTable;
	view.places = run->places;
	view.numPlaces = run->numPlaces;
	view.floor = run->floor;
	view.now.time = time;
	view.age = time - run->began;
	view.stopped = run->stopped > 0.0f ? run->stopped - run->began : -1.0f;
	view.strength = run->strength;
	view.seed = run->seed;
	view.loop = run->loop;
	memcpy( view.now.origin, ent->origin.ToFloatPtr(), sizeof( view.now.origin ) );
	memcpy( view.now.axis, ent->axis.ToFloatPtr(), sizeof( view.now.axis ) );
	memcpy( view.end, end.ToFloatPtr(), sizeof( view.end ) );
	memcpy( view.gravity, gravity.ToFloatPtr(), sizeof( view.gravity ) );
	memcpy( view.eye, from.ToFloatPtr(), sizeof( view.eye ) );
	memcpy( view.left, left.ToFloatPtr(), sizeof( view.left ) );
	memcpy( view.up, up.ToFloatPtr(), sizeof( view.up ) );
	memcpy( view.color, run->color, sizeof( view.color ) );

	for ( int id = 0; id < drawn.Num(); id++ ) {
		const quake4fx_segment_t &	segment = effect->segments[ id >> 1 ];
		const idRenderModel *		shape = ( id & 1 ) ? NULL : shapes[ id >> 1 ];
		const int					most = ( id & 1 ) ? segment.trailQuads : segment.quads;
		int							surfaceNum;
		modelSurface_t *			surf;
		srfTriangles_t *			tri;

		if ( !drawn[ id ] || !most ) {
			continue;
		}
		if ( shape ) {
			R_Quake4FxShapes( staticModel, &view, id, shape, drawn[ id ] );
			continue;
		}
		const int numQuads = quake4fx_draw( &view, id >> 1, id & 1, R_Quake4FxAdds( &segment, drawn[ id ] ), quads, most );

		if ( staticModel->FindSurfaceWithId( id, surfaceNum ) ) {
			// as a particle system's: the indexes are always the same
			surf = &staticModel->surfaces[ surfaceNum ];
			tri = surf->geometry;
			struct vertCache_s *indexCache = tri->indexCache;
			tri->indexCache = NULL;
			R_FreeStaticTriSurfVertexCaches( tri );
			tri->indexCache = indexCache;
		} else {
			if ( !numQuads ) {
				continue;
			}
			surf = &R_Quake4FxSurface( staticModel, id );
			surf->shader = drawn[ id ];
			surf->geometry = tri = R_AllocStaticTriSurf();
			tri->streamedVerts = true;
			R_AllocStaticTriSurfVerts( tri, 4 * most );
			R_AllocStaticTriSurfIndexes( tri, 6 * most );
			R_AllocStaticTriSurfPlanes( tri, 6 * most );
			glIndex_t *indexes = tri->indexes;
			for ( int quad = 0; quad < most; quad++, indexes += 6 ) {
				const glIndex_t v = quad * 4;
				indexes[ 0 ] = v;
				indexes[ 1 ] = v + 2;
				indexes[ 2 ] = v + 3;
				indexes[ 3 ] = v;
				indexes[ 4 ] = v + 3;
				indexes[ 5 ] = v + 1;
			}
		}

		tri->bounds.Clear();
		for ( int i = 0; i < numQuads * 4; i++ ) {
			const quake4fx_vertex_t &	v = quads[ i ];
			idDrawVert &				out = tri->verts[ i ];

			out.Clear();
			out.xyz.Set( v.xyz[ 0 ], v.xyz[ 1 ], v.xyz[ 2 ] );
			out.st.Set( v.st[ 0 ], v.st[ 1 ] );
			memcpy( out.color, v.color, 4 );
			tri->bounds.AddPoint( out.xyz );
		}

		if ( tri->indexCache
			&& tri->indexCache->size / ( tri->indexCache->indexType == GL_UNSIGNED_SHORT
				? (int)sizeof( unsigned short ) : (int)sizeof( glIndex_t ) ) < numQuads * 6 ) {
			vertexCache.Free( tri->indexCache );
			tri->indexCache = NULL;
		}
		tri->tangentsCalculated = false;
		tri->facePlanesCalculated = false;
		tri->numVerts = numQuads * 4;
		tri->numIndexes = numQuads * 6;
	}

	return staticModel;
}
