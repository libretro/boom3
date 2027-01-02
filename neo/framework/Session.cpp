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
#include <encodings/crc32.h>
#include "idlib/LangDict.h"
#include "framework/async/AsyncNetwork.h"
#include "framework/Console.h"
#include "framework/Game.h"
#include "framework/save_job.h"
#include "framework/EventLoop.h"
#include "renderer/ModelManager.h"

#include "idlib/MapFile.h"
#include "framework/Session_local.h"
#include "sound/snd_local.h"
#if defined(BOOM3_VR)
#include "renderer/vr.h"
#endif

#if defined(__AROS__)
#define CDKEY_FILEPATH CDKEY_FILE
#define XPKEY_FILEPATH XPKEY_FILE
#else
#define CDKEY_FILEPATH "../" BASE_GAMEDIR "/" CDKEY_FILE
#define XPKEY_FILEPATH "../" BASE_GAMEDIR "/" XPKEY_FILE
#endif

idCVar	idSessionLocal::com_showAngles( "com_showAngles", "0", CVAR_SYSTEM | CVAR_BOOL, "" );
idCVar	idSessionLocal::com_minTics( "com_minTics", "1", CVAR_SYSTEM, "" );
idCVar	idSessionLocal::com_showTics( "com_showTics", "0", CVAR_SYSTEM | CVAR_BOOL, "" );
idCVar	idSessionLocal::com_fixedTic( "com_fixedTic", "0", CVAR_SYSTEM | CVAR_INTEGER | CVAR_ARCHIVE, "", -1, 10 );
idCVar	idSessionLocal::com_showDemo( "com_showDemo", "0", CVAR_SYSTEM | CVAR_BOOL, "" );
idCVar	idSessionLocal::com_skipGameDraw( "com_skipGameDraw", "0", CVAR_SYSTEM | CVAR_BOOL, "" );
idCVar	idSessionLocal::com_wipeSeconds( "com_wipeSeconds", "1", CVAR_SYSTEM, "" );
idCVar	idSessionLocal::com_guid( "com_guid", "", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_ROM, "" );

idCVar	idSessionLocal::com_numQuicksaves( "com_numQuicksaves", "4", CVAR_SYSTEM|CVAR_ARCHIVE|CVAR_INTEGER,
                                           "number of quicksaves to keep before overwriting the oldest", 1, 99 );
idCVar	idSessionLocal::com_disableAutoSaves( "com_disableAutoSaves", "0", CVAR_SYSTEM|CVAR_ARCHIVE|CVAR_BOOL,
                                              "Don't create Autosaves when entering a new map" );

idSessionLocal		sessLocal;
idSession			*session = &sessLocal;

void RandomizeStack( void )
{
	// attempt to force uninitialized stack memory bugs
	int		bytes = 4000000;
	byte	*buf = (byte *)_alloca( bytes );
	int	fill = rand()&255;
	for ( int i = 0 ; i < bytes ; i++ )
		buf[i] = fill;
}

/*
=================
Session_RescanSI_f
=================
*/
void Session_RescanSI_f( const idCmdArgs &args ) {
	sessLocal.mapSpawnData.serverInfo = *cvarSystem->MoveCVarsToDict( CVAR_SERVERINFO );
	if ( game && idAsyncNetwork::server.IsActive() ) {
		game->SetServerInfo( sessLocal.mapSpawnData.serverInfo );
	}
}

#ifndef	ID_DEDICATED
/*
==================
Session_Map_f

Restart the server on a different map
==================
*/
static void Session_Map_f( const idCmdArgs &args ) {
	idStr		map, string;
	findFile_t	ff;
	idCmdArgs	rl_args;

	map = args.Argv(1);
	if ( !map.Length() ) {
		// DG: if the map command is called without any arguments, print the current map
		// TODO: could check whether we're currently in a game, otherwise the last loaded
		//       map is printed.. but OTOH, who cares
		const char* curmap = sessLocal.mapSpawnData.serverInfo.GetString( "si_map" );
		if ( curmap[0] != '\0' ) {
			common->Printf( "Current Map: %s\n", curmap );
		}
		return;
	}
	map.StripFileExtension();

	// make sure the level exists before trying to change, so that
	// a typo at the server console won't end the game
	// handle addon packs through reloadEngine
	sprintf( string, "maps/%s.map", map.c_str() );
	ff = fileSystem->FindFile( string, true );
	switch ( ff ) {
	case FIND_NO:
		common->Printf( "Can't find map %s\n", string.c_str() );
		return;
	case FIND_ADDON:
		common->Printf( "map %s is in an addon pak - reloading\n", string.c_str() );
		rl_args.AppendArg( "map" );
		rl_args.AppendArg( map );
		cmdSystem->SetupReloadEngine( rl_args );
		return;
	default:
		break;
	}

	if ( args.Argc() > 2 ) {
		cvarSystem->SetCVarString( "si_entityFilter", args.Argv(2) );
	}
	cvarSystem->SetCVarBool( "developer", false );
	sessLocal.StartNewGame( map, true );
}

/*
==================
Session_DevMap_f

Restart the server on a different map in developer mode
==================
*/
static void Session_DevMap_f( const idCmdArgs &args ) {
	idStr map, string;
	findFile_t	ff;
	idCmdArgs	rl_args;

	map = args.Argv(1);
	if ( !map.Length() ) {
		return;
	}
	map.StripFileExtension();

	// make sure the level exists before trying to change, so that
	// a typo at the server console won't end the game
	// handle addon packs through reloadEngine
	sprintf( string, "maps/%s.map", map.c_str() );
	ff = fileSystem->FindFile( string, true );
	switch ( ff ) {
	case FIND_NO:
		common->Printf( "Can't find map %s\n", string.c_str() );
		return;
	case FIND_ADDON:
		common->Printf( "map %s is in an addon pak - reloading\n", string.c_str() );
		rl_args.AppendArg( "devmap" );
		rl_args.AppendArg( map );
		cmdSystem->SetupReloadEngine( rl_args );
		return;
	default:
		break;
	}

	if ( args.Argc() > 2 ) {
		cvarSystem->SetCVarString( "si_entityFilter", args.Argv(2) );
	}
	cvarSystem->SetCVarBool( "developer", true );
	sessLocal.StartNewGame( map, true );
}

/*
==================
Session_TestMap_f
==================
*/
static void Session_TestMap_f( const idCmdArgs &args ) {
	idStr map, string;

	map = args.Argv(1);
	if ( !map.Length() ) {
		return;
	}
	map.StripFileExtension();

	cmdSystem->BufferCommandText( CMD_EXEC_NOW, "disconnect" );

	sprintf( string, "dmap maps/%s.map", map.c_str() );
	cmdSystem->BufferCommandText( CMD_EXEC_NOW, string );

	sprintf( string, "devmap %s", map.c_str() );
	cmdSystem->BufferCommandText( CMD_EXEC_NOW, string );
}
#endif

/*
==================
Session_ViewMap_f
==================
*/
static void Session_ViewMap_f( const idCmdArgs &args ) {
	if ( args.Argc() == 2 ) {
		sessLocal.ViewMap( args.Argv( 1 ) );
	} else {
		common->Printf( "usage: viewMap <map>\n" );
	}
}

/*
==================
Sess_WritePrecache_f
==================
*/
static void Sess_WritePrecache_f( const idCmdArgs &args ) {
	if ( args.Argc() != 2 ) {
		common->Printf( "USAGE: writePrecache <execFile>\n" );
		return;
	}
	idStr	str = args.Argv(1);
	str.DefaultFileExtension( ".cfg" );
	idFile *f = fileSystem->OpenFileWrite( str, "fs_configpath" );
	declManager->WritePrecacheCommands( f );
	renderModelManager->WritePrecacheCommands( f );
	uiManager->WritePrecacheCommands( f );

	fileSystem->CloseFile( f );
}

/*
===============
idSessionLocal::MaybeWaitOnCDKey
===============
*/
bool idSessionLocal::MaybeWaitOnCDKey( void ) {
	if ( authEmitTimeout > 0 ) {
		authWaitBox = true;
		sessLocal.MessageBox( MSG_WAIT, common->GetLanguageDict()->GetString( "#str_07191" ), NULL, true, NULL, NULL, true );
		return true;
	}
	return false;
}

/*
===================
Session_PromptKey_f
===================
*/
static void Session_PromptKey_f( const idCmdArgs &args ) {
	const char	*retkey;
	bool		valid[ 2 ];
	static bool recursed = false;

	if ( recursed ) {
		common->Warning( "promptKey recursed - aborted" );
		return;
	}
	recursed = true;

	do {
		// in case we're already waiting for an auth to come back to us ( may happen exceptionally )
		if ( sessLocal.MaybeWaitOnCDKey() ) {
			if ( sessLocal.CDKeysAreValid( true ) ) {
				recursed = false;
				return;
			}
		}
		// the auth server may have replied and set an error message, otherwise use a default
		const char *prompt_msg = sessLocal.GetAuthMsg();
		if ( prompt_msg[ 0 ] == '\0' ) {
			prompt_msg = common->GetLanguageDict()->GetString( "#str_04308" );
		}
		retkey = sessLocal.MessageBox( MSG_CDKEY, prompt_msg, common->GetLanguageDict()->GetString( "#str_04305" ), true, NULL, NULL, true );
		if ( retkey ) {
			if ( sessLocal.CheckKey( retkey, false, valid ) ) {
				// if all went right, then we may have sent an auth request to the master ( unless the prompt is used during a net connect )
				bool canExit = true;
				if ( sessLocal.MaybeWaitOnCDKey() ) {
					// wait on auth reply, and got denied, prompt again
					if ( !sessLocal.CDKeysAreValid( true ) ) {
						// server says key is invalid - MaybeWaitOnCDKey was interrupted by a CDKeysAuthReply call, which has set the right error message
						// the invalid keys have also been cleared in the process
						sessLocal.MessageBox( MSG_OK, sessLocal.GetAuthMsg(), common->GetLanguageDict()->GetString( "#str_04310" ), true, NULL, NULL, true );
						canExit = false;
					}
				}
				if ( canExit ) {
					// make sure that's saved on file
					sessLocal.WriteCDKey();
					sessLocal.MessageBox( MSG_OK, common->GetLanguageDict()->GetString( "#str_04307" ), common->GetLanguageDict()->GetString( "#str_04305" ), true, NULL, NULL, true );
					break;
				}
			} else {
				// offline check sees key invalid
				// build a message about keys being wrong. do not attempt to change the current key state though
				// ( the keys may be valid, but user would have clicked on the dialog anyway, that kind of thing )
				idStr msg;
				idAsyncNetwork::BuildInvalidKeyMsg( msg, valid );
				sessLocal.MessageBox( MSG_OK, msg, common->GetLanguageDict()->GetString( "#str_04310" ), true, NULL, NULL, true );
			}
		} else if ( args.Argc() == 2 && idStr::Icmp( args.Argv(1), "force" ) == 0 ) {
			// cancelled in force mode
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "quit\n" );
			cmdSystem->ExecuteCommandBuffer();
		}
	} while ( retkey );
	recursed = false;
}

/*
===============================================================================

SESSION LOCAL

===============================================================================
*/

/*
===============
idSessionLocal::Clear
===============
*/
void idSessionLocal::Clear() {

	imageAhead = false;
	insideUpdateScreen = false;
	insideExecuteMapChange = false;

	mapLoadPhase = LOAD_IDLE;
	mapLoadNoFadeWipe = false;
	mapLoadReloadingSameMap = false;
	mapLoadStartTime = 0;
	mapLoadPendingAutosave = false;
	autosaveTime = 0;
	mapLoadPendingSaveGameClose = false;
	mapLoadInsidePhase = false;

	loadingSaveGame = false;
	savegameFile = NULL;
	savegameVersion = 0;

	currentMapName.Clear();
	msgFireBack[ 0 ].Clear();
	msgFireBack[ 1 ].Clear();

	timeHitch = 0;

	rw = NULL;
	sw = NULL;
	menuSoundWorld = NULL;
	readDemo = NULL;
	writeDemo = NULL;
	renderdemoVersion = 0;
	cmdDemoFile = NULL;

	syncNextGameFrame = false;
	mapSpawned = false;
	guiActive = NULL;
	timeDemo = TD_NO;
	waitingOnBind = false;
	lastPacifierTime = 0;

	msgRunning = false;
	guiMsgRestore = NULL;
	msgIgnoreButtons = false;

	bytesNeededForMapLoad = 0;

#if ID_CONSOLE_LOCK
	emptyDrawCount = 0;
#endif
	ClearWipe();

	loadGameList.Clear();
	modsList.Clear();

	authEmitTimeout = 0;
	authWaitBox = false;

	authMsg.Clear();

	linkGame = LINK_NONE;
	coopPlayers = coopSelf = 0;
	coopVersus = false;
	linkAheadAsked = false;
	linkSelected = 0;
	linkMoved = linkMovedKey = linkMovedTime = linkOpenedTime = 0;
	linkMessage.Clear();
	linkDataChecksum = 0;
	linkSavedCVars.Clear();
	guiLink = NULL;
	coopStarted = false;
	coopAsked = 0;
	coopAskedMap.Clear();
	coopJoin = -1;
	coopJoinWait = coopLate = false;
	coopStalled = 0;
	for ( int i = 0; i < COOP_PLAYERS; i++ ) {
		coopUserInfo[ i ].Clear();
	}
	if ( coopState.GetDataPtr() ) {
		coopState.Clear( true );
	}
	b3menu_reset();
}

/*
===============
idSessionLocal::idSessionLocal
===============
*/
idSessionLocal::idSessionLocal() {
	guiInGame = guiMainMenu = guiIntro \
		= guiRestartMenu = guiLoading = guiGameOver = guiActive \
		= guiTest = guiMsg = guiMsgRestore = guiTakeNotes = NULL;

	menuSoundWorld = NULL;

	demoversion=false;

	Clear();
}

/*
===============
idSessionLocal::~idSessionLocal
===============
*/
idSessionLocal::~idSessionLocal() {
}

/*
===============
idSessionLocal::Stop

called on errors and game exits
===============
*/
void idSessionLocal::Stop() {
	DropMapLoad();

	ClearWipe();

	// clear mapSpawned and demo playing flags
	UnloadMap();

	// disconnect async client
	idAsyncNetwork::client.DisconnectFromServer();

	// kill async server
	idAsyncNetwork::server.Kill();

	if ( sw ) {
		sw->StopAllSounds();
	}

	insideUpdateScreen = false;
	insideExecuteMapChange = false;

	// drop all guis
	SetGUI( NULL, NULL );
}

extern void Session_ForgetSaveName( void );	// Session_menu.cpp

/*
===============
The save that is being written. It is put together in memory, where it stays,
and a thread writes it from there: a checkpoint is in the middle of the game.
===============
*/
static idFile_Memory	session_saveFile( "save" );
static savejob_t		session_saveJob;
static bool				session_saveOut;

/*
===============
idSessionLocal::Shutdown
===============
*/
void idSessionLocal::Shutdown() {
	int i;


	if(timeDemo == TD_YES) {
		// else the game freezes when showing the timedemo results
		timeDemo = TD_YES_THEN_QUIT;
	}

	FinishSaveGame();
	session_saveFile.Clear( true );

	if ( linkGame == LINK_COOP ) {
		common->Printf( "co-operative: %d tics run, %d comparisons agreed%s\n", coopTic, coopAgreed, coopParted ? ", then the two games differed" : "" );
		common->Printf( "co-operative: waited in %lu of %lu frames\n", coopPace.told_stood, coopPace.told_frames );
	}
	LinkRestoreCVars();
	Stop();

	if ( rw ) {
		delete rw;
		rw = NULL;
	}

	if ( sw ) {
		delete sw;
		sw = NULL;
	}

	if ( menuSoundWorld ) {
		delete menuSoundWorld;
		menuSoundWorld = NULL;
	}

	mapSpawnData.serverInfo.Clear();
	mapSpawnData.syncedCVars.Clear();
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		mapSpawnData.userInfo[i].Clear();
		mapSpawnData.persistentPlayerInfo[i].Clear();
	}
	// what is in a dict here outlives the strings it is made of
	coopScores.Clear();
	for ( i = 0; i < COOP_PLAYERS; i++ ) {
		coopUserInfo[i].Clear();
	}

	if ( guiMainMenu_MapList != NULL ) {
		guiMainMenu_MapList->Shutdown();
		uiManager->FreeListGUI( guiMainMenu_MapList );
		guiMainMenu_MapList = NULL;
	}

	Clear();
	Session_ForgetSaveName();
}

/*
===============
idSessionLocal::IsMultiplayer
===============
*/
bool	idSessionLocal::IsMultiplayer() {
	return idAsyncNetwork::IsActive();
}

/*
================
idSessionLocal::StartWipe

Draws and captures the current state, then starts a wipe with that image
================
*/
void idSessionLocal::StartWipe( const char *_wipeMaterial, bool hold ) {
	// libretro: when a savestate restore is running synchronously inside
	// retro_unserialize(), no rendering may happen - we are mid-frontend-
	// call with all screen updates suppressed, so the Draw()+capture below
	// would execute the backend against suppressed frame state and leave
	// the wipe holding stale vertex-cache handles (observed as a
	// 'bad vertCache_t' fatal on models/wipes/* right after restoring
	// from the main menu). The wipe is purely cosmetic; skip it.
	if ( retro_savestate_active ) {
		wipeStopTime = 0;
		wipeHold = false;
		return;
	}
#if defined(BOOM3_VR)
	// In VR the wipe has no screen to fade: its 2D quad lands on the UI
	// layer, which in play is the panel in front of the face, and the
	// capture reads the eye layer rather than the loading panel - a blank
	// box that hangs in view for com_wipeSeconds after every load.
	if ( VR_Active() ) {
		wipeStopTime = 0;
		wipeHold = false;
		return;
	}
#endif

	console->Close();

	// render the current screen into a texture for the wipe model
	renderSystem->CropRenderSize( 640, 480, true );

	Draw();

	renderSystem->CaptureRenderToImage( "_scratch");
	renderSystem->UnCrop();

	wipeMaterial = declManager->FindMaterial( _wipeMaterial, false );

	wipeStartTime = Core_Milliseconds();
	wipeStopTime = wipeStartTime + com_wipeSeconds.GetFloat() * 1000.0f;
	wipeHold = hold;
}

/*
================
idSessionLocal::CompleteWipe
================
*/
void idSessionLocal::CompleteWipe() {
	if ( com_ticNumber == 0 ) {
		// if the tic counting hasn't started, we would hang here
		wipeStopTime = 0;
		UpdateScreen( true );
		return;
	}
	// libretro: Core_Milliseconds() is frame-quantized and does not advance
	// within retro_run(), so a wall-time wait would never terminate. The
	// wipe is purely cosmetic; finish it immediately with a single update.
	wipeStopTime = 0;
	UpdateScreen( true );
}


