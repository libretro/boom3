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

#ifndef __SESSIONLOCAL_H__
#define __SESSIONLOCAL_H__

#include "idlib/containers/StrList.h"
#include "idlib/Dict.h"
#include "framework/File.h"
#include "framework/Session.h"
#include "framework/UsercmdGen.h"
#include "framework/KeyInput.h"
#include "sys/libretro/link_menu.h"
#include "sys/libretro/link_pace.h"
#include "sys/libretro/link_port.h"
#include "framework/DeclEntityDef.h"
#include "renderer/RenderSystem.h"
#include "renderer/RenderWorld.h"
#include "ui/ListGUI.h"

/*

IsConnectedToServer();
IsGameLoaded();
IsGuiActive();
IsPlayingRenderDemo();

if connected to a server
	if handshaking
	if map loading
	if in game
else if a game loaded
	if in load game menu
	if main menu up
else if playing render demo
else
	if error dialog
	full console

*/

// DG: functions used for improved frame timing - I put them here so they don't end up in the SDK
extern void Com_UpdateFrameTime();
extern bool retro_savestate_active;		// a savestate is made or restored, not a savegame


typedef struct {
	usercmd_t	cmd;
	int			consistencyHash;
} logCmd_t;

struct fileTIME_T {
	int				index;
	ID_TIME_T			timeStamp;

					operator int() const { return timeStamp; }
};

typedef struct {
	idDict			serverInfo;
	idDict			syncedCVars;
	idDict			userInfo[MAX_ASYNC_CLIENTS];
	idDict			persistentPlayerInfo[MAX_ASYNC_CLIENTS];
	usercmd_t		mapSpawnUsercmd[MAX_ASYNC_CLIENTS];		// needed for tracking delta angles
} mapSpawnData_t;

typedef enum {
	TD_NO,
	TD_YES,
	TD_YES_THEN_QUIT
} timeDemo_t;

const int USERCMD_PER_DEMO_FRAME	= 2;
const int CONNECT_TRANSMIT_TIME		= 1000;
const int MAX_LOGGED_USERCMDS		= 60*60*60;	// one hour of single player, 15 minutes of four player

class idSessionLocal : public idSession {
public:

						idSessionLocal();
	virtual				~idSessionLocal();

	virtual void		Init();

	virtual void		Shutdown();

	virtual void		Stop();

	virtual void		UpdateScreen( bool outOfSequence = true );

	virtual void		PacifierUpdate();

	virtual void		Frame();

	virtual bool		IsMultiplayer();

	virtual bool		ProcessEvent( const sysEvent_t *event );

	virtual void		StartMenu( bool playIntro = false );
	virtual void		ExitMenu();
	virtual void		GuiFrameEvents();
	virtual void		SetGUI( idUserInterface *gui, HandleGuiCommand_t handle );

	virtual const char *MessageBox( msgBoxType_t type, const char *message, const char *title = NULL, bool wait = false, const char *fire_yes = NULL, const char *fire_no = NULL, bool network = false  );
	virtual void		StopBox( void );
	virtual void		DownloadProgressBox( backgroundDownload_t *bgl, const char *title, int progress_start = 0, int progress_end = 100 );
	virtual void		SetPlayingSoundWorld();

	virtual void		TimeHitch( int msec );

	virtual void		ReadCDKey( void );
	virtual void		WriteCDKey( void );
	virtual const char *GetCDKey( bool xp );
	virtual bool		CheckKey( const char *key, bool netConnect, bool offline_valid[ 2 ] );
	virtual bool		CDKeysAreValid( bool strict );
	virtual void		ClearCDKey( bool valid[ 2 ] );
	virtual void		SetCDKeyGuiVars( void );
	virtual bool		WaitingForGameAuth( void );
	virtual void		CDKeysAuthReply( bool valid, const char *auth_msg );

	virtual int			GetSaveGameVersion( void );

	virtual const char *GetCurrentMapName();

	//=====================================

	int					GetLocalClientNum();

	void				MoveToNewMap( const char *mapName );

	// loads a map and starts a new game on it
	void				StartNewGame( const char *mapName, bool devmap = false );
	void				PlayIntroGui();

	void				LoadSession( const char *name );
	void				SaveSession( const char *name );

	// called by Draw when the scene to scene wipe is still running
	void				DrawWipeModel();
	void				StartWipe( const char *materialName, bool hold = false);
	void				CompleteWipe();
	void				ClearWipe();

	void				ShowLoadingGui();

	void				ScrubSaveGameFileName( idStr &saveFileName ) const;
	void				FinishSaveGame( void );
	idStr				GetAutoSaveName( const char *mapName ) const;

