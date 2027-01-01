/*
===============================================================================

	What the game and the guis call of the engine.

	They have a memory of their own (Mem_GameScope in idlib/Heap.h), and what
	the engine allocates for a call of theirs is the engine's: each goes
	through an idEngineCall. Included behind all other headers by who is on
	that side.

===============================================================================
*/
#ifndef __ENGINECALLS_H__
#define __ENGINECALLS_H__

#include "idlib/Heap.h"
#include "framework/Common.h"
#include "framework/CVarSystem.h"
#include "framework/CmdSystem.h"
#include "framework/FileSystem.h"
#include "framework/DeclManager.h"
#include "framework/Session.h"
#include "framework/UsercmdGen.h"
#include "framework/async/NetworkSystem.h"
#include "renderer/RenderSystem.h"
#include "renderer/ModelManager.h"
#include "sound/sound.h"
#include "cm/CollisionModel.h"

// what these give is often put into something of the game's in the same breath
inline const idLangDict *	Engine_LanguageDict( void ) { return common->GetLanguageDict(); }

#define common					Mem_EngineCall( common )
#define cvarSystem				Mem_EngineCall( cvarSystem )
#define cmdSystem				Mem_EngineCall( cmdSystem )
#define fileSystem				Mem_EngineCall( fileSystem )
#define declManager				Mem_EngineCall( declManager )
#define networkSystem			Mem_EngineCall( networkSystem )
#define session					Mem_EngineCall( session )
#define usercmdGen				Mem_EngineCall( usercmdGen )
#define renderSystem			Mem_EngineCall( renderSystem )
#define renderModelManager		Mem_EngineCall( renderModelManager )
#define soundSystem				Mem_EngineCall( soundSystem )
#define collisionModelManager	Mem_EngineCall( collisionModelManager )

#endif /* !__ENGINECALLS_H__ */