/*
================
idSessionLocal::ShowLoadingGui
================
*/
void idSessionLocal::ShowLoadingGui() {
	if ( retro_savestate_active ) {
		/*
		   Pure latency for a savestate restore, and worse than latency:
		   the ten forced frames advance com_frameTime through
		   Com_UpdateFrameTime, perturbing timing state the restored
		   game is about to depend on. UpdateScreen is already a no-op
		   under savestates; the animation this loop exists to play is
		   never seen. Skip the whole thing.
		*/
		return;
	}
	if ( com_ticNumber == 0 ) {
		return;
	}
	console->Close();

	// Try and prevent the while loop from being skipped over (long hitch on the main thread?)
	// libretro: time does not advance within retro_run(), so bound this loop
	// by iterations only (the wall-time condition would spin forever).
	int force = 10;
	while ( force-- > 0 ) {
		Com_UpdateFrameTime(); // DG: put updating com_frameTime into a function
		session->Frame();
		session->UpdateScreen( false );
	}
}



/*
================
idSessionLocal::ClearWipe
================
*/
void idSessionLocal::ClearWipe( void ) {
	wipeHold = false;
	wipeStopTime = 0;
	wipeStartTime = 16;
}

/*
================
Session_TestGUI_f
================
*/
static void Session_TestGUI_f( const idCmdArgs &args ) {
	sessLocal.TestGUI( args.Argv(1) );
}

/*
================
idSessionLocal::TestGUI
================
*/
void idSessionLocal::TestGUI( const char *guiName ) {
	if ( guiName && *guiName ) {
		guiTest = uiManager->FindGui( guiName, true, false, true );
	} else {
		guiTest = NULL;
	}
}

/*
================
FindUnusedFileName
================
*/
static idStr FindUnusedFileName( const char *format ) {
	int i;
	char	filename[1024];

	for ( i = 0 ; i < 999 ; i++ ) {
		sprintf( filename, format, i );
		int len = fileSystem->ReadFile( filename, NULL, NULL );
		if ( len <= 0 ) {
			return filename;	// file doesn't exist
		}
	}

	return filename;
}

/*
================
Session_DemoShot_f
================
*/
static void Session_DemoShot_f( const idCmdArgs &args ) {
	if ( args.Argc() != 2 ) {
		idStr filename = FindUnusedFileName( "demos/shot%03i.demo" );
		sessLocal.DemoShot( filename );
	} else {
		sessLocal.DemoShot( va( "demos/shot_%s.demo", args.Argv(1) ) );
	}
}

#ifndef	ID_DEDICATED
/*
================
Session_RecordDemo_f
================
*/
static void Session_RecordDemo_f( const idCmdArgs &args ) {
	if ( args.Argc() != 2 ) {
		idStr filename = FindUnusedFileName( "demos/demo%03i.demo" );
		sessLocal.StartRecordingRenderDemo( filename );
	} else {
		sessLocal.StartRecordingRenderDemo( va( "demos/%s.demo", args.Argv(1) ) );
	}
}

/*
================
Session_CompressDemo_f
================
*/
static void Session_CompressDemo_f( const idCmdArgs &args ) {
	if ( args.Argc() == 2 ) {
		sessLocal.CompressDemoFile( "2", args.Argv(1) );
	} else if ( args.Argc() == 3 ) {
		sessLocal.CompressDemoFile( args.Argv(2), args.Argv(1) );
	} else {
		common->Printf("use: CompressDemo <file> [scheme]\nscheme is the same as com_compressDemo, defaults to 2" );
	}
}

/*
================
Session_StopRecordingDemo_f
================
*/
static void Session_StopRecordingDemo_f( const idCmdArgs &args ) {
	sessLocal.StopRecordingRenderDemo();
}

/*
================
Session_PlayDemo_f
================
*/
static void Session_PlayDemo_f( const idCmdArgs &args ) {
	if ( args.Argc() >= 2 ) {
		sessLocal.StartPlayingRenderDemo( va( "demos/%s", args.Argv(1) ) );
	}
}

/*
================
Session_TimeDemo_f
================
*/
static void Session_TimeDemo_f( const idCmdArgs &args ) {
	if ( args.Argc() >= 2 ) {
		sessLocal.TimeRenderDemo( va( "demos/%s", args.Argv(1) ), ( args.Argc() > 2 ) );
	}
}

/*
================
Session_TimeDemoQuit_f
================
*/
static void Session_TimeDemoQuit_f( const idCmdArgs &args ) {
	sessLocal.TimeRenderDemo( va( "demos/%s", args.Argv(1) ) );
	if ( sessLocal.timeDemo == TD_YES ) {
		// this allows hardware vendors to automate some testing
		sessLocal.timeDemo = TD_YES_THEN_QUIT;
	}
}

/*
================
Session_WriteCmdDemo_f
================
*/
static void Session_WriteCmdDemo_f( const idCmdArgs &args ) {
	if ( args.Argc() == 1 ) {
		idStr	filename = FindUnusedFileName( "demos/cmdDemo%03i.cdemo" );
		sessLocal.WriteCmdDemo( filename );
	} else if ( args.Argc() == 2 ) {
		sessLocal.WriteCmdDemo( va( "demos/%s.cdemo", args.Argv( 1 ) ) );
	} else {
		common->Printf( "usage: writeCmdDemo [demoName]\n" );
	}
}

/*
================
Session_PlayCmdDemo_f
================
*/
static void Session_PlayCmdDemo_f( const idCmdArgs &args ) {
	sessLocal.StartPlayingCmdDemo( args.Argv(1) );
}

/*
================
Session_TimeCmdDemo_f
================
*/
static void Session_TimeCmdDemo_f( const idCmdArgs &args ) {
	sessLocal.TimeCmdDemo( args.Argv(1) );
}
#endif

/*
================
Session_Disconnect_f
================
*/
static void Session_Disconnect_f( const idCmdArgs &args ) {
	sessLocal.Stop();
	sessLocal.StartMenu();
	if ( soundSystem ) {
		soundSystem->SetMute( false );
	}
}

#ifndef	ID_DEDICATED
/*
================
Session_ExitCmdDemo_f
================
*/
static void Session_ExitCmdDemo_f( const idCmdArgs &args ) {
	if ( !sessLocal.cmdDemoFile ) {
		common->Printf( "not reading from a cmdDemo\n" );
		return;
	}
	fileSystem->CloseFile( sessLocal.cmdDemoFile );
	common->Printf( "Command demo exited at logIndex %i\n", sessLocal.logIndex );
	sessLocal.cmdDemoFile = NULL;
}
#endif

/*
================
idSessionLocal::StartRecordingRenderDemo
================
*/
void idSessionLocal::StartRecordingRenderDemo( const char *demoName ) {
	if ( writeDemo ) {
		// allow it to act like a toggle
		StopRecordingRenderDemo();
		return;
	}

	if ( !demoName[0] ) {
		common->Printf( "idSessionLocal::StartRecordingRenderDemo: no name specified\n" );
		return;
	}

	console->Close();

	writeDemo = new idDemoFile;
	if ( !writeDemo->OpenForWriting( demoName ) ) {
		common->Printf( "error opening %s\n", demoName );
		delete writeDemo;
		writeDemo = NULL;
		return;
	}

	common->Printf( "recording to %s\n", writeDemo->GetName() );

	writeDemo->WriteInt( DS_VERSION );
	writeDemo->WriteInt( RENDERDEMO_VERSION );

	// if we are in a map already, dump the current state
	sw->StartWritingDemo( writeDemo );
	rw->StartWritingDemo( writeDemo );
}

/*
================
idSessionLocal::StopRecordingRenderDemo
================
*/
void idSessionLocal::StopRecordingRenderDemo() {
	if ( !writeDemo ) {
		common->Printf( "idSessionLocal::StopRecordingRenderDemo: not recording\n" );
		return;
	}
	sw->StopWritingDemo();
	rw->StopWritingDemo();

	writeDemo->Close();
	common->Printf( "stopped recording %s.\n", writeDemo->GetName() );
	delete writeDemo;
	writeDemo = NULL;
}

/*
================
idSessionLocal::StopPlayingRenderDemo

Reports timeDemo numbers and finishes any avi recording
================
*/
void idSessionLocal::StopPlayingRenderDemo() {
	if ( !readDemo ) {
		timeDemo = TD_NO;
		return;
	}

	// Record the stop time before doing anything that could be time consuming
	int timeDemoStopTime = Core_Milliseconds();


	readDemo->Close();

	sw->StopAllSounds();
	soundSystem->SetPlayingSoundWorld( menuSoundWorld );

	common->Printf( "stopped playing %s.\n", readDemo->GetName() );
	delete readDemo;
	readDemo = NULL;

	if ( timeDemo ) {
		// report the stats
		float	demoSeconds = ( timeDemoStopTime - timeDemoStartTime ) * 0.001f;
		float	demoFPS = numDemoFrames / demoSeconds;
		idStr	message = va( "%i frames rendered in %3.1f seconds = %3.1f fps\n", numDemoFrames, demoSeconds, demoFPS );

		common->Printf( "%s", message.c_str() );
		if ( timeDemo == TD_YES_THEN_QUIT ) {
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "quit\n" );
		} else {
			soundSystem->SetMute( true );
			MessageBox( MSG_OK, message, "Time Demo Results", true );
			soundSystem->SetMute( false );
		}
		timeDemo = TD_NO;
	}
}

/*
================
idSessionLocal::DemoShot

A demoShot is a single frame demo
================
*/
void idSessionLocal::DemoShot( const char *demoName ) {
	StartRecordingRenderDemo( demoName );

	// force draw one frame
	UpdateScreen();

	StopRecordingRenderDemo();
}

/*
================
idSessionLocal::StartPlayingRenderDemo
================
*/
void idSessionLocal::StartPlayingRenderDemo( idStr demoName ) {
	if ( !demoName[0] ) {
		common->Printf( "idSessionLocal::StartPlayingRenderDemo: no name specified\n" );
		return;
	}

	// make sure localSound / GUI intro music shuts up
	sw->StopAllSounds();
	sw->PlayShaderDirectly( "", 0 );
	menuSoundWorld->StopAllSounds();
	menuSoundWorld->PlayShaderDirectly( "", 0 );

	// exit any current game
	Stop();

	// automatically put the console away
	console->Close();

	// bring up the loading screen manually, since demos won't
	// call ExecuteMapChange()
	guiLoading = uiManager->FindGui( com_quake4 ? "guis/loading/generic.gui" : "guis/map/loading.gui", true, false, true );
	guiLoading->SetStateString( "demo", common->GetLanguageDict()->GetString( "#str_02087" ) );
	readDemo = new idDemoFile;
	demoName.DefaultFileExtension( ".demo" );
	if ( !readDemo->OpenForReading( demoName ) ) {
		common->Printf( "couldn't open %s\n", demoName.c_str() );
		delete readDemo;
		readDemo = NULL;
		Stop();
		StartMenu();
		soundSystem->SetMute( false );
		return;
	}

	insideExecuteMapChange = true;
	UpdateScreen();
	insideExecuteMapChange = false;
	guiLoading->SetStateString( "demo", "" );

	// setup default render demo settings
	// that's default for <= Doom3 v1.1
	renderdemoVersion = 1;
	savegameVersion = 16;

	AdvanceRenderDemo( true );

	numDemoFrames = 1;

	lastDemoTic = -1;
	timeDemoStartTime = Core_Milliseconds();
}

/*
================
idSessionLocal::TimeRenderDemo
================
*/
void idSessionLocal::TimeRenderDemo( const char *demoName, bool twice ) {
	idStr demo = demoName;

	// no sound in time demos
	soundSystem->SetMute( true );

	StartPlayingRenderDemo( demo );

	if ( twice && readDemo ) {
		// cycle through once to precache everything
		guiLoading->SetStateString( "demo", common->GetLanguageDict()->GetString( "#str_04852" ) );
		guiLoading->StateChanged( com_frameTime );
		while ( readDemo ) {
			insideExecuteMapChange = true;
			UpdateScreen();
			insideExecuteMapChange = false;
			AdvanceRenderDemo( true );
		}
		guiLoading->SetStateString( "demo", "" );
		StartPlayingRenderDemo( demo );
	}


	if ( !readDemo ) {
		return;
	}

	timeDemo = TD_YES;
}




/*
================
idSessionLocal::CompressDemoFile
================
*/
void idSessionLocal::CompressDemoFile( const char *scheme, const char *demoName ) {
	idStr	fullDemoName = "demos/";
	fullDemoName += demoName;
	fullDemoName.DefaultFileExtension( ".demo" );
	idStr compressedName = fullDemoName;
	compressedName.StripFileExtension();
	compressedName.Append( "_compressed.demo" );

	int savedCompression = cvarSystem->GetCVarInteger("com_compressDemos");
	bool savedPreload = cvarSystem->GetCVarBool("com_preloadDemos");
	cvarSystem->SetCVarBool( "com_preloadDemos", false );
	cvarSystem->SetCVarInteger("com_compressDemos", atoi(scheme) );

	idDemoFile demoread, demowrite;
	if ( !demoread.OpenForReading( fullDemoName ) ) {
		common->Printf( "Could not open %s for reading\n", fullDemoName.c_str() );
		return;
	}
	if ( !demowrite.OpenForWriting( compressedName ) ) {
		common->Printf( "Could not open %s for writing\n", compressedName.c_str() );
		demoread.Close();
		cvarSystem->SetCVarBool( "com_preloadDemos", savedPreload );
		cvarSystem->SetCVarInteger("com_compressDemos", savedCompression);
		return;
	}
	common->SetRefreshOnPrint( true );
	common->Printf( "Compressing %s to %s...\n", fullDemoName.c_str(), compressedName.c_str() );

	static const int bufferSize = 65535;
	char buffer[bufferSize];
	int bytesRead;
	while ( 0 != (bytesRead = demoread.Read( buffer, bufferSize ) ) ) {
		demowrite.Write( buffer, bytesRead );
		common->Printf( "." );
	}

	demoread.Close();
	demowrite.Close();

	cvarSystem->SetCVarBool( "com_preloadDemos", savedPreload );
	cvarSystem->SetCVarInteger("com_compressDemos", savedCompression);

	common->Printf( "Done\n" );
	common->SetRefreshOnPrint( false );

}


/*
===============
idSessionLocal::StartNewGame
===============
*/
void idSessionLocal::StartNewGame( const char *mapName, bool devmap ) {
#ifdef	ID_DEDICATED
	common->Printf( "Dedicated servers cannot start singleplayer games.\n" );
	return;
#else
#if ID_ENFORCE_KEY
	// strict check. don't let a game start without a definitive answer
	if ( !CDKeysAreValid( true ) ) {
		bool prompt = true;
		if ( MaybeWaitOnCDKey() ) {
			// check again, maybe we just needed more time
			if ( CDKeysAreValid( true ) ) {
				// can continue directly
				prompt = false;
			}
		}
		if ( prompt ) {
			cmdSystem->BufferCommandText( CMD_EXEC_NOW, "promptKey force" );
			cmdSystem->ExecuteCommandBuffer();
		}
	}
#endif
	if ( idAsyncNetwork::server.IsActive() ) {
		common->Printf("Server running, use si_map / serverMapRestart\n");
		return;
	}
	if ( idAsyncNetwork::client.IsActive() ) {
		common->Printf("Client running, disconnect from server first\n");
		return;
	}

	if ( !devmap ) {
		cvarSystem->SetCVarString( "si_entityFilter", "" );
	}

	// clear the userInfo so the player starts out with the defaults
	mapSpawnData.userInfo[0].Clear();
	mapSpawnData.persistentPlayerInfo[0].Clear();
	mapSpawnData.userInfo[0] = *cvarSystem->MoveCVarsToDict( CVAR_USERINFO );

	mapSpawnData.serverInfo.Clear();
	mapSpawnData.serverInfo = *cvarSystem->MoveCVarsToDict( CVAR_SERVERINFO );
	mapSpawnData.serverInfo.Set( "si_gameType", "singleplayer" );

	// set the devmap key so any play testing items will be given at
	// spawn time to set approximately the right weapons and ammo
	if(devmap) {
		mapSpawnData.serverInfo.Set( "devmap", "1" );
	}

	mapSpawnData.syncedCVars.Clear();
	mapSpawnData.syncedCVars = *cvarSystem->MoveCVarsToDict( CVAR_NETWORKSYNC );

	MoveToNewMap( mapName );
#endif
}

/*
===============
idSessionLocal::GetAutoSaveName
===============
*/
idStr idSessionLocal::GetAutoSaveName( const char *mapName ) const {
	const idDecl *mapDecl = declManager->FindType( DECL_MAPDEF, mapName, false );
	const idDeclEntityDef *mapDef = static_cast<const idDeclEntityDef *>( mapDecl );
	if ( mapDef ) {
		mapName = common->GetLanguageDict()->GetString( mapDef->dict.GetString( "name", mapName ) );
	}
	// Fixme: Localization
	return va( "^3AutoSave:^0 %s", mapName );
}

/*
===============
idSessionLocal::MoveToNewMap

Leaves the existing userinfo and serverinfo
===============
*/
void idSessionLocal::MoveToNewMap( const char *mapName ) {
	mapSpawnData.serverInfo.Set( "si_map", mapName );

	// Incremental (non-blocking) load: kick off the phased load and return.
	// The load runs one phase per frame from Frame() so retro_run() returns
	// every frame during the load instead of blocking for the whole thing.
	// The beginning-of-level autosave and SetGUI are deferred to load
	// completion - Frame() runs them via FinishAsyncMapLoad() when
	// AdvanceMapLoad() finishes.
	mapLoadPendingAutosave = ( linkGame == LINK_NONE && !com_disableAutoSaves.GetBool() && !mapSpawnData.serverInfo.GetBool("devmap") );
	mapLoadAutosaveMapName = mapName;
	BeginMapChangeAsync();
}

/*
==============
SaveCmdDemoFromFile
==============
*/
void idSessionLocal::SaveCmdDemoToFile( idFile *file ) {

	mapSpawnData.serverInfo.WriteToFileHandle( file );

	for ( int i = 0 ; i < MAX_ASYNC_CLIENTS ; i++ ) {
		mapSpawnData.userInfo[i].WriteToFileHandle( file );
		mapSpawnData.persistentPlayerInfo[i].WriteToFileHandle( file );
	}

	file->Write( &mapSpawnData.mapSpawnUsercmd, sizeof( mapSpawnData.mapSpawnUsercmd ) );

	if ( numClients < 1 ) {
		numClients = 1;
	}
	file->Write( loggedUsercmds, numClients * logIndex * sizeof( loggedUsercmds[0] ) );
}

/*
==============
idSessionLocal::LoadCmdDemoFromFile
==============
*/
void idSessionLocal::LoadCmdDemoFromFile( idFile *file ) {

	mapSpawnData.serverInfo.ReadFromFileHandle( file );

	for ( int i = 0 ; i < MAX_ASYNC_CLIENTS ; i++ ) {
		mapSpawnData.userInfo[i].ReadFromFileHandle( file );
		mapSpawnData.persistentPlayerInfo[i].ReadFromFileHandle( file );
	}
	file->Read( &mapSpawnData.mapSpawnUsercmd, sizeof( mapSpawnData.mapSpawnUsercmd ) );
}