	bool				LoadGame(const char *saveName, idFile *overrideFile = NULL);
	// DG: added saveFileName so we can set a sensible filename for autosaves (see comment in MoveToNewMap())
	bool				SaveGame(const char *saveName, bool autosave = false, const char* saveFileName = NULL, idFile *overrideFile = NULL);

	// A game in play as it is now, in the process' own memory: an image (see
	// idlib/Heap.h) has a number, and the last 16 are kept. Going back to one leaves it, and those before it. What is done that can
	// not be undone (another level, a menu, a command, a saved game) lets go of
	// all that there are: ImageForget.
	unsigned int		ImageSave( void );		// MEM_IMAGE_NONE when it can not be
	bool				ImageRestore( unsigned int image );
	void				ImageForget( unsigned int oldest = MEM_IMAGE_ALL );
	// The frames that are run are not going to last: nothing of the kind is
	// done, and neither is anything in a menu that is up.
	void				ImageAhead( bool ahead );
	bool				imageAhead;

	bool				QuickSave();
	bool				QuickLoad();

	const char			*GetAuthMsg( void );

	//=====================================

	static idCVar		com_showAngles;
	static idCVar		com_showTics;
	static idCVar		com_minTics;
	static idCVar		com_fixedTic;
	static idCVar		com_showDemo;
	static idCVar		com_skipGameDraw;
	static idCVar		com_wipeSeconds;
	static idCVar		com_guid;
	static idCVar		com_numQuicksaves;
	static idCVar		com_disableAutoSaves;

	static idCVar		gui_configServerRate;

	int					timeHitch;

	bool				menuActive;
	idSoundWorld *		menuSoundWorld;			// so the game soundWorld can be muted

	bool				insideExecuteMapChange;	// draw loading screen and update
												// screen on prints
	int					bytesNeededForMapLoad;	//

	// libretro: incremental (non-blocking) map load. ExecuteMapChange() is
	// split into phases driven one-per-frame from Frame() so retro_run()
	// returns every frame during a load instead of blocking for the whole
	// thing. This is the default for normal map transitions (MoveToNewMap);
	// LoadGame()/savestate restores still use the synchronous back-to-back
	// ExecuteMapChange() path.
	enum mapLoadPhase_t {
		LOAD_IDLE = 0,
		LOAD_BEGIN,
		LOAD_GEOMETRY,
		LOAD_MAP,
		LOAD_SPAWN,
		LOAD_SPAWN_PUMP,
		LOAD_SPAWN_PLAYERS,
		LOAD_SOUND,
		LOAD_SOUND_PUMP,
		LOAD_MEDIA,
		LOAD_MEDIA_PUMP,
		LOAD_WARMUP,
		LOAD_DONE
	};
	mapLoadPhase_t		mapLoadPhase;			// LOAD_IDLE = not loading
	bool				mapLoadNoFadeWipe;		// saved arg across phases
	idStr				mapLoadMapString;		// locals threaded across phases
	idStr				mapLoadFullMapName;
	bool				mapLoadReloadingSameMap;
	int					mapLoadStartTime;
	// deferred post-load action for the async path (MoveToNewMap's autosave):
	bool				mapLoadPendingAutosave;
	bool				mapLoadPendingSaveGameClose;	// close savegameFile in FinishAsyncMapLoad after a deferred loadgame
	int					mapLoadBudget;		// what is left of this frame's
	bool				mapLoadInsidePhase;	// re-entrancy guard: true while a phase runs
	idStr				mapLoadAutosaveMapName;
	idStr				autosaveMap;			// where and when the game last asked for a save
	int					autosaveTime;

	// we don't want to redraw the loading screen for every single
	// console print that happens
	int					lastPacifierTime;

	// this is the information required to be set before ExecuteMapChange() is called,
	// which can be saved off at any time with the following commands so it can all be played back
	mapSpawnData_t		mapSpawnData;
	idStr				currentMapName;			// for checking reload on same level
	bool				mapSpawned;				// cleared on Stop()

	// level-load instrumentation: per-phase wall clock + the filesystem
	// census, printed at MapLoad_MediaFinish. Decides where sub-phase
	// slicing and probe caching would actually pay.
	int					mapLoadPhaseStartMs;
	int					mapLoadTotalStartMs;
	idStr				mapLoadPhaseReport;
	void				MapLoadPhaseMark( const char *phase );

	int					numClients;				// from serverInfo

	int					logIndex;
	logCmd_t			loggedUsercmds[MAX_LOGGED_USERCMDS];
	int					statIndex;
	logStats_t			loggedStats[MAX_LOGGED_STATS];
	int					lastSaveIndex;
	// each game tic, numClients usercmds will be added, until full