/*
==============
idSessionLocal::WriteCmdDemo

Dumps the accumulated commands for the current level.
This should still work after disconnecting from a level
==============
*/
void idSessionLocal::WriteCmdDemo( const char *demoName, bool save ) {

	if ( !demoName[0] ) {
		common->Printf( "idSessionLocal::WriteCmdDemo: no name specified\n" );
		return;
	}

	idStr statsName;
	if (save) {
		statsName = demoName;
		statsName.StripFileExtension();
		statsName.DefaultFileExtension(".stats");
	}

	common->Printf( "writing save data to %s\n", demoName );

	idFile *cmdDemoFile = fileSystem->OpenFileWrite( demoName );
	if ( !cmdDemoFile ) {
		common->Printf( "Couldn't open for writing %s\n", demoName );
		return;
	}

	if ( save ) {
		cmdDemoFile->Write( &logIndex, sizeof( logIndex ) );
	}

	SaveCmdDemoToFile( cmdDemoFile );

	if ( save ) {
		idFile *statsFile = fileSystem->OpenFileWrite( statsName );
		if ( statsFile ) {
			statsFile->Write( &statIndex, sizeof( statIndex ) );
			statsFile->Write( loggedStats, numClients * statIndex * sizeof( loggedStats[0] ) );
			fileSystem->CloseFile( statsFile );
		}
	}

	fileSystem->CloseFile( cmdDemoFile );
}

/*
===============
idSessionLocal::FinishCmdLoad
===============
*/
void idSessionLocal::FinishCmdLoad() {
}

/*
===============
idSessionLocal::StartPlayingCmdDemo
===============
*/
void idSessionLocal::StartPlayingCmdDemo(const char *demoName) {
	// exit any current game
	Stop();

	idStr fullDemoName = "demos/";
	fullDemoName += demoName;
	fullDemoName.DefaultFileExtension( ".cdemo" );
	cmdDemoFile = fileSystem->OpenFileRead(fullDemoName);

	if ( cmdDemoFile == NULL ) {
		common->Printf( "Couldn't open %s\n", fullDemoName.c_str() );
		return;
	}

	guiLoading = uiManager->FindGui( com_quake4 ? "guis/loading/generic.gui" : "guis/map/loading.gui", true, false, true );
	//cmdDemoFile->Read(&loadGameTime, sizeof(loadGameTime));

	LoadCmdDemoFromFile(cmdDemoFile);

	// start the map
	ExecuteMapChange();

	cmdDemoFile = fileSystem->OpenFileRead(fullDemoName);

	// have to do this twice as the execmapchange clears the cmddemofile
	LoadCmdDemoFromFile(cmdDemoFile);

	// run one frame to get the view angles correct
	RunGameTic();
}

/*
===============
idSessionLocal::TimeCmdDemo
===============
*/
void idSessionLocal::TimeCmdDemo( const char *demoName ) {
	StartPlayingCmdDemo( demoName );
	ClearWipe();
	UpdateScreen();

	int		startTime = Core_Milliseconds();
	int		count = 0;
	int		minuteStart, minuteEnd;
	float	sec;

	// run all the frames in sequence
	minuteStart = startTime;

	while( cmdDemoFile ) {
		RunGameTic();
		count++;

		if ( count / 3600 != ( count - 1 ) / 3600 ) {
			minuteEnd = Core_Milliseconds();
			sec = ( minuteEnd - minuteStart ) / 1000.0;
			minuteStart = minuteEnd;
			common->Printf( "minute %i took %3.1f seconds\n", count / 3600, sec );
			UpdateScreen();
		}
	}

	int		endTime = Core_Milliseconds();
	sec = ( endTime - startTime ) / 1000.0;
	common->Printf( "%i seconds of game, replayed in %5.1f seconds\n", count / 60, sec );
}

// What an image of the game (idlib/Heap.h) has of the session, by its number
typedef struct {
	int				ticNumber, ticPhase;
	int				latchedTicNumber, lastGameTic, timeHitch;
	int				logIndex, statIndex;
	bool			syncNextGameFrame;
	const idMaterial *wipeMaterial;
	unsigned		wipeStartTime, wipeStopTime;
	bool			wipeHold;
	idSoundSystemLocal::image_t sound;
	cmdImage_t		commands;
	idFile_Memory	input;
} sessImage_t;
static sessImage_t	sess_images[ MEM_IMAGES ];

/*
===============
idSessionLocal::UnloadMap

Performs cleanup that needs to happen between maps, or when a
game is exited.
Exits with mapSpawned = false
===============
*/
void idSessionLocal::UnloadMap() {
	ImageForget();
	for ( int i = 0; i < MEM_IMAGES; i++ ) {
		sess_images[i].input.Clear( true );
		sess_images[i].commands.text.Clear();
		sess_images[i].commands.tokenized.Clear();
	}
	StopPlayingRenderDemo();

	// end the current map in the game
	if ( game ) {
		game->MapShutdown();
	}
	viewMapActive = false;

	if ( cmdDemoFile ) {
		fileSystem->CloseFile( cmdDemoFile );
		cmdDemoFile = NULL;
	}

	if ( writeDemo ) {
		StopRecordingRenderDemo();
	}

	mapSpawned = false;

	// DG: that state needs to be reset now
	Sys_SetInteractiveIngameGuiActive( false, NULL );
}

/*
===============
idSessionLocal::LoadLoadingGui
===============
*/
void idSessionLocal::LoadLoadingGui( const char *mapName ) {
	if ( retro_savestate_active ) {
		// no frame is ever presented during a savestate restore, so
		// loading a loading screen is wasted parse time per restore
		guiLoading = NULL;
		return;
	}

	// load / program a gui to stay up on the screen while loading
	idStr stripped = mapName;
	stripped.StripFileExtension();
	stripped.StripPath();

	char guiMap[ MAX_STRING_CHARS ];
	idStr::Copynz( guiMap, va( "guis/map/%s.gui", stripped.c_str() ), MAX_STRING_CHARS );
	// give the gamecode a chance to override
	game->GetMapLoadingGUI( guiMap );

	const idDecl *mapDecl = com_quake4 ? declManager->FindType( DECL_MAPDEF, mapName, false ) : NULL;
	const idDict *mapDef = mapDecl ? &static_cast<const idDeclEntityDef *>( mapDecl )->dict : NULL;
	if ( mapDef && mapDef->GetString( "loadgui" )[0] ) {
		idStr::Copynz( guiMap, mapDef->GetString( "loadgui" ), sizeof( guiMap ) );
	}

	if ( uiManager->CheckGui( guiMap ) ) {
		guiLoading = uiManager->FindGui( guiMap, true, false, true );
	} else {
		guiLoading = uiManager->FindGui( com_quake4 ? "guis/loading/generic.gui" : "guis/map/loading.gui", true, false, true );
	}
	if ( !guiLoading ) {
		return;		// none for this map in the data, and no general one
	}
	guiLoading->SetStateFloat( "map_loading", 0.0f );
	if ( com_quake4 ) {
		// one page for all of them, with the level's own picture and name
		guiLoading->SetStateString( "loading_bkgnd", mapDef ? mapDef->GetString( "loadimage", "gfx/guis/loadscreens/generic" ) : "gfx/guis/loadscreens/generic" );
		guiLoading->SetStateString( "loading_levelname", mapDef ? common->GetLanguageDict()->GetString( mapDef->GetString( "name" ) ) : mapName );
	}
}

/*
===============
idSessionLocal::GetBytesNeededForMapLoad
===============
*/
int idSessionLocal::GetBytesNeededForMapLoad( const char *mapName ) {
	const idDecl *mapDecl = declManager->FindType( DECL_MAPDEF, mapName, false );
	const idDeclEntityDef *mapDef = static_cast<const idDeclEntityDef *>( mapDecl );
	if ( mapDef ) {
		return mapDef->dict.GetInt( va("size%d", Max( 0, com_machineSpec.GetInteger() ) ) );
	} else {
		if ( com_machineSpec.GetInteger() < 2 ) {
			return 200 * 1024 * 1024;
		} else {
			return 400 * 1024 * 1024;
		}
	}
}

/*
===============
idSessionLocal::SetBytesNeededForMapLoad
===============
*/
void idSessionLocal::SetBytesNeededForMapLoad( const char *mapName, int bytesNeeded ) {
	idDecl *mapDecl = const_cast<idDecl *>(declManager->FindType( DECL_MAPDEF, mapName, false ));
	idDeclEntityDef *mapDef = static_cast<idDeclEntityDef *>( mapDecl );

	if ( com_updateLoadSize.GetBool() && mapDef ) {
		// we assume that if com_updateLoadSize is true then the file is writable

		mapDef->dict.SetInt( va("size%d", com_machineSpec.GetInteger()), bytesNeeded );

		idStr declText = "\nmapDef ";
		declText += mapDef->GetName();
		declText += " {\n";
		for (int i=0; i<mapDef->dict.GetNumKeyVals(); i++) {
			const idKeyValue *kv = mapDef->dict.GetKeyVal( i );
			if ( kv && (kv->GetKey().Cmp("classname") != 0 ) ) {
				declText += "\t\"" + kv->GetKey() + "\"\t\t\"" + kv->GetValue() + "\"\n";
			}
		}
		declText += "}";
		mapDef->SetText( declText );
		mapDef->ReplaceSourceFileText();
	}
}

/*
===============
idSessionLocal::ExecuteMapChange

Performs the initialization of a game based on mapSpawnData, used for both single
player and multiplayer, but not for renderDemos, which don't
create a game at all.
Exits with mapSpawned = true
===============
*/
void idSessionLocal::ExecuteMapChange( bool noFadeWipe ) {
	// Classic synchronous path: run every phase back-to-back. Behavior is
	// identical to before the phase split - this still blocks retro_run for
	// the whole load. The incremental (non-blocking) path is
	// BeginMapChangeAsync()/AdvanceMapLoad(), which runs one phase per frame.
	mapLoadNoFadeWipe = noFadeWipe;
	MapLoad_Begin();
	MapLoad_Geometry();
	MapLoad_Spawn();
	while ( MapLoad_SpawnPump() ) {
	}
	MapLoad_SpawnPlayers();
	MapLoad_Media();
	MapLoad_Warmup();
	MapLoad_Done();
}

/*
===============
idSessionLocal::BeginMapChangeAsync

libretro: start a deferred, non-blocking map change. Sets up the first
phase; AdvanceMapLoad() runs one phase per frame so retro_run() returns
every frame during the load.
===============
*/
void idSessionLocal::BeginMapChangeAsync( bool noFadeWipe ) {
	mapLoadNoFadeWipe = noFadeWipe;
	mapLoadPhase = LOAD_BEGIN;
}

// The work of a load is counted in microseconds of a slow computer, one
// that takes three times as long as an ordinary one: a frame of it is
// about a frame of the display there.
static const int MAPLOAD_FRAME_BUDGET	= 45000;
static const int MAPLOAD_PHASE_COST		= 3000;		// one of the short ones
static const int MAPLOAD_PUMP_COST		= 500;		// a call of the spawn pump
static const int MAPLOAD_READ_RATE		= 60;		// bytes read as it spawns things

/*
===============
idSessionLocal::AdvanceMapLoad

Runs the current load phase, or a piece of it, and advances to the next.
Returns true while a load is still in progress, false when finished. What it
took is off mapLoadBudget; the phases that are one long piece, and those the
loading screen is to be seen after, take all of it.
===============
*/
bool idSessionLocal::AdvanceMapLoad() {
	const int budget = mapLoadBudget;
	mapLoadBudget = 0;
	switch ( mapLoadPhase ) {
	case LOAD_IDLE:
		return false;
	case LOAD_BEGIN:
		MapLoad_Begin();
		mapLoadPhase = LOAD_GEOMETRY;
		return true;
	case LOAD_GEOMETRY:
		MapLoad_Geometry();
		mapLoadPhase = LOAD_MAP;
		return true;
	case LOAD_MAP:
		game->ReadMap( mapLoadFullMapName + ".map" );
		mapLoadPhase = LOAD_SPAWN;
		return true;
	case LOAD_SPAWN:
		MapLoad_Spawn();
		mapLoadPhase = LOAD_SPAWN_PUMP;
		return true;
	case LOAD_SPAWN_PUMP:
		// spawn a bounded batch of entities this frame; stay in this phase
		// until the game has populated the whole map, so retro_run() keeps
		// returning during the (formerly 3.4s-blocking) spawn.
		mapLoadBudget = budget;
		if ( MapLoad_SpawnPump() ) {
			return true;	// more entities remain
		}
		// a long piece again, so not on top of what this frame has done
		mapLoadBudget = 0;
		mapLoadPhase = LOAD_SPAWN_PLAYERS;
		return true;
	case LOAD_SPAWN_PLAYERS:
		MapLoad_SpawnPlayers();
		mapLoadPhase = LOAD_SOUND;
		return true;
	case LOAD_SOUND:
		MapLoad_SoundStart();
		mapLoadBudget = budget - MAPLOAD_PHASE_COST;
		mapLoadPhase = LOAD_SOUND_PUMP;
		return true;
	case LOAD_SOUND_PUMP:
		// load a bounded number of sound samples this frame (decode + sinc
		// resample); stay here until every referenced sample is resident so
		// retro_run() keeps returning during the (formerly blocking) sound load.
		mapLoadBudget = budget;
		if ( MapLoad_SoundPump() ) {
			return true;	// more samples remain, come back next frame
		}
		mapLoadBudget -= MAPLOAD_PHASE_COST;
		MapLoad_SoundFinish();
		mapLoadPhase = LOAD_MEDIA;
		return true;
	case LOAD_MEDIA:
		MapLoad_MediaStart();
		mapLoadBudget = budget - MAPLOAD_PHASE_COST;
		mapLoadPhase = LOAD_MEDIA_PUMP;
		return true;
	case LOAD_MEDIA_PUMP:
		// load a bounded number of images this frame; stay in this phase
		// until every level image is loaded, so retro_run() keeps returning.
		mapLoadBudget = budget;
		if ( MapLoad_MediaPump() ) {
			return true;	// more images remain, come back next frame
		}
		MapLoad_MediaFinish();
		mapLoadPhase = LOAD_WARMUP;
		return true;
	case LOAD_WARMUP:
		MapLoad_Warmup();
		mapLoadPhase = LOAD_DONE;
		return true;
	case LOAD_DONE:
		MapLoad_Done();
		mapLoadPhase = LOAD_IDLE;
		return false;
	}
	return false;
}

/*
===============
idSessionLocal::DriveAsyncMapLoad

Called once per Frame() while a load is in progress. Runs load phases, and
pieces of them, until a frame's worth of work is done, and returns true (caller should skip game tics and just draw the loading gui). On
the frame the load finishes, runs the deferred post-load action and returns
false so normal gameplay resumes next frame.
===============
*/
bool idSessionLocal::DriveAsyncMapLoad() {
	if ( !MapLoadInProgress() ) {
		return false;
	}

	// Re-entrancy guard: several load phases call session->Frame() internally
	// (ShowLoadingGui()'s spin loop, the warmup screen-updates). Those nested
	// Frame() calls must NOT drive another phase, or the whole load would run
	// recursively inside one phase and defeat the incremental design. When
	// already inside a phase, just report "loading" so the caller draws the
	// gui and returns, without advancing.
	if ( mapLoadInsidePhase ) {
		return true;
	}

	mapLoadInsidePhase = true;
	// As much as makes a frame of it: a computer that is quick with a piece
	// should not wait for the display between two. How much that is comes
	// from counts, of bytes and entities, and never from a clock, so that a
	// level takes the same frames to load wherever it is loaded.
	bool stillLoading;
	mapLoadBudget = MAPLOAD_FRAME_BUDGET;
	do {
		stillLoading = AdvanceMapLoad();
		if ( !mapLoadInsidePhase ) {
			// Stop() was called from in there
			mapLoadPhase = LOAD_IDLE;
			return false;
		}
		renderSystem->PumpLevelLoad();
	} while ( stillLoading && mapLoadBudget > 0 );
	mapLoadInsidePhase = false;

	if ( !stillLoading ) {
		// load just completed (MapLoad_Done ran); do the deferred post-load work
		FinishAsyncMapLoad();
		return false;
	}
	return true;
}

/*
===============
idSessionLocal::DropMapLoad

Ends a phased load that is not to be finished, before the world it was
loading is shut down: the next frame would go on spawning into it.
===============
*/
void idSessionLocal::DropMapLoad() {
	if ( !MapLoadInProgress() ) {
		return;
	}
	mapLoadPhase = LOAD_IDLE;
	mapLoadInsidePhase = false;
	mapLoadPendingAutosave = false;
	if ( mapLoadPendingSaveGameClose ) {
		mapLoadPendingSaveGameClose = false;
		if ( loadingSaveGame && savegameFile ) {
			fileSystem->CloseFile( savegameFile );
			loadingSaveGame = false;
			savegameFile = NULL;
		}
	}
	// this level is only half there: have all of it loaded if it is next
	currentMapName.Clear();
	renderSystem->DropLevelLoad();
}

/*
===============
idSessionLocal::FinishAsyncMapLoad

Runs the work that MoveToNewMap() would have done right after a synchronous
ExecuteMapChange(): the beginning-of-level autosave and clearing the gui.
===============
*/
void idSessionLocal::FinishAsyncMapLoad() {
	if ( mapLoadPendingAutosave ) {
		mapLoadPendingAutosave = false;
		idStr saveFileName = "Autosave_";
		saveFileName += mapLoadAutosaveMapName;
		SaveGame( GetAutoSaveName( mapLoadAutosaveMapName.c_str() ), true, saveFileName );
	}

	// A deferred loadgame kept savegameFile open across the load phases (it is
	// read during LOAD_SPAWN); now that every phase has completed, close it and
	// clear the load-from-savegame state, mirroring the tail of LoadGame().
	if ( mapLoadPendingSaveGameClose ) {
		mapLoadPendingSaveGameClose = false;
		if ( loadingSaveGame && savegameFile ) {
			fileSystem->CloseFile( savegameFile );
			loadingSaveGame = false;
			savegameFile = NULL;
		}
	}

	SetGUI( NULL, NULL );
}

/*
===============
idSessionLocal::MapLoad_Begin
Phase 1: shut down the old map, begin level load, bring up the loading GUI.
===============
*/
/*
===============
idSessionLocal::MapLoadPhaseMark

Called at the END of each load phase with its name: appends
"name Nms(probe/pak/view/cached)" to the report and re-arms the phase clock
and I/O census for the next phase. Works identically under the
synchronous driver and AdvanceMapLoad's one-phase-per-frame driver,
because the phases themselves call it.
===============
*/
void idSessionLocal::MapLoadPhaseMark( const char *phase ) {
	/* A real clock, not Core_Milliseconds.  That one is derived from the
	   frame counter - base plus frames over rate - so it advances only
	   when a frame does, and every phase here runs in its own frame.  A
	   phase that burned two hundred milliseconds of CPU and one that
	   burned two both reported one frame period, which is the one thing
	   this report exists to tell apart. */
	int now = (int)( Core_RealMicroseconds() / 1000 );
	int probes, paks, views, cached;
	fileSystem->GetIOStats( probes, paks, views, cached );
	fileSystem->ResetIOStats();
	mapLoadPhaseReport += va( " %s %dms(%d/%d/%d/%d)", phase, now - mapLoadPhaseStartMs, probes, paks, views, cached );
	mapLoadPhaseStartMs = now;
}

void idSessionLocal::MapLoad_Begin() {
	mapLoadTotalStartMs = mapLoadPhaseStartMs = (int)( Core_RealMicroseconds() / 1000 );
	mapLoadPhaseReport = "";
	fileSystem->ResetIOStats();

	bool noFadeWipe = mapLoadNoFadeWipe;

	// extract the map name from serverinfo
	mapLoadMapString = mapSpawnData.serverInfo.GetString( "si_map" );

	mapLoadFullMapName = "maps/";
	mapLoadFullMapName += mapLoadMapString;
	mapLoadFullMapName.StripFileExtension();

	// the level's own files, the big ones, can be read while the old map goes
	if ( mapLoadFullMapName != currentMapName ) {
		static const char *mapFiles[] = { "proc", "map", "cm", "aas48", "aas96", "aas32" };
		for ( int i = 0; i < (int)( sizeof( mapFiles ) / sizeof( mapFiles[0] ) ); i++ ) {
			fileSystem->PrefetchFile( va( "%s.%s", mapLoadFullMapName.c_str(), mapFiles[i] ) );
		}
	}

	// close console and remove any prints from the notify lines
	console->Close();

	if ( IsMultiplayer() ) {
		// make sure the mp GUI isn't up, or when players get back in the
		// map, mpGame's menu and the gui will be out of sync.
		SetGUI( NULL, NULL );
	}

	// mute sound
	soundSystem->SetMute( true );

	// clear all menu sounds
	menuSoundWorld->ClearAllSoundEmitters();

	// what a Quake 4 level faded out stays with it, and is heard again in the next
	for ( int i = 0; com_quake4 && i < SOUND_MAX_CLASSES; i++ ) {
		sw->FadeSoundClasses( i, 0.0f, 0.0f );
	}

	// unpause the game sound world
	// NOTE: we UnPause again later down. not sure this is needed
	if ( sw->IsPaused() ) {
		sw->UnPause();
	}

	if ( !noFadeWipe ) {
		// capture the current screen and start a wipe
		StartWipe( "wipeMaterial", true );

		// immediately complete the wipe to fade out the level transition
		// run the wipe to completion
		CompleteWipe();
	}

	// shut down the existing game if it is running
	UnloadMap();

	// don't do the deferred caching if we are reloading the same map
	if ( mapLoadFullMapName == currentMapName ) {
		mapLoadReloadingSameMap = true;
	} else {
		mapLoadReloadingSameMap = false;
		currentMapName = mapLoadFullMapName;
	}

	// note which media we are going to need to load
	if ( !mapLoadReloadingSameMap ) {
		declManager->BeginLevelLoad();
		renderSystem->BeginLevelLoad();
		soundSystem->BeginLevelLoad();
	}

	uiManager->BeginLevelLoad();
	// a savestate has all in it that the windows of a gui have
	if ( !retro_savestate_active ) {
		uiManager->Reload( true );
	}

	// set the loading gui that we will wipe to
	LoadLoadingGui( mapLoadMapString );

	// cause prints to force screen updates as a pacifier,
	// and draw the loading gui instead of game draws
	insideExecuteMapChange = true;

	// if this works out we will probably want all the sizes in a def file although this solution will
	// work for new maps etc. after the first load. we can also drop the sizes into the default.cfg
	fileSystem->ResetReadCount();
	if ( !mapLoadReloadingSameMap  ) {
		bytesNeededForMapLoad = GetBytesNeededForMapLoad( mapLoadMapString.c_str() );
	} else {
		bytesNeededForMapLoad = 30 * 1024 * 1024;
	}

	ClearWipe();

	// let the loading gui spin for 1 second to animate out
	ShowLoadingGui();

	// note any warning prints that happen during the load process
	common->ClearWarnings( mapLoadMapString );

	// if net play, we get the number of clients during mapSpawnInfo processing
	if ( !idAsyncNetwork::IsActive() )
		numClients = linkGame == LINK_COOP ? coopPlayers : 1;

	mapLoadStartTime = Core_Milliseconds();

	common->Printf( "----- Map Initialization -----\n" );
	common->Printf( "Map: %s\n", mapLoadMapString.c_str() );
}

/*
===============
idSessionLocal::MapLoad_Geometry
Phase 2: load all the map geometry.
===============
*/
void idSessionLocal::MapLoad_Geometry() {
	MapLoadPhaseMark( "begin" );
	// let the renderSystem load all the geometry
	if ( !rw->InitFromMap( mapLoadFullMapName ) ) {
		common->Error( "couldn't load %s", mapLoadFullMapName.c_str() );
	}
}

/*
===============
idSessionLocal::MapLoad_Spawn
Phase 3: spawn all entities (from a savegame or a new map) and the players.
===============
*/
void idSessionLocal::MapLoad_Spawn() {
	MapLoadPhaseMark( "geometry" );
	int i;

	// for the synchronous networking we needed to roll the angles over from
	// level to level, but now we can just clear everything
	usercmdGen->InitForNewMap();
	memset( &mapSpawnData.mapSpawnUsercmd, 0, sizeof( mapSpawnData.mapSpawnUsercmd ) );

	// set the user info
	for ( i = 0; i < numClients; i++ ) {
		game->SetUserInfo( i, mapSpawnData.userInfo[i], idAsyncNetwork::client.IsActive(), false );
		game->SetPersistentPlayerInfo( i, mapSpawnData.persistentPlayerInfo[i] );
	}

	// load and spawn all other entities ( from a savegame possibly )
	if ( loadingSaveGame && savegameFile ) {
		if ( game->InitFromSaveGame( mapLoadFullMapName + ".map", rw, sw, savegameFile ) == false ) {
			// If the loadgame failed, restart the map with the player persistent data
			loadingSaveGame = false;
			fileSystem->CloseFile( savegameFile );
			savegameFile = NULL;

			common->Warning( "WARNING: Loading savegame failed, will restart the map with the player persistent data!" );

			game->SetServerInfo( mapSpawnData.serverInfo );
			game->InitFromNewMap( mapLoadFullMapName + ".map", rw, sw, idAsyncNetwork::server.IsActive() || ( linkGame != LINK_NONE && coopVersus ), idAsyncNetwork::client.IsActive(), linkGame == LINK_COOP ? (int)b3menu_game() * 7919 + coopEpoch : Core_Milliseconds() );
		}
	} else {
		game->SetServerInfo( mapSpawnData.serverInfo );
		game->InitFromNewMap( mapLoadFullMapName + ".map", rw, sw, idAsyncNetwork::server.IsActive() || ( linkGame != LINK_NONE && coopVersus ), idAsyncNetwork::client.IsActive(), linkGame == LINK_COOP ? (int)b3menu_game() * 7919 + coopEpoch : Core_Milliseconds() );
	}

	// NOTE: player spawn is deferred to MapLoad_SpawnPlayers(), which runs once
	// the incremental entity spawn (InitFromNewMapPump) has completed and the
	// game is GAMESTATE_ACTIVE. Spawning players here would run before the map
	// entities exist.
}

/*
===============
idSessionLocal::MapLoad_SpawnPlayers

Spawn the local player(s), after the map has been fully populated. Split out
of MapLoad_Spawn() so it can run at the end of the incremental spawn pump
rather than before the entities exist.
===============
*/
void idSessionLocal::MapLoad_SpawnPlayers() {
	MapLoadPhaseMark( "spawn+pump" );
	if ( !idAsyncNetwork::IsActive() && !loadingSaveGame ) {
		// spawn players
		for ( int i = 0; i < numClients; i++ ) {
			if ( linkGame == LINK_COOP && coopLeft[ i ] ) {
				continue;
			}
			game->SpawnPlayer( i );
		}
	}
}

/*
===============
idSessionLocal::MapLoad_SpawnPump

Drives the incremental entity spawn started by MapLoad_Spawn()'s
game->InitFromNewMap(). Returns true while more entities remain to spawn
(come back next frame), false when the game has finished populating the map.
The savegame path uses the synchronous InitFromSaveGame(), which leaves
nothing pending, so this returns false immediately there.
===============
*/
bool idSessionLocal::MapLoad_SpawnPump() {
	// New-map loads spawn their entities in batches here. A savegame load has
	// no map-entity spawn to pump (InitFromNewMapPump() is a no-op for it),
	// but it does have the render entity/light regeneration left pending by
	// InitFromSaveGame(); pump that in bounded batches instead so a restore
	// doesn't submit every entity to the renderer in one blocking frame.
	static const int RESTORE_VISUALS_PER_PUMP = 8;
	const int read = fileSystem->GetReadCount();
	const bool more = game->RestoreVisualsStep( RESTORE_VISUALS_PER_PUMP )	// more restored entities remain
			|| game->InitFromNewMapPump();
	mapLoadBudget -= MAPLOAD_PUMP_COST + ( fileSystem->GetReadCount() - read ) / MAPLOAD_READ_RATE;
	return more;
}

/*
===============
idSessionLocal::MapLoad_SoundStart

Map EFX load + sample purge/collect. The referenced sound samples that
aren't resident yet (deferred by idSoundCache::FindSound during level load)
are then loaded per-frame by MapLoad_SoundPump(), so the decode + one-shot
sinc resample of the level's sounds no longer blocks in a single frame.
===============
*/
void idSessionLocal::MapLoad_SoundStart() {
	if ( !mapLoadReloadingSameMap ) {
		soundSystem->EndLevelLoadStart( mapLoadMapString.c_str() );
	}
}

/*
===============
idSessionLocal::MapLoad_SoundPump

Load a bounded batch of the level's pending sound samples. Returns true while
more remain (so the caller stays in the pump phase and retro_run() keeps
returning between batches).
===============
*/
bool idSessionLocal::MapLoad_SoundPump() {
	if ( mapLoadReloadingSameMap ) {
		return false;	// nothing collected; sound load was skipped
	}
	return soundSystem->EndLevelLoadStep( mapLoadBudget );
}

/*
===============
idSessionLocal::MapLoad_SoundFinish
===============
*/
void idSessionLocal::MapLoad_SoundFinish() {
	if ( !mapLoadReloadingSameMap ) {
		soundSystem->EndLevelLoadFinish();
	}
}

/*
===============
idSessionLocal::MapLoad_Media
Phase 4: purge/load the media (images, sounds, decls).
===============
*/
void idSessionLocal::MapLoad_Media() {
	// classic (blocking) media load - used by the synchronous ExecuteMapChange
	// path (LoadGame / savestate restore).
	if ( !mapLoadReloadingSameMap ) {
		renderSystem->EndLevelLoad();
		soundSystem->EndLevelLoad( mapLoadMapString.c_str() );
		declManager->EndLevelLoad();
		SetBytesNeededForMapLoad( mapLoadMapString.c_str(), fileSystem->GetReadCount() );
	}
	uiManager->EndLevelLoad( mapLoadReloadingSameMap && retro_savestate_active );
}

/*
===============
idSessionLocal::MapLoad_MediaStart

Model load, sound/decl level-load, and the image purge/collect. The image
loads themselves are then driven per-frame by MapLoad_MediaPump().
===============
*/
void idSessionLocal::MapLoad_MediaStart() {
	MapLoadPhaseMark( "players" );
	if ( !mapLoadReloadingSameMap ) {
		renderSystem->EndLevelLoadStart();		// models + image purge/collect
		declManager->EndLevelLoad();
		SetBytesNeededForMapLoad( mapLoadMapString.c_str(), fileSystem->GetReadCount() );
	}
	uiManager->EndLevelLoad( mapLoadReloadingSameMap && retro_savestate_active );
}

/*
===============
idSessionLocal::MapLoad_MediaPump

Load a bounded batch of the level's images. Returns true while more images
remain (so the caller stays in the pump phase and retro_run() keeps
returning between batches).
===============
*/
bool idSessionLocal::MapLoad_MediaPump() {
	if ( mapLoadReloadingSameMap ) {
		return false;	// nothing collected; media was skipped
	}
	return renderSystem->EndLevelLoadStep( mapLoadBudget );
}

/*
===============
idSessionLocal::MapLoad_MediaFinish

Post-image-load render work (worldspawn nospecular check, optional dump).
===============
*/
void idSessionLocal::MapLoad_MediaFinish() {
	if ( !mapLoadReloadingSameMap ) {
		renderSystem->EndLevelLoadFinish();
	}
	MapLoadPhaseMark( "media" );
	common->Printf( "map load I/O census:%s | total %dms (phase ms(osProbeMiss/pakOpen/viewBorrow))\n",
			mapLoadPhaseReport.c_str(),
			(int)( Core_RealMicroseconds() / 1000 ) - mapLoadTotalStartMs );

}

/*
===============
idSessionLocal::MapLoad_Warmup
Phase 5: run a few frames to settle, generate interactions, spin the gui.
===============
*/
void idSessionLocal::MapLoad_Warmup() {
	int i;

	if ( !idAsyncNetwork::IsActive() && !loadingSaveGame ) {
		// The settle frames below run entity scripts that fire on map start
		// (e.g. animated scanners), which reference level sounds that would
		// otherwise inline-load and hitch in the first moments of gameplay.
		// Defer those loads, run the settle frames, then flush them in one
		// controlled pass before gameplay proper.
		soundSystem->SetDeferSampleLoads( true );

		// run a few frames to allow everything to settle
		for ( i = 0; i < 10; i++ ) {
			game->RunFrame( mapSpawnData.mapSpawnUsercmd );
		}

		soundSystem->SetDeferSampleLoads( false );
		soundSystem->DrainPendingSamples();
	}

	int	msec = Core_Milliseconds() - mapLoadStartTime;
	common->Printf( "%6d msec to load %s\n", msec, mapLoadMapString.c_str() );

	// let the renderSystem generate interactions now that everything is spawned
	rw->GenerateAllInteractions();

	common->PrintWarnings();

	if ( guiLoading && bytesNeededForMapLoad ) {
		// end on a full bar; the frames in between are drawn by Frame()
		guiLoading->SetStateFloat( "map_loading", 1.0f );
		guiLoading->StateChanged( com_frameTime );
	}
}

/*
===============
idSessionLocal::MapLoad_Done
Phase 6: finish the wipe, reset timing, hand off to gameplay.
===============
*/
void idSessionLocal::MapLoad_Done() {
	// capture the current screen and start a wipe
	StartWipe( "wipe2Material" );

	usercmdGen->Clear();

	// start saving commands for possible writeCmdDemo usage
	logIndex = 0;
	statIndex = 0;
	lastSaveIndex = 0;

	// don't bother spinning over all the tics we spent loading
	lastGameTic = latchedTicNumber = com_ticNumber;

	// remove any prints from the notify lines
	console->ClearNotifyLines();

	// stop drawing the laoding screen
	insideExecuteMapChange = false;

	Sys_SetPhysicalWorkMemory( -1, -1 );

	// set the game sound world for playback
	soundSystem->SetPlayingSoundWorld( sw );

	// when loading a save game the sound is paused
	if ( sw->IsPaused() ) {
		// unpause the game sound world
		sw->UnPause();
	}

	// restart entity sound playback
	soundSystem->SetMute( false );

	// we are valid for game draws now
	mapSpawned = true;
	Sys_ClearEvents();
}

/*
===============
LoadGame_f
===============
*/
void LoadGame_f( const idCmdArgs &args ) {
	console->Close();
	if ( args.Argc() < 2 || idStr::Icmp(args.Argv(1), "quick" ) == 0 ) {
		sessLocal.QuickLoad();
	} else {
		sessLocal.LoadGame( args.Argv(1) );
	}
}

/*
===============
SaveGame_f
===============
*/
void SaveGame_f( const idCmdArgs &args ) {
	if ( args.Argc() < 2 || idStr::Icmp( args.Argv(1), "quick" ) == 0 ) {
		sessLocal.QuickSave();
	} else {
		if ( sessLocal.SaveGame( args.Argv(1) ) ) {
			common->Printf( "Saved %s\n", args.Argv(1) );
		}
	}
}

/*
===============
TakeViewNotes_f
===============
*/
void TakeViewNotes_f( const idCmdArgs &args ) {
	const char *p = ( args.Argc() > 1 ) ? args.Argv( 1 ) : "";
	sessLocal.TakeNotes( p );
}

/*
===============
TakeViewNotes2_f
===============
*/
void TakeViewNotes2_f( const idCmdArgs &args ) {
	const char *p = ( args.Argc() > 1 ) ? args.Argv( 1 ) : "";
	sessLocal.TakeNotes( p, true );
}

/*
===============
idSessionLocal::TakeNotes
===============
*/
void idSessionLocal::TakeNotes( const char *p, bool extended ) {
	if ( !mapSpawned ) {
		common->Printf( "No map loaded!\n" );
		return;
	}

	if ( extended ) {
		guiTakeNotes = uiManager->FindGui( "guis/takeNotes2.gui", true, false, true );

		const char *people[] = {
			"Tim", "Kenneth", "Robert",
			"Matt", "Mal", "Jerry", "Steve", "Pat",
			"Xian", "Ed", "Fred", "James", "Eric", "Andy", "Seneca", "Patrick", "Kevin",
			"MrElusive", "Jim", "Brian", "John", "Adrian", "Nobody"
		};
		const int numPeople = sizeof( people ) / sizeof( people[0] );

		idListGUI * guiList_people = uiManager->AllocListGUI();
		guiList_people->Config( guiTakeNotes, "person" );
		for ( int i = 0; i < numPeople; i++ ) {
			guiList_people->Push( people[i] );
		}
		uiManager->FreeListGUI( guiList_people );

	} else {
		guiTakeNotes = uiManager->FindGui( "guis/takeNotes.gui", true, false, true );
	}

	SetGUI( guiTakeNotes, NULL );
	guiActive->SetStateString( "note", "" );
	guiActive->SetStateString( "notefile", p );
	guiActive->SetStateBool( "extended", extended );
	guiActive->Activate( true, com_frameTime );
}

/*
===============
Session_Hitch_f
===============
*/
void Session_Hitch_f( const idCmdArgs &args ) {
	idSoundWorld *sw = soundSystem->GetPlayingSoundWorld();
	if ( sw ) {
		soundSystem->SetMute(true);
		sw->Pause();
	}
	// libretro: never block the frontend lifecycle. The "hitch" command is
	// a debug stall test with no purpose in a frontend-timed core; the
	// sleep is dropped (the mute/pause bracket is harmless and left as-is).
	if ( sw ) {
		sw->UnPause();
		soundSystem->SetMute(false);
	}
}

/*
===============
idSessionLocal::ScrubSaveGameFileName

Turns a bad file name into a good one or your money back
===============
*/
void idSessionLocal::ScrubSaveGameFileName( idStr &saveFileName ) const {
	int i;
	idStr inFileName;

	inFileName = saveFileName;
	inFileName.RemoveColors();
	inFileName.StripFileExtension();

	saveFileName.Clear();

	int len = inFileName.Length();
	for ( i = 0; i < len; i++ ) {
		if ( strchr( "',.~!@#$%^&*()[]{}<>\\|/=?+;:-\'\"", inFileName[i] ) ) {
			// random junk
			saveFileName += '_';
		} else if ( (const unsigned char)inFileName[i] >= 128 ) {
			// high ascii chars
			saveFileName += '_';
		} else if ( inFileName[i] == ' ' ) {
			saveFileName += '_';
		} else {
			saveFileName += inFileName[i];
		}
	}
}