	bool				insideUpdateScreen;	// true while inside ::UpdateScreen()

	bool				loadingSaveGame;	// currently loading map from a SaveGame
	idFile *			savegameFile;		// this is the savegame file to load from
	int					savegameVersion;

	idFile *			cmdDemoFile;		// if non-zero, we are reading commands from a file

	int					latchedTicNumber;	// set to com_ticNumber each frame
	int					lastGameTic;		// while latchedTicNumber > lastGameTic, run game frames
	int					lastDemoTic;
	bool				syncNextGameFrame;



	timeDemo_t			timeDemo;
	int					timeDemoStartTime;
	int					numDemoFrames;		// for timeDemo and demoShot
	int					demoTimeOffset;
	renderView_t		currentDemoRenderView;
	// the next one will be read when
	// com_frameTime + demoTimeOffset > currentDemoRenderView.

	// TODO: make this private (after sync networking removal and idnet tweaks)
	idUserInterface *	guiActive;
	HandleGuiCommand_t	guiHandle;

	idUserInterface *	guiInGame;
	idUserInterface *	guiMainMenu;
	idListGUI *			guiMainMenu_MapList;		// easy map list handling
	idUserInterface *	guiRestartMenu;
	idUserInterface *	guiLoading;
	idUserInterface *	guiIntro;
	idUserInterface *	guiGameOver;
	idUserInterface *	guiTest;
	idUserInterface *	guiTakeNotes;

	idUserInterface *	guiMsg;
	idUserInterface *	guiMsgRestore;				// store the calling GUI for restore
	idStr				msgFireBack[ 2 ];
	bool				msgRunning;
	int					msgRetIndex;
	bool				msgIgnoreButtons;

	bool				waitingOnBind;

	const idMaterial *	whiteMaterial;

	const idMaterial *	wipeMaterial;
	// DG: make wiping use Core_Milliseconds() instead of tics
	//     so we can get rid of the AsyncThread
	unsigned			wipeStartTime;
	unsigned			wipeStopTime;
	bool				wipeHold;

#if ID_CONSOLE_LOCK
	int					emptyDrawCount;				// watchdog to force the main menu to restart
#endif

	//=====================================
	void				Clear();

	void				DrawCmdGraph();

	// a level with nobody in it, for data there is no game for
	void				ViewMap( const char *mapName );
	void				DrawViewMap();
	bool				viewMapActive;
	idVec3				viewMapOrigin;
	idVec3				viewMapSky;				// where the sky is seen from
	bool				viewMapHasSky;
	int					viewMapTic;
	short				viewMapDelta[3];		// from the command's angles to the view's
	void				Draw();

	void				WriteCmdDemo( const char *name, bool save = false);
	void				StartPlayingCmdDemo( const char *demoName);
	void				TimeCmdDemo( const char *demoName);
	void				SaveCmdDemoToFile(idFile *file);
	void				LoadCmdDemoFromFile(idFile *file);
	void				StartRecordingRenderDemo( const char *name );
	void				StopRecordingRenderDemo();
	void				StartPlayingRenderDemo( idStr name );
	void				StopPlayingRenderDemo();
	void				CompressDemoFile( const char *scheme, const char *name );
	void				TimeRenderDemo( const char *name, bool twice = false );

	void				AdvanceRenderDemo( bool singleFrameOnly );
	void				RunGameTic();

	void				FinishCmdLoad();
	void				LoadLoadingGui(const char *mapName);

	void				DemoShot( const char *name );

	void				TestGUI( const char *name );

	int					GetBytesNeededForMapLoad( const char *mapName );
	void				SetBytesNeededForMapLoad( const char *mapName, int bytesNeeded );

	void				ExecuteMapChange( bool noFadeWipe = false );

	// libretro incremental load: kick off a deferred (non-blocking) map
	// change, and advance it one phase per frame. AdvanceMapLoad returns
	// true while a load is still in progress.
	void				BeginMapChangeAsync( bool noFadeWipe = false );
	bool				AdvanceMapLoad();
	void				DropMapLoad();
	bool				MapLoadInProgress() const { return mapLoadPhase != LOAD_IDLE; }
	// drive the incremental load from Frame(); returns true if a load was in
	// progress this frame (caller should skip normal game tics and just draw
	// the loading gui). Runs the deferred post-load action on completion.
	bool				DriveAsyncMapLoad();
	void				FinishAsyncMapLoad();
	void				MapLoad_Begin();
	void				MapLoad_Geometry();
	void				MapLoad_Spawn();
	bool				MapLoad_SpawnPump();
	void				MapLoad_SpawnPlayers();
	void				MapLoad_SoundStart();
	bool				MapLoad_SoundPump();
	void				MapLoad_SoundFinish();
	void				MapLoad_Media();
	// MEDIA split for per-frame image loading: Start does models/sound/decl and
	// collects the image list; Pump loads a bounded batch and returns true while
	// more remain; Finish does the post-load render work.
	void				MapLoad_MediaStart();
	bool				MapLoad_MediaPump();
	void				MapLoad_MediaFinish();
	void				MapLoad_Warmup();
	void				MapLoad_Done();
	void				UnloadMap();

	// return true if we actually waiting on an auth reply
	bool				MaybeWaitOnCDKey( void );

	//------------------
	// Session_menu.cpp

	idStrList			loadGameList;
	idStrList			modsList;

	idUserInterface *	GetActiveMenu();

	void				DispatchCommand( idUserInterface *gui, const char *menuCommand, bool doIngame = true );
	void				MenuEvent( const sysEvent_t *event );
	bool				HandleSaveGameMenuCommand( idCmdArgs &args, int &icmd );
	void				HandleInGameCommands( const char *menuCommand );
	void				HandleMainMenuCommands( const char *menuCommand );
	void				HandleChatMenuCommands( const char *menuCommand );
	void				HandleIntroMenuCommands( const char *menuCommand );
	void				HandleRestartMenuCommands( const char *menuCommand );
	void				HandleMsgCommands( const char *menuCommand );
	void				HandleNoteCommands( const char *menuCommand );
	void				GetSaveGameList( idStrList &fileList, idList<fileTIME_T> &fileTimes );
	void				TakeNotes( const char * p, bool extended = false );
	void				UpdateMPLevelShot( void );

	void				SetSaveGameGuiVars( void );
	void				SetMainMenuGuiVars( void );
	void				SetModsMenuGuiVars( void );
	void				SetMainMenuSkin( void );
	void				SetPbMenuGuiVars( void );

	//------------------
	// The link cable: up to four consoles, one game (Session_menu.cpp)

	enum linkGame_t {
		LINK_NONE = 0,
		LINK_AHEAD,				// loads the level of one that is on, to join it
		LINK_COOP				// each runs the game, by every player's commands
	};
	linkGame_t			linkGame;
	int					linkSelected;		// line of the page
	int					linkMoved;			// the last arrow pressed, on what and when
	int					linkMovedKey;
	int					linkMovedTime;
	int					linkOpenedTime;		// the page
	idStr				linkMessage;		// why the last game ended, until something is pressed
	unsigned int		linkDataChecksum;
	bool				linkAheadAsked;		// the level is there, and it has said so
	idDict				linkSavedCVars;		// what the player had them at
	idUserInterface *	guiLink;

	// A co-operative game goes on another day from the last level it came to
	idList<byte>		linkKept;			// this console's file of it, empty for none
	idStr				linkKeptMap;		// and what it says
	int					linkKeptSkill;
	idList<byte>		coopKept;			// the one that goes on, from who has it

	void				LinkKeptRead( void );
	bool				LinkKeptLook( const idList<byte> &kept, idDict &head );
	void				LinkSetKept( struct b3menu_rules &rules );
	void				CoopKeep( const char *map, const char *filter );
	void				CoopKeptSend( void );
	bool				CoopKeptTake( void );

	void				LinkFrame( void );
	void				LinkMenuOpen( void );
	void				LinkMenuGuiVars( void );
	bool				LinkMenuEvent( const sysEvent_t *event );
	void				HandleLinkMenuCommands( const char *menuCommand );
	void				LinkMenuPress( int row );
	void				LinkMenuChange( int row, int dir );
	const char *		LinkNotReady( unsigned end );
	unsigned			LinkReady( int &others );
	const char *		LinkCannotStart( void );
	void				LinkStart( void );
	void				LinkBegin( void );
	void				LinkEnd( const char *why );
	void				LinkSetCVar( const char *name, const char *value );
	void				LinkRestoreCVars( void );