/*
===============
SaveGame_Sum

What a save's file is told by: its length and the sum of it. Empty if it can not
be read.
===============
*/
static idStr SaveGame_Sum( idFile *f ) {
	static const int	step = 65536;
	uint32_t	sum = 0;
	int			done = 0, got;

	if ( f == NULL ) {
		return "";
	}
	byte *buf = (byte *)Mem_Alloc( step );
	f->Seek( 0, FS_SEEK_SET );
	while ( ( got = f->Read( buf, step ) ) > 0 ) {
		sum = encoding_crc32( sum, buf, got );
		done += got;
	}
	f->Seek( 0, FS_SEEK_SET );
	Mem_Free( buf );
	char text[ 32 ];
	savejob_sum( text, done, sum );
	return text;
}

// takes the job back if it is done. Never waits
static void SaveGame_Poll( void ) {
	if ( !session_saveOut || workjob_state( &session_saveJob.work ) == WORKJOB_OUT ) {
		return;
	}
	if ( workjob_state( &session_saveJob.work ) != WORKJOB_DONE ) {
		// the pool stopped before it came to this
		savejob_run( &session_saveJob.work, 0 );
	}
	session_saveOut = false;
	if ( !session_saveJob.save_ok ) {
		common->Warning( "The saved game could not be written" );
	}
}

/*
===============
idSessionLocal::FinishSaveGame

Before saved games are looked at: the one on its way is to be there. Not for a
frame of the game
===============
*/
void idSessionLocal::FinishSaveGame( void ) {
	if ( session_saveOut && workjob_state( &session_saveJob.work ) == WORKJOB_OUT && !workpool_take( &session_saveJob.work ) ) {
		workpool_stop();
	}
	SaveGame_Poll();
}

/*
===============
idSessionLocal::SaveGame
===============
*/
// set while retro_serialize/retro_unserialize drive the savegame machinery:
// suppresses all rendering side effects (preview screenshot, loading-screen
// UpdateScreen draws), since libretro HW-render GL is only valid inside
// retro_run's render phase
bool retro_savestate_active = false;
bool retro_savestate_input = false;

bool idSessionLocal::SaveGame( const char *saveName, bool autosave, const char* saveFileName, idFile *overrideFile ) {
#ifdef	ID_DEDICATED
	common->Printf( "Dedicated servers cannot save games.\n" );
	return false;
#else
	int i;
	idStr previewFile, descriptionFile, mapName;
	// DG: support setting an explicit savename to avoid problems with autosave names
	idStr gameFile = (saveFileName != NULL) ? saveFileName : saveName;

	if ( !retro_savestate_active ) {
		ImageForget();
	}
	if ( !mapSpawned ) {
		common->Printf( "Not playing a game.\n" );
		return false;
	}

	if ( IsMultiplayer() || ( linkGame != LINK_NONE && !overrideFile ) ) {
		common->Printf( "Can't save during net play.\n" );
		return false;
	}

	if ( linkGame != LINK_COOP && game->GetPersistentPlayerInfo( 0 ).GetInt( "health" ) <= 0 ) {
		MessageBox( MSG_OK, common->GetLanguageDict()->GetString ( "#str_04311" ), common->GetLanguageDict()->GetString ( "#str_04312" ), true );
		common->Printf( "You must be alive to save the game\n" );
		return false;
	}

	if ( !overrideFile && Sys_GetDriveFreeSpace( cvarSystem->GetCVarString( "fs_savepath" ) ) < 25 ) {
		MessageBox( MSG_OK, common->GetLanguageDict()->GetString ( "#str_04313" ), common->GetLanguageDict()->GetString ( "#str_04314" ), true );
		common->Printf( "Not enough drive space to save the game\n" );
		return false;
	}

	idSoundWorld *pauseWorld = soundSystem->GetPlayingSoundWorld();
	if ( pauseWorld ) {
		pauseWorld->Pause();
		soundSystem->SetPlayingSoundWorld( NULL );
	}

	// setup up filenames and paths
	ScrubSaveGameFileName( gameFile );

	gameFile = "savegames/" + gameFile;
	gameFile.SetFileExtension( ".save" );

	previewFile = gameFile;
	previewFile.SetFileExtension( ".tga" );

	descriptionFile = gameFile;
	descriptionFile.SetFileExtension( ".txt" );

	// Open savegame file (or write into the caller-provided file, e.g. an
	// idFile_Memory for libretro savestates - no disk I/O in that path)
	FinishSaveGame();
	idFile *fileSave = overrideFile ? NULL : fileSystem->OpenFileWrite( gameFile );
	idFile *fileOut = overrideFile ? overrideFile : &session_saveFile;
	if ( !overrideFile && fileSave == NULL ) {
		common->Warning( "Failed to open save file '%s'\n", gameFile.c_str() );
		if ( pauseWorld ) {
			soundSystem->SetPlayingSoundWorld( pauseWorld );
			pauseWorld->UnPause();
		}
		return false;
	}

	if ( !overrideFile ) {
		session_saveFile.Clear( false );
	}

	// Write SaveGame Header:
	// Game Name / Version / Map Name / Persistant Player Info

	// game
	const char *gamename = GAME_NAME;
	fileOut->WriteString( gamename );

	// version
	fileOut->WriteInt( SAVEGAME_VERSION );

	// map
	mapName = mapSpawnData.serverInfo.GetString( "si_map" );
	fileOut->WriteString( mapName );

	// persistent player info
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		mapSpawnData.persistentPlayerInfo[i] = game->GetPersistentPlayerInfo( i );
		mapSpawnData.persistentPlayerInfo[i].WriteToFileHandle( fileOut );
	}

	// let the game save its state
	game->SaveGame( fileOut );

	// Write screenshot (never for memory targets: no files, and HW-render
	// GL may not be available outside the render phase)
	if ( !autosave && !overrideFile ) {
		/*
		   forceDimensions: CropRenderSize normally takes virtual 640x480
		   coordinates and scales them to physical pixels, so "320x240" means
		   "half the screen" - 1920x1080 at 4K, an 8MB preview for a thumbnail
		   the GUI draws at a few hundred pixels wide. Every other caller
		   either passes makePowerOfTwo, which bounds the result, or actually
		   wants the resolution scaling. This one does not: it is a fixed-size
		   UI image, so ask for exactly 320x240 device pixels.
		*/
		renderSystem->CropRenderSize( 320, 240, false, true );
		game->Draw( 0 );
		renderSystem->CaptureRenderToFile( previewFile, true );
		renderSystem->UnCrop();
	}

	// Write description, which is just a text file with
	// the unclean save name on line 1, map name on line 2, screenshot on line 3
	if ( !overrideFile ) {
		idFile *fileDesc = fileSystem->OpenFileWrite( descriptionFile );
		if ( fileDesc == NULL ) {
			common->Warning( "Failed to open description file '%s'\n", descriptionFile.c_str() );
			fileSystem->CloseFile( fileSave );
			if ( pauseWorld ) {
				soundSystem->SetPlayingSoundWorld( pauseWorld );
				pauseWorld->UnPause();
			}
			return false;
		}

		idStr description = saveName;
		description.Replace( "\\", "\\\\" );
		description.Replace( "\"", "\\\"" );

		const idDeclEntityDef *mapDef = static_cast<const idDeclEntityDef *>(declManager->FindType( DECL_MAPDEF, mapName, false ));
		if ( mapDef ) {
			mapName = common->GetLanguageDict()->GetString( mapDef->dict.GetString( "name", mapName ) );
		}

		idStr text = va( "\"%s\"\n", description.c_str() );
		text += va( "\"%s\"\n", mapName.c_str() );

		if ( autosave ) {
			idStr sshot = mapSpawnData.serverInfo.GetString( "si_map" );
			sshot.StripPath();
			sshot.StripFileExtension();
			text += va( "\"guis/assets/autosave/%s\"\n", sshot.c_str() );
		} else {
			text += "\"\"\n";
		}

		/* The tick this save was taken at, as a third token.  A save
		 * carries absolute millisecond times and a frame number whose
		 * mapping to them is the tick, so one taken under a different
		 * Unlocked Framerate mode resumes on a timeline it was not
		 * written against.  It goes in the description sidecar rather
		 * than the binary header because the header is read positionally
		 * and every existing save would have to move; a sidecar without
		 * this token is simply read as the standard rate, which is what
		 * every save written before now was. */
		text += va( "%d\n", USERCMD_HZ );

		/* And what its file is told by, so that a damaged one is refused:
		 * all of the game's objects are read from it as they were, and
		 * nothing in there can be told from what it was. The job adds
		 * that, and writes both. */
		idStr::Copynz( session_saveJob.save_text, text, sizeof( session_saveJob.save_text ) );
		session_saveJob.work.run = savejob_run;
		session_saveJob.save_file = static_cast<idFile_Permanent *>( fileSave )->TakeFilePtr();
		session_saveJob.save_text_file = static_cast<idFile_Permanent *>( fileDesc )->TakeFilePtr();
		session_saveJob.save_data = session_saveFile.GetDataPtr();
		session_saveJob.save_size = session_saveFile.Length();
		session_saveJob.save_ok = 0;
		fileSystem->CloseFile( fileSave );
		fileSystem->CloseFile( fileDesc );
		session_saveOut = true;
		if ( !workpool_submit( &session_saveJob.work ) ) {
			retro_atomic_store_release_int( &session_saveJob.work.state, WORKJOB_IDLE );
			SaveGame_Poll();
		}
	}

	if ( pauseWorld ) {
		soundSystem->SetPlayingSoundWorld( pauseWorld );
		pauseWorld->UnPause();
	}

	if ( com_quake4 && !overrideFile ) {
		game->SaveMessage();
	}

	// writing a savegame takes its time. A savestate is not to change anything:
	// in a frame in between two tics this is a tic that was not due
	if ( !retro_savestate_active ) {
		syncNextGameFrame = true;
	}


	return true;
#endif
}

/*
===============
idSessionLocal::LoadGame
===============
*/
bool idSessionLocal::LoadGame( const char *saveName, idFile *overrideFile ) {
#ifdef	ID_DEDICATED
	common->Printf( "Dedicated servers cannot load games.\n" );
	return false;
#else
	int i;
	idStr in, loadFile, saveMap, gamename, saveSum;

	if ( IsMultiplayer() || ( linkGame != LINK_NONE && !overrideFile ) ) {
		common->Printf( "Can't load during net play.\n" );
		return false;
	}

	//Hide the dialog box if it is up.
	StopBox();

	if ( !overrideFile ) {
		FinishSaveGame();
	}

	if ( overrideFile ) {
		// caller-provided file (e.g. an idFile_Memory wrapping a libretro
		// savestate buffer - no disk I/O). The normal savegameFile lifecycle
		// applies: every exit path closes it via fileSystem->CloseFile,
		// which deletes the idFile, so the caller must heap-allocate and
		// not touch it after this call.
		savegameFile = overrideFile;
	} else {
		loadFile = saveName;
		ScrubSaveGameFileName( loadFile );

		/* Refuse a save taken at a different simulation tick.  It would
		 * not crash, which is exactly why it needs refusing: absolute
		 * times and the frame number stop agreeing and the world resumes
		 * on a timeline it was never written against.  The load menu
		 * already marks these, so this is the backstop rather than the
		 * first thing the player learns. */
		{
			idStr descFile = loadFile;
			descFile.SetFileExtension( ".txt" );
			idLexer src( LEXFL_NOERRORS | LEXFL_NOSTRINGCONCAT );
			int saveTick = CONTENT_AUTHORED_HZ;
			if ( src.LoadFile( va( "savegames/%s", descFile.c_str() ) ) ) {
				idToken tok;
				/* four tokens: name, map, level shot, tick */
				if ( src.ReadToken( &tok ) && src.ReadToken( &tok )
						&& src.ReadToken( &tok ) && src.ReadToken( &tok ) ) {
					int t = atoi( tok.c_str() );
					if ( t > 0 ) {
						saveTick = t;
					}
					/* (one from before has no more) */
					if ( src.ReadToken( &tok ) ) {
						saveSum = tok;
					}
				}
			}
			if ( saveTick != USERCMD_HZ ) {
				common->Warning( "this savegame needs Unlocked Framerate set "
						"to %s; the session is running %s",
						saveTick == CONTENT_AUTHORED_HZ ? "Interpolation" : "Fixed",
						USERCMD_HZ == CONTENT_AUTHORED_HZ ? "Interpolation" : "Fixed" );
				return false;
			}
		}

		loadFile.SetFileExtension( ".save" );

		in = "savegames/";
		in += loadFile;

		// Open savegame file
		// only allow loads from the game directory because we don't want a base game to load
		idStr game = cvarSystem->GetCVarString( "fs_game" );
		savegameFile = fileSystem->OpenFileRead( in, true, game.Length() ? game : NULL );
	}

	if ( savegameFile == NULL ) {
		common->Warning( "Couldn't open savegame file %s", in.c_str() );
		return false;
	}

	if ( saveSum.Length() && saveSum != SaveGame_Sum( savegameFile ) ) {
		common->Warning( "savegame file %s is damaged", in.c_str() );
		fileSystem->CloseFile( savegameFile );
		savegameFile = NULL;
		MessageBox( MSG_OK, "This saved game is damaged and can not be loaded.", "Load Game", true );
		return false;
	}

	loadingSaveGame = true;

	// Read in save game header
	// Game Name / Version / Map Name / Persistant Player Info

	// game
	savegameFile->ReadString( gamename );

	// if this isn't a savegame for the correct game, abort loadgame
	if ( ! (gamename == GAME_NAME || gamename == "DOOM 3") ) {
		common->Warning( "Attempted to load an invalid savegame: %s", in.c_str() );

		loadingSaveGame = false;
		fileSystem->CloseFile( savegameFile );
		savegameFile = NULL;
		return false;
	}

	// version
	savegameFile->ReadInt( savegameVersion );

	// map
	savegameFile->ReadString( saveMap );

	// persistent player info
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		mapSpawnData.persistentPlayerInfo[i].ReadFromFileHandle( savegameFile );
	}

	// check the version, if it doesn't match, cancel the loadgame,
	// but still load the map with the persistant playerInfo from the header
	// so that the player doesn't lose too much progress.
	if ( savegameVersion < 16 || savegameVersion > SAVEGAME_VERSION ) { // dhewm3 supports savegames with v16 - v18
		common->Warning( "Savegame Version mismatch: aborting loadgame and starting level with persistent data" );
		loadingSaveGame = false;
		fileSystem->CloseFile( savegameFile );
		savegameFile = NULL;
	}

	common->DPrintf( "loading a v%d savegame\n", savegameVersion );

	if ( saveMap.Length() > 0 ) {

		// Start loading map
		mapSpawnData.serverInfo.Clear();

		mapSpawnData.serverInfo = *cvarSystem->MoveCVarsToDict( CVAR_SERVERINFO );
		mapSpawnData.serverInfo.Set( "si_gameType", "singleplayer" );

		mapSpawnData.serverInfo.Set( "si_map", saveMap );

		mapSpawnData.syncedCVars.Clear();
		mapSpawnData.syncedCVars = *cvarSystem->MoveCVarsToDict( CVAR_NETWORKSYNC );

		mapSpawnData.mapSpawnUsercmd[0] = usercmdGen->TicCmd( com_ticNumber );		// (a savestate's: latchedTicNumber is not yet)
		// make sure no buttons are pressed
		mapSpawnData.mapSpawnUsercmd[0].buttons = 0;

		// libretro savestate restore (retro_unserialize) requires the load to
		// complete synchronously before returning - the frontend's state
		// buffer is only valid for the duration of the call and the libretro
		// contract is that state is fully restored on return. For that path
		// keep the blocking ExecuteMapChange(). For a normal user-initiated
		// menu loadgame, drive the incremental per-frame pump instead so
		// retro_run() keeps returning while the save loads.
			if ( retro_savestate_active ) {
			ExecuteMapChange();
			SetGUI( NULL, NULL );
		} else {
			// The savegame state (savegameFile, loadingSaveGame,
			// savegameVersion) are members that survive across the deferred
			// phases; MapLoad_Spawn() consumes savegameFile during LOAD_SPAWN.
			// The savegameFile close + GUI clear must wait until every phase
			// has finished, so they are deferred to FinishAsyncMapLoad() via
			// mapLoadPendingSaveGameClose.
			mapLoadPendingSaveGameClose = loadingSaveGame;
			BeginMapChangeAsync();
			return true;
		}
	}

	if ( loadingSaveGame ) {
		fileSystem->CloseFile( savegameFile );
		loadingSaveGame = false;
		savegameFile = NULL;
	}

	return true;
#endif
}

bool idSessionLocal::QuickSave()
{
	FinishSaveGame();
	idStr saveName = common->GetLanguageDict()->GetString( "#str_07178" );

	idStr saveFilePathBase = saveName;
	ScrubSaveGameFileName( saveFilePathBase );
	saveFilePathBase = "savegames/" + saveFilePathBase;

	const char* game = cvarSystem->GetCVarString( "fs_game" );
	if ( game != NULL && game[0] == '\0' ) {
		game = NULL;
	}

	const int maxNum = com_numQuicksaves.GetInteger();
	int indexToUse = 1;
	ID_TIME_T oldestTime = 0;
	for( int i = 1; i <= maxNum; ++i ) {
		idStr saveFilePath = saveFilePathBase;
		if ( i > 1 ) {
			// the first one is just called "QuickSave" without a number, like before.
			// the others are called "QuickSave2" "QuickSave3" etc
			saveFilePath += i;
		}
		saveFilePath.SetFileExtension( ".save" );

		idFile *f = fileSystem->OpenFileRead( saveFilePath, true, game );
		if ( f == NULL ) {
			// this savegame doesn't exist yet => we can use this index for the name
			indexToUse = i;
			break;
		} else {
			ID_TIME_T ts = f->Timestamp();
			assert( ts != 0 );
			if ( ts < oldestTime || oldestTime == 0 ) {
				// this is the oldest quicksave we found so far => a candidate to be overwritten
				indexToUse = i;
				oldestTime = ts;
			}
			delete f;
		}
	}

	if ( indexToUse > 1 ) {
		saveName += indexToUse;
	}

	if ( SaveGame( saveName ) ) {
		common->Printf( "%s\n", saveName.c_str() );
		return true;
	}
	return false;
}

bool idSessionLocal::QuickLoad()
{
	FinishSaveGame();
	idStr saveName = common->GetLanguageDict()->GetString( "#str_07178" );

	idStr saveFilePathBase = saveName;
	ScrubSaveGameFileName( saveFilePathBase );
	saveFilePathBase = "savegames/" + saveFilePathBase;

	const char* game = cvarSystem->GetCVarString( "fs_game" );
	if ( game != NULL && game[0] == '\0' ) {
		game = NULL;
	}

	// find the newest QuickSave (or QuickSave2, QuickSave3, ...)
	const int maxNum = com_numQuicksaves.GetInteger();
	int indexToUse = 1;
	ID_TIME_T newestTime = 0;
	for( int i = 1; i <= maxNum; ++i ) {
		idStr saveFilePath = saveFilePathBase;
		if ( i > 1 ) {
			// the first one is just called "QuickSave" without a number, like before.
			// the others are called "QuickSave2" "QuickSave3" etc
			saveFilePath += i;
		}
		saveFilePath.SetFileExtension( ".save" );

		idFile *f = fileSystem->OpenFileRead( saveFilePath, true, game );
		if ( f != NULL ) {
			ID_TIME_T ts = f->Timestamp();
			assert( ts != 0 );
			if ( ts > newestTime ) {
				indexToUse = i;
				newestTime = ts;
			}
			delete f;
		}
	}

	if ( indexToUse > 1 ) {
		saveName += indexToUse;
	}

	return sessLocal.LoadGame( saveName );
}

/*
===============
idSessionLocal::ProcessEvent
===============
*/
bool idSessionLocal::ProcessEvent( const sysEvent_t *event ) {
	// (a menu does things that are not undone, and the console is not put back)
	if ( imageAhead && ( guiActive || console->Active() ) ) {
		return true;
	}

	// hitting escape anywhere brings up the menu
	// DG: but shift-escape should bring up console instead so ignore that
	if ( !guiActive && event->evType == SE_KEY && event->evValue2 == 1
			&& event->evValue == K_ESCAPE && !idKeyInput::IsDown( K_SHIFT ) ) {
		console->Close();
		if ( game && !viewMapActive ) {
			idUserInterface	*gui = NULL;
			escReply_t		op;
			op = game->HandleESC( &gui );
			if ( op == ESC_IGNORE ) {
				return true;
			} else if ( op == ESC_GUI ) {
				SetGUI( gui, NULL );
				return true;
			}
		}
		if ( linkGame == LINK_COOP ) {
			// the two of them share one game: no other is started from in it
			LinkMenuOpen();
			return true;
		}
		StartMenu();
		return true;
	}

	// let the pull-down console take it if desired
	if ( !imageAhead && console->ProcessEvent( event, false ) ) {
		return true;
	}

	// if we are testing a GUI, send all events to it
	if ( guiTest ) {
		// hitting escape exits the testgui
		if ( event->evType == SE_KEY && event->evValue2 == 1 && event->evValue == K_ESCAPE ) {
			guiTest = NULL;
			return true;
		}

		static const char *cmd;
		cmd = guiTest->HandleEvent( event, com_frameTime );
		if ( cmd && cmd[0] ) {
			common->Printf( "testGui event returned: '%s'\n", cmd );
		}
		return true;
	}

	// menus / etc
	if ( guiActive ) {
		MenuEvent( event );
		return true;
	}

	// if we aren't in a game, force the console to take it
	if ( !mapSpawned && !viewMapActive ) {
		console->ProcessEvent( event, true );
		return true;
	}

	// in game, exec bindings for all key downs
	if ( event->evType == SE_KEY && event->evValue2 == 1 ) {
		idKeyInput::ExecKeyBinding( event->evValue );
		return true;
	}

	return false;
}

/*
===============
idSessionLocal::DrawWipeModel

Draw the fade material over everything that has been drawn
===============
*/
void	idSessionLocal::DrawWipeModel() {
	unsigned now = Core_Milliseconds();

	if (  wipeStartTime >= wipeStopTime ) {
		return;
	}

	if ( !wipeHold && now > wipeStopTime ) {
		return;
	}

	float fade = ( float )( now - wipeStartTime ) / ( wipeStopTime - wipeStartTime );
	renderSystem->SetColor4( 1, 1, 1, fade );
	renderSystem->DrawStretchPic( 0, 0, 640, 480, 0, 0, 1, 1, wipeMaterial );
}

/*
===============
idSessionLocal::AdvanceRenderDemo
===============
*/
void idSessionLocal::AdvanceRenderDemo( bool singleFrameOnly ) {
	if ( lastDemoTic == -1 ) {
		lastDemoTic = latchedTicNumber - 1;
	}

	int skipFrames = 0;

	if ( !timeDemo && !singleFrameOnly ) {
		skipFrames = ( (latchedTicNumber - lastDemoTic) / USERCMD_PER_DEMO_FRAME ) - 1;
		// never skip too many frames, just let it go into slightly slow motion
		if ( skipFrames > 4 ) {
			skipFrames = 4;
		}
		lastDemoTic = latchedTicNumber - latchedTicNumber % USERCMD_PER_DEMO_FRAME;
	} else {
		// always advance a single frame with avidemo and timedemo
		lastDemoTic = latchedTicNumber;
	}

	while( skipFrames > -1 ) {
		int		ds = DS_FINISHED;

		readDemo->ReadInt( ds );
		if ( ds == DS_FINISHED ) {
			if ( numDemoFrames != 1 ) {
				// if the demo has a single frame (a demoShot), continuously replay
				// the renderView that has already been read
				Stop();
				StartMenu();
			}
			break;
		}
		if ( ds == DS_RENDER ) {
			if ( rw->ProcessDemoCommand( readDemo, &currentDemoRenderView, &demoTimeOffset ) ) {
				// a view is ready to render
				skipFrames--;
				numDemoFrames++;
			}
			continue;
		}
		if ( ds == DS_SOUND ) {
			sw->ProcessDemoCommand( readDemo );
			continue;
		}
		// appears in v1.2, with savegame format 17
		if ( ds == DS_VERSION ) {
			readDemo->ReadInt( renderdemoVersion );
			common->Printf( "reading a v%d render demo\n", renderdemoVersion );
			// set the savegameVersion to current for render demo paths that share the savegame paths
			savegameVersion = SAVEGAME_VERSION;
			continue;
		}
		common->Error( "Bad render demo token" );
	}

	if ( com_showDemo.GetBool() ) {
		common->Printf( "frame:%i DemoTic:%i latched:%i skip:%i\n", numDemoFrames, lastDemoTic, latchedTicNumber, skipFrames );
	}

}

/*
===============
idSessionLocal::DrawCmdGraph

Graphs yaw angle for testing smoothness
===============
*/
static const int	ANGLE_GRAPH_HEIGHT = 128;
static const int	ANGLE_GRAPH_STRETCH = 3;
void idSessionLocal::DrawCmdGraph() {
	if ( !com_showAngles.GetBool() ) {
		return;
	}
	renderSystem->SetColor4( 0.1f, 0.1f, 0.1f, 1.0f );
	renderSystem->DrawStretchPic( 0, 480-ANGLE_GRAPH_HEIGHT, MAX_BUFFERED_USERCMD*ANGLE_GRAPH_STRETCH, ANGLE_GRAPH_HEIGHT, 0, 0, 1, 1, whiteMaterial );
	renderSystem->SetColor4( 0.9f, 0.9f, 0.9f, 1.0f );
	for ( int i = 0 ; i < MAX_BUFFERED_USERCMD-4 ; i++ ) {
		usercmd_t	cmd = usercmdGen->TicCmd( latchedTicNumber - (MAX_BUFFERED_USERCMD-4) + i );
		int h = cmd.angles[1];
		h >>= 8;
		h &= (ANGLE_GRAPH_HEIGHT-1);
		renderSystem->DrawStretchPic( i* ANGLE_GRAPH_STRETCH, 480-h, 1, h, 0, 0, 1, 1, whiteMaterial );
	}
}

/*
===============
idSessionLocal::PacifierUpdate
===============
*/
void idSessionLocal::PacifierUpdate() {
	if ( !insideExecuteMapChange ) {
		return;
	}

	// never do pacifier screen updates while inside the
	// drawing code, or we can have various recursive problems
	if ( insideUpdateScreen ) {
		return;
	}

	// the tic clock, with the read count tallied as files are taken, gives
	// the same bar on every run; the phased load draws the gui from
	// Frame(), so here it only moves the bar, once a frame
	bool phased = MapLoadInProgress();
	int	time = com_frameTime;

	if ( time - lastPacifierTime < ( phased ? 1 : 100 ) ) {
		return;
	}
	lastPacifierTime = time;

	if ( guiLoading && bytesNeededForMapLoad ) {
		float n = fileSystem->GetReadCount();
		float pct = ( n / bytesNeededForMapLoad );
		// pct = idMath::ClampFloat( 0.0f, 100.0f, pct );
		if ( guiLoading ) guiLoading->SetStateFloat( "map_loading", pct );
		guiLoading->StateChanged( com_frameTime );
	}

	if ( phased ) {
		return;
	}

	Sys_GenerateEvents();

	UpdateScreen();

	idAsyncNetwork::client.PacifierUpdate();
	idAsyncNetwork::server.PacifierUpdate();
}

/*
===============
idSessionLocal::ViewMap

Shows a level: what is built into it, its lights and the models the .map
names itself. There is no game, so nothing moves and nothing is alive, and
the commands only fly the view about.
===============
*/
void idSessionLocal::ViewMap( const char *mapName ) {
	idStr name = "maps/";
	name += mapName;
	name.StripFileExtension();

	Stop();

	idMapFile map;
	if ( !map.Parse( name ) ) {
		common->Warning( "viewMap: there is no %s.map", name.c_str() );
		return;
	}

	declManager->BeginLevelLoad();
	renderSystem->BeginLevelLoad();
	if ( !rw->InitFromMap( name ) ) {
		common->Error( "couldn't load %s", name.c_str() );
	}

	int numLights = 0, numModels = 0;
	idAngles angles = ang_zero;
	viewMapOrigin.Zero();
	viewMapHasSky = false;
	for ( int i = 1; i < map.GetNumEntities(); i++ ) {
		const idDict &args = map.GetEntity( i )->epairs;
		const char *classname = args.GetString( "classname" );
		const char *model = args.GetString( "model" );

		if ( !idStr::Icmp( classname, "info_player_start" ) ) {
			viewMapOrigin = args.GetVector( "origin" ) + idVec3( 0, 0, 68 );
			angles.yaw = args.GetFloat( "angle" );
		}
		if ( !idStr::Icmp( classname, "func_camera_portalsky" ) ) {
			viewMapSky = args.GetVector( "origin" );
			viewMapHasSky = true;
		}
		if ( !idStr::Icmp( classname, "light" ) && !args.GetBool( "start_off" ) ) {
			renderLight_t light;
			gameEdit->ParseSpawnArgsToRenderLight( &args, &light );
			if ( light.shader ) {
				rw->AddLightDef( &light );
				numLights++;
			}
		}
		// an inline one is part of the world's own
		if ( model[0] && !args.GetBool( "hide" ) && !args.GetBool( "inline" ) ) {
			renderEntity_t entity;
			memset( &entity, 0, sizeof( entity ) );
			entity.hModel = renderModelManager->CheckModel( model );
			if ( !entity.hModel || entity.hModel->IsDefaultModel() || entity.hModel->IsDynamicModel() != DM_STATIC ) {
				continue;
			}
			entity.bounds = entity.hModel->Bounds();
			entity.origin = args.GetVector( "origin" );
			if ( !args.GetMatrix( "rotation", "1 0 0 0 1 0 0 0 1", entity.axis ) ) {
				entity.axis = idAngles( 0.0f, args.GetFloat( "angle" ), 0.0f ).ToMat3();
			}
			const idVec3 color = args.GetVector( "_color", "1 1 1" );
			entity.shaderParms[0] = color[0];
			entity.shaderParms[1] = color[1];
			entity.shaderParms[2] = color[2];
			for ( int k = 3; k < MAX_ENTITY_SHADER_PARMS; k++ ) {
				entity.shaderParms[k] = args.GetFloat( va( "shaderParm%i", k ), k == 3 ? "1" : "0" );
			}
			entity.noShadow = args.GetBool( "noshadows" );
			entity.noSelfShadow = args.GetBool( "noselfshadows" );
			rw->AddEntityDef( &entity );
			numModels++;
		}
	}

	renderSystem->EndLevelLoad();
	declManager->EndLevelLoad();
	rw->GenerateAllInteractions();
	common->Printf( "%s: %i lights, %i models\n", name.c_str(), numLights, numModels );

	const usercmd_t cmd = usercmdGen->GetDirectUsercmd();
	for ( int i = 0; i < 3; i++ ) {
		viewMapDelta[i] = ANGLE2SHORT( angles[i] ) - cmd.angles[i];
	}
	viewMapTic = latchedTicNumber;
	viewMapActive = true;
}

/*
===============
idSessionLocal::DrawViewMap
===============
*/
void idSessionLocal::DrawViewMap() {
	renderView_t view;
	idAngles angles;
	int i;

	const usercmd_t cmd = usercmdGen->GetDirectUsercmd();
	for ( i = 0; i < 3; i++ ) {
		angles[i] = SHORT2ANGLE( (short)( cmd.angles[i] + viewMapDelta[i] ) );
	}
	const idMat3 axis = angles.ToMat3();
	const float step = ( ( cmd.buttons & BUTTON_RUN ) ? 640.0f : 320.0f ) / USERCMD_HZ / 127.0f
		* idMath::ClampInt( 0, 10, latchedTicNumber - viewMapTic );
	viewMapTic = latchedTicNumber;
	viewMapOrigin += step * ( cmd.forwardmove * axis[0] - cmd.rightmove * axis[1] );
	viewMapOrigin.z += step * cmd.upmove;

	memset( &view, 0, sizeof( view ) );
	view.vieworg = viewMapOrigin;
	view.viewaxis = angles.ToMat3();
	view.width = SCREEN_WIDTH;
	view.height = SCREEN_HEIGHT;
	view.fov_y = 2.0f * RAD2DEG( atan( 0.75f ) );
	view.fov_x = 2.0f * RAD2DEG( atan( 0.75f * renderSystem->GetScreenWidth() / renderSystem->GetScreenHeight() ) );
	view.time = Core_Milliseconds();
	for ( i = 0; i < MAX_GLOBAL_SHADER_PARMS; i++ ) {
		view.shaderParms[i] = 1.0f;
	}
	if ( viewMapHasSky ) {
		// a model of it elsewhere in the level: what is not drawn over shows it
		renderView_t sky = view;
		sky.vieworg = viewMapSky;
		rw->RenderScene( &sky );
	}
	rw->RenderScene( &view );
}

/*
===============
idSessionLocal::Draw
===============
*/
void idSessionLocal::Draw() {
	bool fullConsole = false;

	if ( insideExecuteMapChange ) {
		if ( guiLoading ) {
			if ( guiLoading ) guiLoading->Redraw( com_frameTime );
		}
		if ( guiActive == guiMsg ) {
			guiMsg->Redraw( com_frameTime );
		}
	} else if ( guiTest ) {
		// if testing a gui, clear the screen and draw it
		// clear the background, in case the tested gui is transparent
		// NOTE that you can't use this for aviGame recording, it will tick at real com_frameTime between screenshots..
		renderSystem->SetColor( colorBlack );
		renderSystem->DrawStretchPic( 0, 0, 640, 480, 0, 0, 1, 1, declManager->FindMaterial( "_white" ) );
		guiTest->Redraw( com_frameTime );
	} else if ( guiActive && !guiActive->State().GetBool( "gameDraw" ) ) {

		// draw the frozen gui in the background
		if ( guiActive == guiMsg && guiMsgRestore ) {
			guiMsgRestore->Redraw( com_frameTime );
		}

		// draw the menus full screen
		if ( guiActive == guiTakeNotes && !com_skipGameDraw.GetBool() ) {
			game->Draw( GetLocalClientNum() );
		}

		guiActive->Redraw( com_frameTime );
	} else if ( readDemo ) {
		rw->RenderScene( &currentDemoRenderView );
		renderSystem->DrawDemoPics();
	} else if ( viewMapActive ) {
		DrawViewMap();
	} else if ( mapSpawned ) {
		bool gameDraw = false;
		// normal drawing for both single and multi player
		if ( !com_skipGameDraw.GetBool() && GetLocalClientNum() >= 0 ) {
			// draw the game view
			if ( linkGame == LINK_COOP ) {
				// drawing is this console's own affair: nothing of it stays
				game->SetLocalClient( GetLocalClientNum() );
				gameDraw = game->Draw( GetLocalClientNum() );
				if ( !coopVersus ) {
					game->SetLocalClient( 0 );
				}
				CoopDrawWaiting();
			} else {
				gameDraw = game->Draw( GetLocalClientNum() );
			}
		}
		if ( !gameDraw ) {
			renderSystem->SetColor( colorBlack );
			renderSystem->DrawStretchPic( 0, 0, 640, 480, 0, 0, 1, 1, declManager->FindMaterial( "_white" ) );
		}

		// save off the 2D drawing from the game
		if ( writeDemo ) {
			renderSystem->WriteDemoPics();
		}
	} else {
#if ID_CONSOLE_LOCK
		if ( com_allowConsole.GetBool() ) {
			console->Draw( true );
		} else {
			emptyDrawCount++;
			if ( emptyDrawCount > 5 ) {
				// it's best if you can avoid triggering the watchgod by doing the right thing somewhere else
				assert( false );
				common->Warning( "idSession: triggering mainmenu watchdog" );
				emptyDrawCount = 0;
				StartMenu();
			}
			renderSystem->SetColor4( 0, 0, 0, 1 );
			renderSystem->DrawStretchPic( 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, 0, 0, 1, 1, declManager->FindMaterial( "_white" ) );
		}
#else
		// draw the console full screen
		console->Draw(true);
#endif
		fullConsole = true;
	}

#if ID_CONSOLE_LOCK
	if ( !fullConsole && emptyDrawCount ) {
		common->DPrintf( "idSession: %d empty frame draws\n", emptyDrawCount );
		emptyDrawCount = 0;
	}
	fullConsole = false;
#endif

	// draw the wipe material on top of this if it hasn't completed yet
	DrawWipeModel();

	// draw debug graphs
	DrawCmdGraph();

	// draw the half console / notify console on top of everything
	if ( !fullConsole ) {
		console->Draw( false );
	}
}

/*
===============
idSessionLocal::UpdateScreen
===============
*/
void idSessionLocal::UpdateScreen( bool outOfSequence ) {
	if ( retro_savestate_active ) {
		// no rendering while a libretro savestate drives the savegame
		// machinery: HW-render GL is only valid inside retro_run's render
		// phase, and the frontend is not expecting frames here
		return;
	}

#ifdef _WIN32
	if ( com_editors )
		return;
#endif
	if ( insideUpdateScreen )
		return;

	insideUpdateScreen = true;

	renderSystem->BeginFrame( renderSystem->GetScreenWidth(), renderSystem->GetScreenHeight() );

	// draw everything
	Draw();

	renderSystem->EndFrame( NULL, NULL );

	insideUpdateScreen = false;
}