	// A tic is run once every player's command for it is here.  A player's number
	// is his rank among the ends that began the game
	enum {
		COOP_PLAYERS	= B3LINK_ENDS,
		COOP_STAYS		= 0x7fffffff,
		COOP_WINDOW		= 256,	// of each player's kept
		COOP_HASH_TICS	= 30,	// between two comparisons
		COOP_HASHES		= 16
	};
	int					coopPlayers;		// who began it
	int					coopSelf;			// this console's one
	unsigned			coopEnds[ COOP_PLAYERS ];
	unsigned			coopCables[ COOP_PLAYERS ];	// b3link_generation of each when it began
	int					coopLeaves[ COOP_PLAYERS ];	// the tic he is not in any more, COOP_STAYS for none
	bool				coopLeft[ COOP_PLAYERS ];	// and that has been run
	b3menu_rules		coopRules;
	usercmd_t			coopCmds[ COOP_PLAYERS ][ COOP_WINDOW ];
	int					coopTic;			// the next to run
	int					coopMade;			// the next to make this player's command for
	int					coopTaken[ COOP_PLAYERS ];	// the next each other one's is due for
	b3pace_t			coopPace;			// when to make one, and when to run a tic
	int					coopLatched;		// com_ticNumber when last looked at
	int					coopStalled;		// frames without a tic
	int					coopImpulse;		// to put in the next command, 0 for none
	bool				coopSpoken;			// this console has said who plays on it
	unsigned			coopHeard;			// a bit for each who has
	bool				coopStarted;
	bool				coopVersus;			// a deathmatch, and not the campaign
	bool				coopParted;			// the two games are not the same any more
	int					coopAgreed;			// comparisons that found them the same
	int					coopEpoch;			// on every message: what is older than it is for nobody
	int					coopPartings;		// in a row, close to one another
	int					coopPartedTic;		// the last one
	idFile_Memory		coopState;			// console 0's game, on its way to the other
	int					coopStateSize;		// 0 with none on its way
	int					coopStateDone;
	int					coopStateTic;
	idDict				coopUserInfo[ COOP_PLAYERS ];
	struct {
		int				tic[ COOP_PLAYERS ];
		unsigned int	hash[ COOP_PLAYERS ];
	}					coopHashes[ COOP_HASHES ];

	// Who asks for it comes into a game that is on.  All stop, and go on from a
	// saved game of player 0's, that the new one gets as well; in a deathmatch
	// they begin the map again, with the scores and the time that were
	unsigned			coopAsked;			// a bit for each end that did
	idStr				coopAskedMap;		// which they have loaded
	int					coopJoin;			// who comes, -1 for nobody: with the saved game loaded
	bool				coopJoinWait;		// all wait for that
	bool				coopLate;			// this console's player is the one
	idDict				coopScores;			// player 0's, for the match that begins again

	bool				CoopOpen( void ) const;
	void				CoopAdmit( void );
	void				CoopJoinTell( void );
	void				LinkAhead( void );
	void				LinkTellLevel( unsigned end );
	const char *		LinkAheadOver( void );
	void				LinkJoin( void );
	void				CoopBegin( const struct b3menu_rules &rules );
	void				CoopSpeak( void );
	void				CoopListen( void );
	void				CoopStart( void );
	void				CoopFrame( void );
	int					CoopPlayerAt( unsigned end ) const;
	int					CoopReady( void ) const;
	int					CoopLeft( void ) const;
	void				CoopLeave( int player, int tic );
	const char *		CoopMissing( unsigned left );
	void				CoopCompare( int which, int tic, unsigned int hash );
	void				CoopSendState( void );
	void				CoopExpectState( int tic, int size );
	void				CoopReadState( const byte *data, int size );
	void				CoopAgain( void );
	void				CoopTakeState( void );
	void				CoopDrawWaiting( void );

	// DG: true if running the Demo version of Doom3 (for FT_IsDemo, see Common.h)
	bool				IsDemoVersion()
	{
		return demoversion;
	}

private:
	bool				BoxDialogSanityCheck( void );
	void				EmitGameAuth( void );

	typedef enum {
		CDKEY_UNKNOWN,	// need to perform checks on the key
		CDKEY_INVALID,	// that key is wrong
		CDKEY_OK,		// valid
		CDKEY_CHECKING, // sent a check request ( gameAuth only )
		CDKEY_NA		// does not apply, xp key when xp is not present
	} cdKeyState_t;

	static const int	CDKEY_BUF_LEN = 17;
	static const int	CDKEY_AUTH_TIMEOUT = 5000;

	char				cdkey[ CDKEY_BUF_LEN ];
	cdKeyState_t		cdkey_state;
	char				xpkey[ CDKEY_BUF_LEN ];
	cdKeyState_t		xpkey_state;
	int					authEmitTimeout;
	bool				authWaitBox;

	idStr				authMsg;

	bool				demoversion; // DG: true if running the Demo version of Doom3, for FT_IsDemo (see Common.h)
};

extern idSessionLocal	sessLocal;

#endif /* !__SESSIONLOCAL_H__ */