/*
===============
idSessionLocal::Frame
===============
*/
void idSessionLocal::Frame() {
	SaveGame_Poll();

	// libretro: all sound mixing happens per-frame in retro_run via
	// MixFrameFloat/MixFrameS16; there is no async update, no wall clock
	// and no device to babysit.

	// libretro incremental map load: if a phased load is in progress, run one
	// phase this frame and bail out - we don't run game tics while loading, we
	// just let retro_run() return so the frontend pulse keeps ticking and the
	// loading gui (drawn by UpdateScreen/Draw) animates. Normal gameplay
	// resumes on the frame after the load finishes.
	if ( MapLoadInProgress() ) {
		if ( linkGame == LINK_COOP && coopStarted && !coopVersus ) {
			// player 0 may have stopped short of this level and be sending the
			// game as it was before: there is more of it than the cable holds
			CoopListen();
		}
		DriveAsyncMapLoad();
		return;
	}

	// Editors that completely take over the game
	if ( com_editorActive && ( com_editors & ( EDITOR_RADIANT | EDITOR_GUI ) ) ) {
		return;
	}

	// at startup, we may be backwards
	if ( latchedTicNumber > com_ticNumber ) {
		latchedTicNumber = com_ticNumber;
	}

	// se how many tics we should have before continuing
	int	minTic = latchedTicNumber + 1;
	if ( com_minTics.GetInteger() > 1 ) {
		minTic = lastGameTic + com_minTics.GetInteger();
	}

	if ( readDemo ) {
		if ( !timeDemo && numDemoFrames != 1 ) {
			minTic = lastDemoTic + USERCMD_PER_DEMO_FRAME;
		} else {
			// timedemos and demoshots will run as fast as they can, other demos
			// will not run more than 30 hz
			minTic = latchedTicNumber;
		}
	} else if ( writeDemo ) {
		minTic = lastGameTic + USERCMD_PER_DEMO_FRAME;		// demos are recorded at 30 hz
	}

	// fixedTic lets us run a forced number of usercmd each frame without timing
	if ( com_fixedTic.GetInteger() ) {
		minTic = latchedTicNumber;
	}

	// libretro: NEVER block here. Core_MillisecondsPrecise() is frame-quantized
	// and only advances between retro_run() calls, so spinning until
	// com_ticNumber reaches minTic can never make progress within a frame -
	// this hung engine init, where ShowLoadingGui() pumps session->Frame()
	// before the first tic has elapsed (and it would hang every frame at
	// framerates above USERCMD_HZ, e.g. a 120Hz display with framerate=auto).
	// If no new tic has arrived yet, gameTicsToRun below is simply 0 and we
	// render this frame without advancing the game; the tic arrives on a
	// subsequent retro_run. The old wait produced the same total tic count,
	// just by blocking inside one frame instead of spreading across frames.
	(void)minTic;
	Com_UpdateFrameTime();
	latchedTicNumber = com_ticNumber;

	if ( linkGame == LINK_COOP ) {
		GuiFrameEvents();
		CoopFrame();
		return;
	}
	if ( linkGame == LINK_AHEAD ) {
		// nothing is played on the level: it only is there
		GuiFrameEvents();
		usercmdGen->GetDirectUsercmd();
		lastGameTic = latchedTicNumber;
		return;
	}

	if ( authEmitTimeout ) {
		// waiting for a game auth
		if ( Core_Milliseconds() > authEmitTimeout ) {
			// expired with no reply
			// means that if a firewall is blocking the master, we will let through
			common->DPrintf( "no reply from auth\n" );
			if ( authWaitBox ) {
				// close the wait box
				StopBox();
				authWaitBox = false;
			}
			if ( cdkey_state == CDKEY_CHECKING ) {
				cdkey_state = CDKEY_OK;
			}
			if ( xpkey_state == CDKEY_CHECKING ) {
				xpkey_state = CDKEY_OK;
			}
			// maintain this empty as it's set by auth denials
			authMsg.Empty();
			authEmitTimeout = 0;
			SetCDKeyGuiVars();
		}
	}

	// send frame and mouse events to active guis
	GuiFrameEvents();

	// advance demos
	if ( readDemo ) {
		AdvanceRenderDemo( false );
		return;
	}

	//------------ single player game tics --------------

	if ( ( !mapSpawned && !viewMapActive ) || guiActive ) {
		// early exit, won't do RunGameTic .. but still need to update mouse position for GUIs
		usercmdGen->GetDirectUsercmd();
	}

	if ( !mapSpawned ) {
		return;
	}

	if ( guiActive ) {
		lastGameTic = latchedTicNumber;
		return;
	}

	// in message box / GUIFrame, idSessionLocal::Frame is used for GUI interactivity
	// but we early exit to avoid running game frames
	if ( idAsyncNetwork::IsActive() ) {
		return;
	}

	// check for user info changes
	if ( cvarSystem->GetModifiedFlags() & CVAR_USERINFO ) {
		mapSpawnData.userInfo[0] = *cvarSystem->MoveCVarsToDict( CVAR_USERINFO );
		game->SetUserInfo( 0, mapSpawnData.userInfo[0], false, false );
		cvarSystem->ClearModifiedFlags( CVAR_USERINFO );
	}

	// see how many usercmds we are going to run
	int	numCmdsToRun = latchedTicNumber - lastGameTic;

	// don't let a long onDemand sound load unsync everything
	if ( timeHitch ) {
		int	skip = timeHitch / USERCMD_MSEC;
		lastGameTic += skip;
		numCmdsToRun -= skip;
		timeHitch = 0;
	}

	// don't get too far behind after a hitch
	if ( numCmdsToRun > 10 ) {
		lastGameTic = latchedTicNumber - 10;
	}

	// never use more than USERCMD_PER_DEMO_FRAME,
	// which makes it go into slow motion when recording
	if ( writeDemo ) {
		int fixedTic = USERCMD_PER_DEMO_FRAME;
		if ( numCmdsToRun < fixedTic ) {
			// libretro: Frame() no longer blocks until enough tics have
			// elapsed, so a full demo frame's worth may not have accumulated
			// yet; render this frame and try again next retro_run instead of
			// hitting the fatal "numCmdsToRun < fixedTic" error.
			return;
		}
		// we may need to dump older commands
		lastGameTic = latchedTicNumber - fixedTic;
	} else if ( com_fixedTic.GetInteger() > 0 ) {
		// this may cause commands run in a previous frame to
		// be run again if we are going at above the real time rate
		lastGameTic = latchedTicNumber - com_fixedTic.GetInteger();
	}

	// force only one game frame update this frame.  the game code requests this after skipping cinematics
	// so we come back immediately after the cinematic is done instead of a few frames later which can
	// cause sounds played right after the cinematic to not play.
	if ( syncNextGameFrame ) {
		lastGameTic = latchedTicNumber - 1;
		syncNextGameFrame = false;
	}

	// create client commands, which will be sent directly
	// to the game
	if ( com_showTics.GetBool() ) {
		common->Printf( "%i ", latchedTicNumber - lastGameTic );
	}

	int	gameTicsToRun = latchedTicNumber - lastGameTic;
	int i;
	for ( i = 0 ; i < gameTicsToRun ; i++ ) {
		RunGameTic();
		if ( !mapSpawned ) {
			// exited game play
			break;
		}
		if ( syncNextGameFrame ) {
			// long game frame, so break out and continue executing as if there was no hitch
			break;
		}
	}
}

/*
===============
Session_CreditsCommand

What Quake 4's credits ask for: "exec fadeSound <dB> <seconds>" and
"exec disconnect" at their end or when they are left
===============
*/
static const char *Session_CreditsCommand( const char *menuCommand ) {
	idCmdArgs args;

	args.TokenizeString( menuCommand, false );
	for ( int i = 0; i < args.Argc(); i++ ) {
		if ( !idStr::Icmp( args.Argv( i ), "fadeSound" ) && sessLocal.sw ) {
			for ( int c = 0; c < SOUND_MAX_CLASSES; c++ ) {
				sessLocal.sw->FadeSoundClasses( c, -idMath::Fabs( atof( args.Argv( i + 1 ) ) ), atof( args.Argv( i + 2 ) ) );
			}
		} else if ( !idStr::Icmp( args.Argv( i ), "disconnect" ) ) {
			cmdSystem->BufferCommandText( CMD_EXEC_INSERT, "stoprecording ; disconnect" );
		}
	}
	return "";
}

/*
===============
idSessionLocal::ImageSave
===============
*/
unsigned int idSessionLocal::ImageSave( void ) {
	static bool named;

	ImageAhead( false );
	if ( !mapSpawned || MapLoadInProgress() || loadingSaveGame || savegameFile || msgRunning
			|| linkGame != LINK_NONE || readDemo || writeDemo || cmdDemoFile || viewMapActive || guiTest ) {
		ImageForget();
		return MEM_IMAGE_NONE;
	}
	if ( !named ) {
		game->ImageGlobals();
		uiManager->ImageGlobals();
		named = true;
	}
	if ( !Mem_GameImageSave() ) {
		ImageForget();
		return MEM_IMAGE_NONE;
	}

	const unsigned int number = Mem_GameImageNewest();
	sessImage_t &image = sess_images[ number % MEM_IMAGES ];

	// (it may have let go of old ones)
	ImageForget( Mem_GameImageOldest() );

	image.ticNumber = com_ticNumber;
	image.ticPhase = Com_GetTicPhase();
	image.latchedTicNumber = latchedTicNumber;
	image.lastGameTic = lastGameTic;
	image.timeHitch = timeHitch;
	image.logIndex = logIndex;
	image.statIndex = statIndex;
	image.syncNextGameFrame = syncNextGameFrame;
	image.wipeMaterial = wipeMaterial;
	image.wipeStartTime = wipeStartTime;
	image.wipeStopTime = wipeStopTime;
	image.wipeHold = wipeHold;
	image.input.Clear( false );
	usercmdGen->WriteToSavestate( &image.input );
	soundSystemLocal.ImageSave( image.sound );
	idSampleDecoder::ImageSave( number );
	cmdSystem->ImageSave( image.commands );
	renderSystem->ImageSave( number );
	return number;
}

/*
===============
idSessionLocal::ImageRestore
===============
*/
bool idSessionLocal::ImageRestore( unsigned int number ) {
	const sessImage_t &image = sess_images[ number % MEM_IMAGES ];

	// the game first: the rest points into it
	if ( !Mem_GameImageRestore( number ) ) {
		return false;
	}
	ImageAhead( false );
	renderSystem->ImageRestore( number );
	idSampleDecoder::ImageRestore( number );
	game->ImageRestore( number );
	soundSystemLocal.ImageRestore( image.sound );
	cmdSystem->ImageRestore( image.commands );

	Com_SetTicNumber( image.ticNumber );
	Com_SetTicPhase( image.ticPhase );
	latchedTicNumber = image.latchedTicNumber;
	lastGameTic = image.lastGameTic;
	timeHitch = image.timeHitch;
	logIndex = image.logIndex;
	statIndex = image.statIndex;
	syncNextGameFrame = image.syncNextGameFrame;
	wipeMaterial = image.wipeMaterial;
	wipeStartTime = image.wipeStartTime;
	wipeStopTime = image.wipeStopTime;
	wipeHold = image.wipeHold;

	idFile_Memory from( "image", (const char *)image.input.GetDataPtr(), image.input.Length() );
	usercmdGen->ReadFromSavestate( &from );
	return true;
}

/*
===============
idSessionLocal::ImageForget
===============
*/
void idSessionLocal::ImageForget( unsigned int oldest ) {
	if ( Mem_GameImageNewest() == MEM_IMAGE_NONE ) {
		return;
	}
	Mem_GameImageForget( oldest );
	renderSystem->ImageForget( oldest );
	idSampleDecoder::ImageForget( oldest );
	game->ImageForget( oldest );
}

/*
===============
idSessionLocal::ImageAhead
===============
*/
void idSessionLocal::ImageAhead( bool ahead ) {
	imageAhead = ahead;
	cmdSystem->Hold( ahead );
}

// for what has nothing else of the session
void Session_ImageForget( void ) {
	sessLocal.ImageForget();
}

/*
===============
idSessionLocal::RunGameTic
===============
*/
void idSessionLocal::RunGameTic() {
	logCmd_t	logCmd;
	usercmd_t	cmd;
	usercmd_t	coopAll[ COOP_PLAYERS ];
	const bool	coop = linkGame == LINK_COOP;

	// if we are doing a command demo, read or write from the file
	if ( cmdDemoFile ) {
		if ( !cmdDemoFile->Read( &logCmd, sizeof( logCmd ) ) ) {
			common->Printf( "Command demo completed at logIndex %i\n", logIndex );
			fileSystem->CloseFile( cmdDemoFile );
			cmdDemoFile = NULL;
			// we fall out of the demo to normal commands
			// the impulse and chat character toggles may not be correct, and the view
			// angle will definitely be wrong
		} else {
			cmd                    = logCmd.cmd;
#ifdef MSB_FIRST
			cmd.angles[0]          = D3_Swap16( cmd.angles[0] );
			cmd.angles[1]          = D3_Swap16( cmd.angles[1] );
			cmd.angles[2]          = D3_Swap16( cmd.angles[2] );
			cmd.sequence           = D3_Swap32( cmd.sequence );
			logCmd.consistencyHash = D3_Swap32( logCmd.consistencyHash );
#endif
		}
	}

	// if we didn't get one from the file, get it locally
	if ( coop ) {
		for ( int i = 0; i < coopPlayers; i++ ) {
			if ( coopLeft[ i ] ) {
				memset( &coopAll[ i ], 0, sizeof( coopAll[ i ] ) );
			} else {
				coopAll[ i ] = coopCmds[ i ][ coopTic % COOP_WINDOW ];
			}
		}
		cmd = coopAll[ coopSelf ];
	} else if ( !cmdDemoFile ) {
		// get a locally created command
		cmd = usercmdGen->GetDirectUsercmd();
		lastGameTic++;
	}

	// run the game logic every player move
	gameReturn_t	ret = game->RunFrame( coop ? coopAll : &cmd );

	// check for constency failure from a recorded command
	if ( cmdDemoFile ) {
		if ( ret.consistencyHash != logCmd.consistencyHash ) {
			common->Printf( "Consistency failure on logIndex %i\n", logIndex );
			Stop();
			return;
		}
	}

	// save the cmd for cmdDemo archiving
	if ( logIndex < MAX_LOGGED_USERCMDS ) {
		loggedUsercmds[logIndex].cmd = cmd;
		// save the consistencyHash for demo playback verification
		loggedUsercmds[logIndex].consistencyHash = ret.consistencyHash;
		if (logIndex % 30 == 0 && statIndex < MAX_LOGGED_STATS) {
			loggedStats[statIndex].health = ret.health;
			loggedStats[statIndex].heartRate = ret.heartRate;
			loggedStats[statIndex].stamina = ret.stamina;
			loggedStats[statIndex].combat = ret.combat;
			statIndex++;
		}
		logIndex++;
	}

	syncNextGameFrame = ret.syncNextGameFrame;

	if ( ret.sessionCommand[0] && !imageAhead ) {
		idCmdArgs args;

		args.TokenizeString( ret.sessionCommand, false );

		if ( !idStr::Icmp( args.Argv(0), "map" ) ) {
			// get current player states
			for ( int i = 0 ; i < numClients ; i++ ) {
				mapSpawnData.persistentPlayerInfo[i] = game->GetPersistentPlayerInfo( i );
			}
			// clear the devmap key on serverinfo, so player spawns
			// won't get the map testing items
			mapSpawnData.serverInfo.Delete( "devmap" );

			// go to the next map; Quake 4 comes to some of them twice, and says
			// after the name which time it is
			cvarSystem->SetCVarString( "si_entityFilter", args.Argv(2) );
			MoveToNewMap( args.Argv(1) );
			if ( coop && !coopVersus ) {
				CoopKeep( args.Argv(1), args.Argv(2) );
			}
		} else if ( !idStr::Icmp( args.Argv(0), "devmap" ) ) {
			mapSpawnData.serverInfo.Set( "devmap", "1" );
			cvarSystem->SetCVarString( "si_entityFilter", args.Argv(2) );
			MoveToNewMap( args.Argv(1) );
		} else if ( !idStr::Icmp( args.Argv(0), "autosave" ) ) {
			// Quake 4 has places for it. Frames that are run again, ahead of
			// the picture or from a savestate, come to the same one again
			const int tic = game->GetTimeGroupTime( 0 );
			if ( !com_disableAutoSaves.GetBool() && linkGame == LINK_NONE
					&& ( abs( tic - autosaveTime ) > 1000 || autosaveMap.Icmp( currentMapName ) ) ) {
				autosaveTime = tic;
				autosaveMap = currentMapName;
				idStr mapName = mapSpawnData.serverInfo.GetString( "si_map" );
				SaveGame( GetAutoSaveName( mapName ), true, "Autosave_" + mapName );
			}
		} else if ( !idStr::Icmp( args.Argv(0), "died" ) ) {
			// restart on the same map
			UnloadMap();
			SetGUI(guiRestartMenu, NULL);
		} else if ( !idStr::Icmp( args.Argv(0), "credits" ) && guiGameOver ) {
			// over the level, whose music plays on. They leave it themselves
			SetGUI( guiGameOver, Session_CreditsCommand );
			guiGameOver->Activate( true, com_frameTime );
		} else if ( !idStr::Icmp( args.Argv(0), "disconnect" ) || !idStr::Icmp( args.Argv(0), "credits" ) ) {
			cmdSystem->BufferCommandText( CMD_EXEC_INSERT, "stoprecording ; disconnect" );
		}
	}
}

/*
===============
idSessionLocal::Init

Called in an orderly fashion at system startup,
so commands, cvars, files, etc are all available
===============
*/
void LinkPlay_f( const idCmdArgs &args );
void LinkImpulse_f( const idCmdArgs &args );

void idSessionLocal::Init() {

	common->Printf( "----- Initializing Session -----\n" );

	cmdSystem->AddCommand( "writePrecache", Sess_WritePrecache_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "writes precache commands" );

#ifndef	ID_DEDICATED
	cmdSystem->AddCommand( "map", Session_Map_f, CMD_FL_SYSTEM, "loads a map", idCmdSystem::ArgCompletion_MapName );
	cmdSystem->AddCommand( "devmap", Session_DevMap_f, CMD_FL_SYSTEM, "loads a map in developer mode", idCmdSystem::ArgCompletion_MapName );
	cmdSystem->AddCommand( "viewMap", Session_ViewMap_f, CMD_FL_SYSTEM, "shows a map without a game in it", idCmdSystem::ArgCompletion_MapName );
	cmdSystem->AddCommand( "testmap", Session_TestMap_f, CMD_FL_SYSTEM, "tests a map", idCmdSystem::ArgCompletion_MapName );

	cmdSystem->AddCommand( "writeCmdDemo", Session_WriteCmdDemo_f, CMD_FL_SYSTEM, "writes a command demo" );
	cmdSystem->AddCommand( "playCmdDemo", Session_PlayCmdDemo_f, CMD_FL_SYSTEM, "plays back a command demo" );
	cmdSystem->AddCommand( "timeCmdDemo", Session_TimeCmdDemo_f, CMD_FL_SYSTEM, "times a command demo" );
	cmdSystem->AddCommand( "exitCmdDemo", Session_ExitCmdDemo_f, CMD_FL_SYSTEM, "exits a command demo" );

	cmdSystem->AddCommand( "recordDemo", Session_RecordDemo_f, CMD_FL_SYSTEM, "records a demo" );
	cmdSystem->AddCommand( "stopRecording", Session_StopRecordingDemo_f, CMD_FL_SYSTEM, "stops demo recording" );
	cmdSystem->AddCommand( "playDemo", Session_PlayDemo_f, CMD_FL_SYSTEM, "plays back a demo", idCmdSystem::ArgCompletion_DemoName );
	cmdSystem->AddCommand( "timeDemo", Session_TimeDemo_f, CMD_FL_SYSTEM, "times a demo", idCmdSystem::ArgCompletion_DemoName );
	cmdSystem->AddCommand( "timeDemoQuit", Session_TimeDemoQuit_f, CMD_FL_SYSTEM, "times a demo and quits", idCmdSystem::ArgCompletion_DemoName );
	cmdSystem->AddCommand( "compressDemo", Session_CompressDemo_f, CMD_FL_SYSTEM, "compresses a demo file", idCmdSystem::ArgCompletion_DemoName );
#endif

	cmdSystem->AddCommand( "linkPlay", LinkPlay_f, CMD_FL_SYSTEM, "opens the link page" );
	cmdSystem->AddCommand( "linkImpulse", LinkImpulse_f, CMD_FL_SYSTEM, "internal - an impulse for the next co-operative command" );
	cmdSystem->AddCommand( "disconnect", Session_Disconnect_f, CMD_FL_SYSTEM, "disconnects from a game" );

	cmdSystem->AddCommand( "demoShot", Session_DemoShot_f, CMD_FL_SYSTEM, "writes a screenshot for a demo" );
	cmdSystem->AddCommand( "testGUI", Session_TestGUI_f, CMD_FL_SYSTEM, "tests a gui" );

#ifndef	ID_DEDICATED
	cmdSystem->AddCommand( "saveGame", SaveGame_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "saves a game" );
	cmdSystem->AddCommand( "loadGame", LoadGame_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "loads a game", idCmdSystem::ArgCompletion_SaveGame );
#endif

	cmdSystem->AddCommand( "takeViewNotes", TakeViewNotes_f, CMD_FL_SYSTEM, "take notes about the current map from the current view" );
	cmdSystem->AddCommand( "takeViewNotes2", TakeViewNotes2_f, CMD_FL_SYSTEM, "extended take view notes" );

	cmdSystem->AddCommand( "rescanSI", Session_RescanSI_f, CMD_FL_SYSTEM, "internal - rescan serverinfo cvars and tell game" );

	cmdSystem->AddCommand( "promptKey", Session_PromptKey_f, CMD_FL_SYSTEM, "prompt and sets the CD Key" );

	cmdSystem->AddCommand( "hitch", Session_Hitch_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "hitches the game" );

	// the same idRenderWorld will be used for all games
	// and demos, insuring that level specific models
	// will be freed
	rw = renderSystem->AllocRenderWorld();
	sw = soundSystem->AllocSoundWorld( rw );

	menuSoundWorld = soundSystem->AllocSoundWorld( rw );

	// we have a single instance of the main menu
#if defined(BOOM3_VR)
	// The VR pack brings the full game's mainmenu.gui, whose new game is a map
	// the demo lacks: only the demo has demo_mainmenu.gui, so it goes first.
	guiMainMenu = NULL;
	if ( !uiManager->CheckGui( "guis/demo_mainmenu.gui" ) )
#endif
	guiMainMenu = uiManager->FindGui( "guis/mainmenu.gui", true, false, true );
	if (!guiMainMenu) {
		guiMainMenu = uiManager->FindGui( "guis/demo_mainmenu.gui", true, false, true );
		demoversion = (guiMainMenu != NULL);
	}
	guiMainMenu_MapList = uiManager->AllocListGUI();
	guiMainMenu_MapList->Config( guiMainMenu, "mapList" );
	idAsyncNetwork::client.serverList.GUIConfig( guiMainMenu, "serverList" );
	guiRestartMenu = uiManager->FindGui( "guis/restart.gui", true, false, true );
	guiGameOver = uiManager->FindGui( "guis/gameover.gui", true, false, true );
	guiMsg = uiManager->FindGui( "guis/msg.gui", true, false, true );
	guiTakeNotes = uiManager->FindGui( "guis/takeNotes.gui", true, false, true );
	guiIntro = uiManager->FindGui( "guis/intro.gui", true, false, true );

	whiteMaterial = declManager->FindMaterial( "_white" );

	guiInGame = NULL;
	guiTest = NULL;

	guiActive = NULL;
	guiHandle = NULL;

	ReadCDKey();
}

/*
===============
idSessionLocal::GetLocalClientNum
===============
*/
int idSessionLocal::GetLocalClientNum() {
	if ( linkGame == LINK_COOP ) {
		return coopSelf;
	}
	if ( idAsyncNetwork::client.IsActive() ) {
		return idAsyncNetwork::client.GetLocalClientNum();
	} else if ( idAsyncNetwork::server.IsActive() ) {
		if ( idAsyncNetwork::serverDedicated.GetInteger() == 0 ) {
			return 0;
		} else if ( idAsyncNetwork::server.IsClientInGame( idAsyncNetwork::serverDrawClient.GetInteger() ) ) {
			return idAsyncNetwork::serverDrawClient.GetInteger();
		} else {
			return -1;
		}
	} else {
		return 0;
	}
}

/*
===============
idSessionLocal::SetPlayingSoundWorld
===============
*/
void idSessionLocal::SetPlayingSoundWorld() {
	if ( guiActive && ( guiActive == guiMainMenu || guiActive == guiIntro || guiActive == guiLoading || ( guiActive == guiMsg && !mapSpawned ) ) ) {
		soundSystem->SetPlayingSoundWorld( menuSoundWorld );
	} else {
		soundSystem->SetPlayingSoundWorld( sw );
	}
}

/*
===============
idSessionLocal::TimeHitch

this is used by the sound system when an OnDemand sound is loaded, so the game action
doesn't advance and get things out of sync
===============
*/
void idSessionLocal::TimeHitch( int msec ) {
	timeHitch += msec;
}

/*
=================
idSessionLocal::ReadCDKey
=================
*/
void idSessionLocal::ReadCDKey( void ) {
	idStr filename;
	idFile *f;
	char buffer[32];

	cdkey_state = CDKEY_UNKNOWN;

	filename = CDKEY_FILEPATH;
	f = fileSystem->OpenExplicitFileRead( fileSystem->RelativePathToOSPath( filename, "fs_configpath" ) );

	// try the install path, which is where the cd installer and steam put it
	if ( !f )
		f = fileSystem->OpenExplicitFileRead( fileSystem->RelativePathToOSPath( filename, "fs_basepath" ) );

	if ( !f ) {
		common->Printf( "Couldn't read %s.\n", filename.c_str() );
		cdkey[ 0 ] = '\0';
	} else {
		memset( buffer, 0, sizeof(buffer) );
		f->Read( buffer, CDKEY_BUF_LEN - 1 );
		fileSystem->CloseFile( f );
		idStr::Copynz( cdkey, buffer, CDKEY_BUF_LEN );
	}

	xpkey_state = CDKEY_UNKNOWN;

	filename = XPKEY_FILEPATH;
	f = fileSystem->OpenExplicitFileRead( fileSystem->RelativePathToOSPath( filename, "fs_configpath" ) );

	// try the install path, which is where the cd installer and steam put it
	if ( !f )
		f = fileSystem->OpenExplicitFileRead( fileSystem->RelativePathToOSPath( filename, "fs_basepath" ) );

	if ( !f ) {
		common->Printf( "Couldn't read %s.\n", filename.c_str() );
		xpkey[ 0 ] = '\0';
	} else {
		memset( buffer, 0, sizeof(buffer) );
		f->Read( buffer, CDKEY_BUF_LEN - 1 );
		fileSystem->CloseFile( f );
		idStr::Copynz( xpkey, buffer, CDKEY_BUF_LEN );
	}
}

/*
================
idSessionLocal::WriteCDKey
================
*/
void idSessionLocal::WriteCDKey( void ) {
	idStr filename;
	idFile *f;
	const char *OSPath;

	filename = CDKEY_FILEPATH;
	// OpenFileWrite advertises creating directories to the path if needed, but that won't work with a '..' in the path
	// occasionally on windows, but mostly on Linux and OSX, the fs_configpath/base may not exist in full
	OSPath = fileSystem->BuildOSPath( cvarSystem->GetCVarString( "fs_configpath" ), BASE_GAMEDIR, CDKEY_FILE );
	fileSystem->CreateOSPath( OSPath );
	f = fileSystem->OpenFileWrite( filename, "fs_configpath" );
	if ( !f ) {
		common->Printf( "Couldn't write %s.\n", filename.c_str() );
		return;
	}
	f->Printf( "%s%s", cdkey, CDKEY_TEXT );
	fileSystem->CloseFile( f );

	filename = XPKEY_FILEPATH;
	f = fileSystem->OpenFileWrite( filename, "fs_configpath" );
	if ( !f ) {
		common->Printf( "Couldn't write %s.\n", filename.c_str() );
		return;
	}
	f->Printf( "%s%s", xpkey, CDKEY_TEXT );
	fileSystem->CloseFile( f );
}

/*
===============
idSessionLocal::ClearKey
===============
*/
void idSessionLocal::ClearCDKey( bool valid[ 2 ] ) {
	if ( !valid[ 0 ] ) {
		memset( cdkey, 0, CDKEY_BUF_LEN );
		cdkey_state = CDKEY_UNKNOWN;
	} else if ( cdkey_state == CDKEY_CHECKING ) {
		// if a key was in checking and not explicitely asked for clearing, put it back to ok
		cdkey_state = CDKEY_OK;
	}
	if ( !valid[ 1 ] ) {
		memset( xpkey, 0, CDKEY_BUF_LEN );
		xpkey_state = CDKEY_UNKNOWN;
	} else if ( xpkey_state == CDKEY_CHECKING ) {
		xpkey_state = CDKEY_OK;
	}
	WriteCDKey( );
}

/*
================
idSessionLocal::GetCDKey
================
*/
const char *idSessionLocal::GetCDKey( bool xp ) {
	if ( !xp ) {
		return cdkey;
	}
	if ( xpkey_state == CDKEY_OK || xpkey_state == CDKEY_CHECKING ) {
		return xpkey;
	}
	return NULL;
}

// digits to letters table
#define CDKEY_DIGITS "TWSBJCGD7PA23RLH"

/*
===============
idSessionLocal::EmitGameAuth
we toggled some key state to CDKEY_CHECKING. send a standalone auth packet to validate
===============
*/
void idSessionLocal::EmitGameAuth( void ) {
	// make sure the auth reply is empty, we use it to indicate an auth reply
	authMsg.Empty();
	if ( idAsyncNetwork::client.SendAuthCheck( cdkey_state == CDKEY_CHECKING ? cdkey : NULL, xpkey_state == CDKEY_CHECKING ? xpkey : NULL ) ) {
		authEmitTimeout = Core_Milliseconds() + CDKEY_AUTH_TIMEOUT;
		common->DPrintf( "authing with the master..\n" );
	} else {
		// net is not available
		common->DPrintf( "sendAuthCheck failed\n" );
		if ( cdkey_state == CDKEY_CHECKING ) {
			cdkey_state = CDKEY_OK;
		}
		if ( xpkey_state == CDKEY_CHECKING ) {
			xpkey_state = CDKEY_OK;
		}
	}
}

/*
================
idSessionLocal::CheckKey
the function will only modify keys to _OK or _CHECKING if the offline checks are passed
if the function returns false, the offline checks failed, and offline_valid holds which keys are bad
================
*/
bool idSessionLocal::CheckKey( const char *key, bool netConnect, bool offline_valid[ 2 ] ) {
	char lkey[ 2 ][ CDKEY_BUF_LEN ];
	char l_chk[ 2 ][ 3 ];
	char s_chk[ 3 ];
	int imax,i_key;
	unsigned int checksum, chk8;
	bool edited_key[ 2 ];

	// make sure have a right input string
	assert( strlen( key ) == ( CDKEY_BUF_LEN - 1 ) * 2 + 4 + 3 + 4 );

	edited_key[ 0 ] = ( key[0] == '1' );
	idStr::Copynz( lkey[0], key + 2, CDKEY_BUF_LEN );
	idStr::ToUpper( lkey[0] );
	idStr::Copynz( l_chk[0], key + CDKEY_BUF_LEN + 2, 3 );
	idStr::ToUpper( l_chk[0] );
	edited_key[ 1 ] = ( key[ CDKEY_BUF_LEN + 2 + 3 ] == '1' );
	idStr::Copynz( lkey[1], key + CDKEY_BUF_LEN + 7, CDKEY_BUF_LEN );
	idStr::ToUpper( lkey[1] );
	idStr::Copynz( l_chk[1], key + CDKEY_BUF_LEN * 2 + 7, 3 );
	idStr::ToUpper( l_chk[1] );

	if ( fileSystem->HasD3XP() ) {
		imax = 2;
	} else {
		imax = 1;
	}
	offline_valid[ 0 ] = offline_valid[ 1 ] = true;
	for( i_key = 0; i_key < imax; i_key++ ) {
		// check that the characters are from the valid set
		int i;
		for ( i = 0; i < CDKEY_BUF_LEN - 1; i++ ) {
			if ( !strchr( CDKEY_DIGITS, lkey[i_key][i] ) ) {
				offline_valid[ i_key ] = false;
				continue;
			}
		}

		if ( edited_key[ i_key ] ) {
			// verify the checksum for edited keys only
			checksum = encoding_crc32( 0, (const uint8_t *)lkey[i_key], CDKEY_BUF_LEN - 1 );
			chk8 = ( checksum & 0xff ) ^ ( ( ( checksum & 0xff00 ) >> 8 ) ^ ( ( ( checksum & 0xff0000 ) >> 16 ) ^ ( ( checksum & 0xff000000 ) >> 24 ) ) );
			idStr::snPrintf( s_chk, 3, "%02X", chk8 );
			if ( idStr::Icmp( l_chk[i_key], s_chk ) != 0 ) {
				offline_valid[ i_key ] = false;
				continue;
			}
		}
	}

	if ( !offline_valid[ 0 ] || !offline_valid[1] ) {
		return false;
	}

	// offline checks passed, we'll return true and optionally emit key check requests
	// the function should only modify the key states if the offline checks passed successfully

	// set the keys, don't send a game auth if we are net connecting
	idStr::Copynz( cdkey, lkey[0], CDKEY_BUF_LEN );
	netConnect ? cdkey_state = CDKEY_OK : cdkey_state = CDKEY_CHECKING;
	if ( fileSystem->HasD3XP() ) {
		idStr::Copynz( xpkey, lkey[1], CDKEY_BUF_LEN );
		netConnect ? xpkey_state = CDKEY_OK : xpkey_state = CDKEY_CHECKING;
	} else {
		xpkey_state = CDKEY_NA;
	}
	if ( !netConnect ) {
		EmitGameAuth();
	}
	SetCDKeyGuiVars();

	return true;
}

/*
===============
idSessionLocal::CDKeysAreValid
checking that the key is present and uses only valid characters
if d3xp is installed, check for a valid xpkey as well
emit an auth packet to the master if possible and needed
===============
*/
bool idSessionLocal::CDKeysAreValid( bool strict ) {
	int i;
	bool emitAuth = false;

	if ( cdkey_state == CDKEY_UNKNOWN ) {
		if ( strlen( cdkey ) != CDKEY_BUF_LEN - 1 ) {
			cdkey_state = CDKEY_INVALID;
		} else {
			for ( i = 0; i < CDKEY_BUF_LEN-1; i++ ) {
				if ( !strchr( CDKEY_DIGITS, cdkey[i] ) ) {
					cdkey_state = CDKEY_INVALID;
					break;
				}
			}
		}
		if ( cdkey_state == CDKEY_UNKNOWN ) {
			cdkey_state = CDKEY_CHECKING;
			emitAuth = true;
		}
	}
	if ( xpkey_state == CDKEY_UNKNOWN ) {
		if ( fileSystem->HasD3XP() ) {
			if ( strlen( xpkey ) != CDKEY_BUF_LEN -1 ) {
				xpkey_state = CDKEY_INVALID;
			} else {
				for ( i = 0; i < CDKEY_BUF_LEN-1; i++ ) {
					if ( !strchr( CDKEY_DIGITS, xpkey[i] ) ) {
						xpkey_state = CDKEY_INVALID;
					}
				}
			}
			if ( xpkey_state == CDKEY_UNKNOWN ) {
				xpkey_state = CDKEY_CHECKING;
				emitAuth = true;
			}
		} else {
			xpkey_state = CDKEY_NA;
		}
	}
	if ( emitAuth ) {
		EmitGameAuth();
	}
	// make sure to keep the mainmenu gui up to date in case we made state changes
	SetCDKeyGuiVars();
	if ( strict ) {
		return cdkey_state == CDKEY_OK && ( xpkey_state == CDKEY_OK || xpkey_state == CDKEY_NA );
	} else {
		return ( cdkey_state == CDKEY_OK || cdkey_state == CDKEY_CHECKING ) && ( xpkey_state == CDKEY_OK || xpkey_state == CDKEY_CHECKING || xpkey_state == CDKEY_NA );
	}
}

/*
===============
idSessionLocal::WaitingForGameAuth
===============
*/
bool idSessionLocal::WaitingForGameAuth( void ) {
	return authEmitTimeout != 0;
}

/*
===============
idSessionLocal::CDKeysAuthReply
===============
*/
void idSessionLocal::CDKeysAuthReply( bool valid, const char *auth_msg ) {
	//assert( authEmitTimeout > 0 );
	if ( authWaitBox ) {
		// close the wait box
		StopBox();
		authWaitBox = false;
	}
	if ( !valid ) {
		common->DPrintf( "auth key is invalid\n" );
		authMsg = auth_msg;
		if ( cdkey_state == CDKEY_CHECKING ) {
			cdkey_state = CDKEY_INVALID;
		}
		if ( xpkey_state == CDKEY_CHECKING ) {
			xpkey_state = CDKEY_INVALID;
		}
	} else {
		common->DPrintf( "client is authed in\n" );
		if ( cdkey_state == CDKEY_CHECKING ) {
			cdkey_state = CDKEY_OK;
		}
		if ( xpkey_state == CDKEY_CHECKING ) {
			xpkey_state = CDKEY_OK;
		}
	}
	authEmitTimeout = 0;
	SetCDKeyGuiVars();
}

/*
===============
idSessionLocal::GetCurrentMapName
===============
*/
const char *idSessionLocal::GetCurrentMapName() {
	return currentMapName.c_str();
}

/*
===============
idSessionLocal::GetSaveGameVersion
===============
*/
int idSessionLocal::GetSaveGameVersion( void ) {
	return savegameVersion;
}

/*
===============
idSessionLocal::GetAuthMsg
===============
*/
const char *idSessionLocal::GetAuthMsg( void ) {
	return authMsg.c_str();
}

/*
===============
G_SessionInsideMapChange

libretro: exposes whether a synchronous map load is in progress, so the
libretro layer can keep audio and the frame clock advancing while
ExecuteMapChange() pumps the loading screen without returning from
retro_run(). See GLimp_SwapBuffers().
===============
*/
bool G_SessionInsideMapChange( void ) {
	return sessLocal.insideExecuteMapChange;
}
