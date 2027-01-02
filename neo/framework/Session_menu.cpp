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
#include "idlib/LangDict.h"
#include "framework/async/AsyncNetwork.h"
#include "framework/FileSystem.h"
#include "framework/Console.h"
#include "framework/Game.h"
#include "sound/sound.h"
#include "ui/UserInterface.h"
#include "ui/LinkGui.h"
#include <encodings/deflate.h>

#include "framework/Session_local.h"

idCVar	idSessionLocal::gui_configServerRate( "gui_configServerRate", "0", CVAR_GUI | CVAR_ARCHIVE | CVAR_ROM | CVAR_INTEGER, "" );

extern idCVar joy_gamepadLayout; // DG: used here to update bindings window when cvar is changed

// implements the setup for, and commands from, the main menu

/*
==============
idSessionLocal::GetActiveMenu
==============
*/
idUserInterface *idSessionLocal::GetActiveMenu( void ) {
	return guiActive;
}

/*
==============
idSessionLocal::StartMainMenu
==============
*/
void idSessionLocal::StartMenu( bool playIntro ) {
	if ( guiActive == guiMainMenu || imageAhead ) {
		return;
	}
	ImageForget();

	if ( readDemo ) {
		// if we're playing a demo, esc kills it
		UnloadMap();
	}

	// pause the game sound world
	if ( sw != NULL && !sw->IsPaused() ) {
		sw->Pause();
	}

	// start playing the menu sounds
	soundSystem->SetPlayingSoundWorld( menuSoundWorld );

	SetGUI( guiMainMenu, NULL );
	guiMainMenu->HandleNamedEvent( playIntro ? "playIntro" : "noIntro" );


	if(fileSystem->HasD3XP()) {
		guiMainMenu->SetStateString("game_list", common->GetLanguageDict()->GetString( "#str_07202" ));
	} else {
		guiMainMenu->SetStateString("game_list", common->GetLanguageDict()->GetString( "#str_07212" ));
	}

	console->Close();

}

/*
===============
Session_SuggestSaveName

A save needs a name and a name needs a keyboard, and the menu's own Save
button is off while the box for the name is empty.  So the box is given the
first "Save <n>" that is free, and a pad can make a new save.
===============
*/
static idStr session_suggestedSaveName;

// before the memory it is in goes
void Session_ForgetSaveName( void ) {
	session_suggestedSaveName.Clear();
}

static void Session_SuggestSaveName( idUserInterface *gui ) {
	sessLocal.FinishSaveGame();
	idStr game = cvarSystem->GetCVarString( "fs_game" );
	for ( int n = 1; n < 1000; n++ ) {
		session_suggestedSaveName = va( "Save %d", n );
		idStr file = session_suggestedSaveName;
		sessLocal.ScrubSaveGameFileName( file );
		file = "savegames/" + file;
		file.SetFileExtension( ".save" );
		idFile *taken = game.Length() ? fileSystem->OpenFileRead( file, true, game )
				: fileSystem->OpenFileRead( file );
		if ( taken == NULL ) {
			break;
		}
		fileSystem->CloseFile( taken );
	}
	gui->SetStateString( "saveGameName", session_suggestedSaveName );
}

/*
=================
idSessionLocal::SetGUI
=================
*/
void idSessionLocal::SetGUI( idUserInterface *gui, HandleGuiCommand_t handle ) {
	if ( gui != guiActive ) {
		if ( imageAhead ) {
			return;
		}
		ImageForget();
	}
	guiActive = gui;
	guiHandle = handle;
	if ( guiMsgRestore ) {
		common->DPrintf( "idSessionLocal::SetGUI: cleared an active message box\n" );
		guiMsgRestore = NULL;
	}
	if ( !guiActive ) {
		return;
	}

	if ( guiActive == guiMainMenu ) {
		SetSaveGameGuiVars();
		Session_SuggestSaveName( guiActive );
		SetMainMenuGuiVars();
	} else if ( guiActive == guiRestartMenu ) {
		SetSaveGameGuiVars();
	}

	sysEvent_t  ev;
	memset( &ev, 0, sizeof( ev ) );
	ev.evType = SE_NONE;

	guiActive->HandleEvent( &ev, com_frameTime );
	guiActive->Activate( true, com_frameTime );
}

/*
===============
idSessionLocal::ExitMenu
===============
*/
void idSessionLocal::ExitMenu( void ) {
	if ( imageAhead ) {
		return;
	}
	ImageForget();
	guiActive = NULL;

	// go back to the game sounds
	soundSystem->SetPlayingSoundWorld( sw );

	// unpause the game sound world
	if ( sw != NULL && sw->IsPaused() ) {
		sw->UnPause();
	}
}

/*
===============
idListSaveGameCompare
===============
*/
ID_INLINE int idListSaveGameCompare( const fileTIME_T *a, const fileTIME_T *b ) {
	return b->timeStamp - a->timeStamp;
}

/*
===============
RemoveSaveGameFile

One from before the save directory was used lies in the install, and one of
the same name in the save directory hides it: neither is to come back.
===============
*/
static void RemoveSaveGameFile( const char *relativePath ) {
	const idStr name = relativePath;	// (va's, which is used again)
	int i;

	fileSystem->RemoveFile( name );
	for ( i = 0; i < 4; i++ ) {
		idFile *f = fileSystem->OpenFileRead( name );
		if ( !f ) {
			return;
		}
		const idStr path = f->GetFullPath();
		fileSystem->CloseFile( f );
		if ( remove( path ) != 0 ) {
			return;
		}
		fileSystem->ClearDirCache();
	}
}

/*
===============
idSessionLocal::GetSaveGameList
===============
*/
void idSessionLocal::GetSaveGameList( idStrList &fileList, idList<fileTIME_T> &fileTimes ) {
	FinishSaveGame();
	int i;
	idFileList *files;

	// NOTE: no fs_game_base for savegames
	idStr game = cvarSystem->GetCVarString( "fs_game" );
	if( game.Length() ) {
		files = fileSystem->ListFiles( "savegames", ".save", false, false, game );
	} else {
		files = fileSystem->ListFiles( "savegames", ".save" );
	}

	fileList = files->GetList();
	fileSystem->FreeFileList( files );

	for ( i = 0; i < fileList.Num(); i++ ) {
		ID_TIME_T timeStamp;

		fileSystem->ReadFile( "savegames/" + fileList[i], NULL, &timeStamp );
		fileList[i].StripLeading( '/' );
		fileList[i].StripFileExtension();

		fileTIME_T ft;
		ft.index = i;
		ft.timeStamp = timeStamp;
		fileTimes.Append( ft );
	}

	fileTimes.Sort( idListSaveGameCompare );
}

/*
===============
idSessionLocal::SetSaveGameGuiVars
===============
*/
void idSessionLocal::SetSaveGameGuiVars( void ) {
	int i;
	idStr name;
	idStrList fileList;
	idList<fileTIME_T> fileTimes;

	loadGameList.Clear();
	fileList.Clear();
	fileTimes.Clear();

	GetSaveGameList( fileList, fileTimes );

	loadGameList.SetNum( fileList.Num() );
	for ( i = 0; i < fileList.Num(); i++ ) {
		loadGameList[i] = fileList[fileTimes[i].index];

		idLexer src(LEXFL_NOERRORS|LEXFL_NOSTRINGCONCAT);
		int saveTick = CONTENT_AUTHORED_HZ;
		if ( src.LoadFile( va("savegames/%s.txt", loadGameList[i].c_str()) ) ) {
			idToken tok;
			src.ReadToken( &tok );
			name = tok;
			/* second token is the level shot, third - if present - is the
			 * tick the save was taken at.  Saves written before this
			 * existed have no third token and were all taken at the
			 * standard rate, which is the default above. */
			/* the sidecar is four tokens: save name, map name, level shot,
			 * and then the tick.  Skipping two and reading the third landed
			 * on the level shot, whose atoi is zero, so every save read back
			 * as the default rate no matter what was written. */
			if ( src.ReadToken( &tok ) && src.ReadToken( &tok )
					&& src.ReadToken( &tok ) ) {
				int t = atoi( tok.c_str() );
				if ( t > 0 ) {
					saveTick = t;
				}
			}
		} else {
			name = loadGameList[i];
		}

		/* Mark the ones this session cannot load.  Loading is refused in
		 * LoadGame as well - this is so the refusal is not a surprise. */
		if ( saveTick != USERCMD_HZ ) {
			/* Name the mode, not the number: "60 Hz" told the player the
			 * rate but not which setting to go back to.  A save taken at
			 * the content rate is an Interpolation save whichever way it
			 * was reached - Fixed at 60 output is the same simulation - so
			 * the rate is only worth printing for the Fixed ones. */
			if ( saveTick == CONTENT_AUTHORED_HZ ) {
				name += " [Interpolation]";
			} else {
				name += va( " [Fixed %d Hz]", saveTick );
			}
		}

		name += "\t";

		idStr date = Sys_TimeStampToStr( fileTimes[i].timeStamp );
		name += date;

		guiActive->SetStateString( va("loadgame_item_%i", i), name);
	}
	guiActive->DeleteStateVar( va("loadgame_item_%i", fileList.Num()) );

	guiActive->SetStateString( "loadgame_sel_0", "-1" );
	guiActive->SetStateString( "loadgame_shot", "guis/assets/blankLevelShot" );

}

/*
===============
idSessionLocal::SetModsMenuGuiVars
===============
*/
void idSessionLocal::SetModsMenuGuiVars( void ) {
	int i;
	idModList *list = fileSystem->ListMods();

	modsList.SetNum( list->GetNumMods() );

	// Build the gui list
	for ( i = 0; i < list->GetNumMods(); i++ ) {
		guiActive->SetStateString( va("modsList_item_%i", i), list->GetDescription( i ) );
		modsList[i] = list->GetMod( i );
	}
	guiActive->DeleteStateVar( va("modsList_item_%i", list->GetNumMods()) );
	guiActive->SetStateString( "modsList_sel_0", "-1" );

	fileSystem->FreeModList( list );
}


/*
===============
idSessionLocal::SetMainMenuSkin
===============
*/
void idSessionLocal::SetMainMenuSkin( void ) {
	// skins
	idStr str = cvarSystem->GetCVarString( "mod_validSkins" );
	idStr uiSkin = cvarSystem->GetCVarString( "ui_skin" );
	idStr skin;
	int skinId = 1;
	int count = 1;
	while ( str.Length() ) {
		int n = str.Find( ";" );
		if ( n >= 0 ) {
			skin = str.Left( n );
			str = str.Right( str.Length() - n - 1 );
		} else {
			skin = str;
			str = "";
		}
		if ( skin.Icmp( uiSkin ) == 0 ) {
			skinId = count;
		}
		count++;
	}

	for ( int i = 0; i < count; i++ ) {
		guiMainMenu->SetStateInt( va( "skin%i", i+1 ), 0 );
	}
	guiMainMenu->SetStateInt( va( "skin%i", skinId ), 1 );
}

/*
===============
idSessionLocal::SetPbMenuGuiVars
===============
*/
void idSessionLocal::SetPbMenuGuiVars( void ) {
}

/*
===============
idSessionLocal::SetMainMenuGuiVars
===============
*/
void idSessionLocal::SetMainMenuGuiVars( void ) {

	guiMainMenu->SetStateString( "serverlist_sel_0", "-1" );
	guiMainMenu->SetStateString( "serverlist_selid_0", "-1" );

	guiMainMenu->SetStateInt( "com_machineSpec", com_machineSpec.GetInteger() );

	// "inetGame" will hold a hand-typed inet address, which is not archived to a cvar
	guiMainMenu->SetStateString( "inetGame", "" );

	// key bind names
	guiMainMenu->SetKeyBindingNames();

	// flag for in-game menu
	if ( mapSpawned || viewMapActive ) {
		guiMainMenu->SetStateString( "inGame", IsMultiplayer() ? "2" : "1" );
	} else {
		guiMainMenu->SetStateString( "inGame", "0" );
	}

	SetCDKeyGuiVars( );
	guiMainMenu->SetStateString( "nightmare", cvarSystem->GetCVarBool( "g_nightmare" ) ? "1" : "0" );
	guiMainMenu->SetStateString( "browser_levelshot", "guis/assets/splash/pdtempa" );

	// The libretro frontend owns the window, so the retail "Fullscreen"
	// system-options row (windowDef OS3 in mainmenu.gui, bound to the
	// since-removed r_fullscreen cvar) is meaningless here - hide the whole
	// row. Done in the loaded window tree so no game data is modified.
	guiMainMenu->SetChildWinVarVal( "OS3", "visible", "0" );

	// OS3 (fullscreen) sat between OS2 (screen size, y=125) and OS4
	// (brightness, y=175) in Video Settings. With OS3 hidden, move
	// brightness up into the vacated slot (y 175 -> 150) so there is no gap.
	guiMainMenu->SetChildWinVarVal( "OS4", "rect", "34 150 320 16" );

	// Likewise, vsync is the frontend's responsibility, not the core's, so
	// the "Vertical Sync" row in Advanced Options (windowDef ADV5) does 
        // nothing here - hide it too.
	guiMainMenu->SetChildWinVarVal( "ADV5", "visible", "0" );

	// ADV5 (vsync) sat between ADV4 (bump maps, y=116) and ADV7
	// (antialiasing, y=168) on a 26px row pitch. With ADV5 hidden, move
	// ADV7 up into the vacated slot (y 168 -> 142) so the list has no gap.
	guiMainMenu->SetChildWinVarVal( "ADV7", "rect", "20 142 400 16" );

	SetMainMenuSkin();
	// Mods Menu
	SetModsMenuGuiVars();

	guiMsg->SetStateString( "visible_hasxp", fileSystem->HasD3XP() ? "1" : "0" );

	guiMainMenu->SetStateString( "driver_prompt", "0" );

	SetPbMenuGuiVars();
}

/*
==============
idSessionLocal::HandleSaveGameMenuCommands
==============
*/
bool idSessionLocal::HandleSaveGameMenuCommand( idCmdArgs &args, int &icmd ) {
	FinishSaveGame();

	const char *cmd = args.Argv(icmd-1);

	if ( !idStr::Icmp( cmd, "loadGame" ) ) {
		int choice = guiActive->State().GetInt("loadgame_sel_0");
		if ( choice >= 0 && choice < loadGameList.Num() ) {
			sessLocal.LoadGame( loadGameList[choice] );
		}
		return true;
	}

	if ( !idStr::Icmp( cmd, "saveGame" ) ) {
		const char *saveGameName = guiActive->State().GetString("saveGameName");
		if ( saveGameName && saveGameName[0] ) {

			// First see if the file already exists unless they pass '1' to authorize the overwrite
			if ( icmd == args.Argc() || atoi(args.Argv( icmd++ )) == 0 ) {
				idStr saveFileName = saveGameName;
				sessLocal.ScrubSaveGameFileName( saveFileName );
				saveFileName = "savegames/" + saveFileName;
				saveFileName.SetFileExtension(".save");

				idStr game = cvarSystem->GetCVarString( "fs_game" );
				idFile *file;
				if(game.Length()) {
					file = fileSystem->OpenFileRead( saveFileName, true, game );
				} else {
					file = fileSystem->OpenFileRead( saveFileName );
				}

				if ( file != NULL ) {
					fileSystem->CloseFile( file );

					// The file exists, see if it's an autosave
					saveFileName.SetFileExtension(".txt");
					idLexer src(LEXFL_NOERRORS|LEXFL_NOSTRINGCONCAT);
					if ( src.LoadFile( saveFileName ) ) {
						idToken tok;
						src.ReadToken( &tok ); // Name
						src.ReadToken( &tok ); // Map
						src.ReadToken( &tok ); // Screenshot
						if ( !tok.IsEmpty() ) {
							// NOTE: base/ gui doesn't handle that one
							guiActive->HandleNamedEvent( "autosaveOverwriteError" );
							return true;
						}
					}
					guiActive->HandleNamedEvent( "saveGameOverwrite" );
					return true;
				}
			}

			sessLocal.SaveGame( saveGameName );
			SetSaveGameGuiVars( );
			// DG: select item 0 => select savegame just created (should be on top as it's newest)
			guiActive->SetStateInt( "loadgame_sel_0", 0 );
			if ( !session_suggestedSaveName.Cmp( guiActive->State().GetString( "saveGameName" ) ) ) {
				Session_SuggestSaveName( guiActive );
			}
			guiActive->StateChanged( com_frameTime );
		}
		return true;
	}

	if ( !idStr::Icmp( cmd, "deleteGame" ) ) {
		int choice = guiActive->State().GetInt( "loadgame_sel_0" );
		if ( choice >= 0 && choice < loadGameList.Num() ) {
			RemoveSaveGameFile( va("savegames/%s.save", loadGameList[choice].c_str()) );
			RemoveSaveGameFile( va("savegames/%s.tga", loadGameList[choice].c_str()) );
			RemoveSaveGameFile( va("savegames/%s.txt", loadGameList[choice].c_str()) );
			SetSaveGameGuiVars( );
			guiActive->StateChanged( com_frameTime );
		}
		return true;
	}

	if ( !idStr::Icmp( cmd, "updateSaveGameInfo" ) ) {
		int choice = guiActive->State().GetInt( "loadgame_sel_0" );
		if ( choice >= 0 && choice < loadGameList.Num() ) {
			const idMaterial *material;

			idStr saveName, description, screenshot;
			idLexer src(LEXFL_NOERRORS|LEXFL_NOSTRINGCONCAT);
			if ( src.LoadFile( va("savegames/%s.txt", loadGameList[choice].c_str()) ) ) {
				idToken tok;

				src.ReadToken( &tok );
				saveName = tok;

				src.ReadToken( &tok );
				description = tok;

				src.ReadToken( &tok );
				screenshot = tok;

			} else {
				saveName = loadGameList[choice];
				description = loadGameList[choice];
				screenshot = "";
			}
			if ( screenshot.Length() == 0 ) {
				screenshot = va("savegames/%s.tga", loadGameList[choice].c_str());
			}
			material = declManager->FindMaterial( screenshot );
			if ( material ) {
				material->ReloadImages( false );
			}
			guiActive->SetStateString( "loadgame_shot",  screenshot );

			saveName.RemoveColors();
			guiActive->SetStateString( "saveGameName", saveName );
			guiActive->SetStateString( "saveGameDescription", description );

			ID_TIME_T timeStamp;
			fileSystem->ReadFile( va("savegames/%s.save", loadGameList[choice].c_str()), NULL, &timeStamp );
			idStr date = Sys_TimeStampToStr(timeStamp);
			int tab = date.Find( '\t' );
			idStr time = date.Right( date.Length() - tab - 1);
			guiActive->SetStateString( "saveGameDate", date.Left( tab ) );
			guiActive->SetStateString( "saveGameTime", time );
		}
		return true;
	}

	return false;
}

/*
==============
idSessionLocal::HandleRestartMenuCommands

Executes any commands returned by the gui
==============
*/
void idSessionLocal::HandleRestartMenuCommands( const char *menuCommand ) {
	// execute the command from the menu
	int icmd;
	idCmdArgs args;

	args.TokenizeString( menuCommand, false );

	for( icmd = 0; icmd < args.Argc(); ) {
		const char *cmd = args.Argv( icmd++ );

		if ( HandleSaveGameMenuCommand( args, icmd ) ) {
			continue;
		}

		if ( !idStr::Icmp( cmd, "restart" ) ) {
			// DG: I adjusted the autosave (file) name when writing it in MoveToNewMap()
			//     so here it must be created in the same way
			idStr saveName = "Autosave_";
			saveName += mapSpawnData.serverInfo.GetString("si_map");
			if ( com_disableAutoSaves.GetBool() // DG: support com_disableAutoSaves
				|| !LoadGame( saveName ) ) {
				// If we can't load the autosave (or they're disabled) then just restart the map
				MoveToNewMap( mapSpawnData.serverInfo.GetString("si_map") );
			}
			continue;
		}

		if ( !idStr::Icmp( cmd, "quit" ) ) {
			ExitMenu();
			common->Quit();
			return;
		}

		if ( !idStr::Icmp ( cmd, "exec" ) ) {
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, args.Argv( icmd++ ) );
			continue;
		}

		if ( !idStr::Icmp( cmd, "play" ) ) {
			if ( args.Argc() - icmd >= 1 ) {
				idStr snd = args.Argv(icmd++);
				sw->PlayShaderDirectly(snd);
			}
			continue;
		}
	}
}

/*
==============
idSessionLocal::HandleIntroMenuCommands

Executes any commands returned by the gui
==============
*/
void idSessionLocal::HandleIntroMenuCommands( const char *menuCommand ) {
	// execute the command from the menu
	int i;
	idCmdArgs args;

	args.TokenizeString( menuCommand, false );

	for( i = 0; i < args.Argc(); ) {
		const char *cmd = args.Argv( i++ );

		if ( !idStr::Icmp( cmd, "startGame" ) ) {
			menuSoundWorld->ClearAllSoundEmitters();
			ExitMenu();
			continue;
		}

		if ( !idStr::Icmp( cmd, "play" ) ) {
			if ( args.Argc() - i >= 1 ) {
				idStr snd = args.Argv(i++);
				menuSoundWorld->PlayShaderDirectly(snd);
			}
			continue;
		}
	}
}

/*
==============
idSessionLocal::UpdateMPLevelShot
==============
*/
void idSessionLocal::UpdateMPLevelShot( void ) {
	char screenshot[ MAX_STRING_CHARS ];
	fileSystem->FindMapScreenshot( cvarSystem->GetCVarString( "si_map" ), screenshot, MAX_STRING_CHARS );
	guiMainMenu->SetStateString( "current_levelshot", screenshot );
}

// helper function to load a mod (from mods menu)
static void loadMod ( const idStr& modName ) {
	// add special case for mods known to need fs_game_base d3xp
	static const char* d3xpMods[] = {
		// TODO: if there are more mods that need d3xp as base
		// (and that are supported by dhewm3), add them here
		"bloodmod_roe",
		"d3le", // The Lost Mission
		"librecoopd3xp",
		"perfected_roe",
		"sikkmodd3xp",
		// Doom 3: Phobos (they haven't released source yet, so it won't work yet,
		//                 but ain't I ever the optimist..)
		"tfphobos"
	};
	const char* baseMod = "";
	for ( int i=0; i < sizeof(d3xpMods)/sizeof(d3xpMods[0]); ++i ) {
		if ( modName.Icmp( d3xpMods[i] ) == 0 ) {
			baseMod = "d3xp";
			break;
		}
	}

	cvarSystem->SetCVarString( "fs_game", modName );
	cvarSystem->SetCVarString( "fs_game_base", baseMod );

	cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "reloadEngine menu\n" );
}

/*
==============
idSessionLocal::HandleMainMenuCommands

Executes any commands returned by the gui
==============
*/
void idSessionLocal::HandleMainMenuCommands( const char *menuCommand ) {
	// execute the command from the menu
	int icmd;
	idCmdArgs args;

	args.TokenizeString( menuCommand, false );

	for( icmd = 0; icmd < args.Argc(); ) {
		const char *cmd = args.Argv( icmd++ );

		if ( HandleSaveGameMenuCommand( args, icmd ) ) {
			continue;
		}

		// always let the game know the command is being run
		if ( game ) {
			game->HandleMainMenuCommands( cmd, guiActive );
		}

		if ( !idStr::Icmp( cmd, "linkMenu" ) ) {
			LinkMenuOpen();
			return;
		}

		if ( !idStr::Icmp( cmd, "startGame" ) ) {
			cvarSystem->SetCVarInteger( "g_skill", guiMainMenu->State().GetInt( "skill" ) );
			if ( icmd < args.Argc() ) {
				StartNewGame( args.Argv( icmd++ ) );
			} else {
				StartNewGame( "game/mars_city1" );
			}
			// need to do this here to make sure com_frameTime is correct or the gui activates with a time that
			// is "however long map load took" time in the past
			common->GUIFrame( false, false );
			SetGUI( guiIntro, NULL );
			guiIntro->StateChanged( com_frameTime, true );
			// stop playing the game sounds
			soundSystem->SetPlayingSoundWorld( menuSoundWorld );

			continue;
		}

		if ( !idStr::Icmp( cmd, "quit" ) ) {
			ExitMenu();
			common->Quit();
			return;
		}

		if ( !idStr::Icmp( cmd, "loadMod" ) ) {
			int choice = guiActive->State().GetInt( "modsList_sel_0" );
			if ( choice >= 0 && choice < modsList.Num() ) {
				loadMod( modsList[ choice ] );
			}
		}

		if ( !idStr::Icmp( cmd, "UpdateServers" ) ) {
			if ( guiActive->State().GetBool( "lanSet" ) ) {
				cmdSystem->BufferCommandText( CMD_EXEC_NOW, "LANScan" );
			} else {
				idAsyncNetwork::GetNETServers();
			}
			continue;
		}

		if ( !idStr::Icmp( cmd, "RefreshServers" ) ) {
			if ( guiActive->State().GetBool( "lanSet" ) ) {
				cmdSystem->BufferCommandText( CMD_EXEC_NOW, "LANScan" );
			} else {
				idAsyncNetwork::client.serverList.NetScan( );
			}
			continue;
		}

		if ( !idStr::Icmp( cmd, "FilterServers" ) ) {
			idAsyncNetwork::client.serverList.ApplyFilter( );
			continue;
		}

		if ( !idStr::Icmp( cmd, "sortServerName" ) ) {
			idAsyncNetwork::client.serverList.SetSorting( SORT_SERVERNAME );
			continue;
		}

		if ( !idStr::Icmp( cmd, "sortGame" ) ) {
			idAsyncNetwork::client.serverList.SetSorting( SORT_GAME );
			continue;
		}

		if ( !idStr::Icmp( cmd, "sortPlayers" ) ) {
			idAsyncNetwork::client.serverList.SetSorting( SORT_PLAYERS );
			continue;
		}

		if ( !idStr::Icmp( cmd, "sortPing" ) ) {
			idAsyncNetwork::client.serverList.SetSorting( SORT_PING );
			continue;
		}

		if ( !idStr::Icmp( cmd, "sortGameType" ) ) {
			idAsyncNetwork::client.serverList.SetSorting( SORT_GAMETYPE );
			continue;
		}

		if ( !idStr::Icmp( cmd, "sortMap" ) ) {
			idAsyncNetwork::client.serverList.SetSorting( SORT_MAP );
			continue;
		}

		if ( !idStr::Icmp( cmd, "serverList" ) ) {
			idAsyncNetwork::client.serverList.GUIUpdateSelected();
			continue;
		}

		if ( !idStr::Icmp( cmd, "LANConnect" ) ) {
			int sel = guiActive->State().GetInt( "serverList_selid_0" );
			cmdSystem->BufferCommandText( CMD_EXEC_NOW, va( "Connect %d\n", sel ) );
			return;
		}

		if ( !idStr::Icmp( cmd, "MAPScan" ) ) {
			const char *gametype = cvarSystem->GetCVarString( "si_gameType" );
			if ( gametype == NULL || *gametype == 0 || idStr::Icmp( gametype, "singleplayer" ) == 0 ) {
				gametype = "Deathmatch";
			}

			int i, num;
			idStr si_map = cvarSystem->GetCVarString("si_map");
			const idDict *dict;

			guiMainMenu_MapList->Clear();
			guiMainMenu_MapList->SetSelection( 0 );
			num = fileSystem->GetNumMaps();
			for ( i = 0; i < num; i++ ) {
				dict = fileSystem->GetMapDecl( i );
				if ( dict && dict->GetBool( gametype ) ) {
					const char *mapName = dict->GetString( "name" );
					if ( mapName[ 0 ] == '\0' ) {
						mapName = dict->GetString( "path" );
					}
					mapName = common->GetLanguageDict()->GetString( mapName );
					guiMainMenu_MapList->Add( i, mapName );
					if ( !si_map.Icmp( dict->GetString( "path" ) ) ) {
						guiMainMenu_MapList->SetSelection( guiMainMenu_MapList->Num() - 1 );
					}
				}
			}
			i = guiMainMenu_MapList->GetSelection( NULL, 0 );
			if ( i >= 0 ) {
				dict = fileSystem->GetMapDecl( i);
			} else {
				dict = NULL;
			}
			cvarSystem->SetCVarString( "si_map", ( dict ? dict->GetString( "path" ) : "" ) );

			// set the current level shot
			UpdateMPLevelShot();
			continue;
		}

		if ( !idStr::Icmp( cmd, "click_mapList" ) ) {
			int mapNum = guiMainMenu_MapList->GetSelection( NULL, 0 );
			const idDict *dict = fileSystem->GetMapDecl( mapNum );
			if ( dict ) {
				cvarSystem->SetCVarString( "si_map", dict->GetString( "path" ) );
			}
			UpdateMPLevelShot();
			continue;
		}

		if ( !idStr::Icmp( cmd, "inetConnect" ) ) {
			const char	*s = guiMainMenu->State().GetString( "inetGame" );

			if ( !s || s[0] == 0 ) {
				// don't put the menu away if there isn't a valid selection
				continue;
			}

			cmdSystem->BufferCommandText( CMD_EXEC_NOW, va( "connect %s", s ) );
			return;
		}

		if ( !idStr::Icmp( cmd, "startMultiplayer" ) ) {
			int dedicated = guiActive->State().GetInt( "dedicated" );
			cvarSystem->SetCVarBool( "net_LANServer", guiActive->State().GetBool( "server_type" ) );
			if ( gui_configServerRate.GetInteger() > 0 ) {
				// guess the best rate for upstream, number of internet clients
				if ( gui_configServerRate.GetInteger() == 5 || cvarSystem->GetCVarBool( "net_LANServer" ) ) {
					cvarSystem->SetCVarInteger( "net_serverMaxClientRate", 25600 );
				} else {
					// internet players
					int n_clients = cvarSystem->GetCVarInteger( "si_maxPlayers" );
					if ( !dedicated ) {
						n_clients--;
					}
					int maxclients = 0;
					switch ( gui_configServerRate.GetInteger() ) {
						case 1:
							// 128 kbits
							cvarSystem->SetCVarInteger( "net_serverMaxClientRate", 8000 );
							maxclients = 2;
							break;
						case 2:
							// 256 kbits
							cvarSystem->SetCVarInteger( "net_serverMaxClientRate", 9500 );
							maxclients = 3;
							break;
						case 3:
							// 384 kbits
							cvarSystem->SetCVarInteger( "net_serverMaxClientRate", 10500 );
							maxclients = 4;
							break;
						case 4:
							// 512 and above..
							cvarSystem->SetCVarInteger( "net_serverMaxClientRate", 14000 );
							maxclients = 4;
							break;
					}
					if ( n_clients > maxclients ) {
						if ( MessageBox( MSG_OKCANCEL, va( common->GetLanguageDict()->GetString( "#str_04315" ), dedicated ? maxclients : Min( 8, maxclients + 1 ) ), common->GetLanguageDict()->GetString( "#str_04316" ), true, "OK" )[ 0 ] == '\0' ) {
							continue;
						}
						cvarSystem->SetCVarInteger( "si_maxPlayers", dedicated ? maxclients : Min( 8, maxclients + 1 ) );
					}
				}
			}

			if ( !dedicated && !cvarSystem->GetCVarBool( "net_LANServer" ) && cvarSystem->GetCVarInteger("si_maxPlayers") > 4 ) {
				// "Dedicated server mode is recommended for internet servers with more than 4 players. Continue in listen mode?"
				if ( !MessageBox( MSG_YESNO, common->GetLanguageDict()->GetString ( "#str_00100625" ), common->GetLanguageDict()->GetString ( "#str_00100626" ), true, "yes" )[ 0 ] ) {
					continue;
				}
			}

			if ( dedicated ) {
				cvarSystem->SetCVarInteger( "net_serverDedicated", 1 );
			} else {
				cvarSystem->SetCVarInteger( "net_serverDedicated", 0 );
			}



			ExitMenu();
			// may trigger a reloadEngine - APPEND
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "SpawnServer\n" );
			return;
		}

		if ( !idStr::Icmp( cmd, "mpSkin")) {
			idStr skin;
			if ( args.Argc() - icmd >= 1 ) {
				skin = args.Argv( icmd++ );
				cvarSystem->SetCVarString( "ui_skin", skin );
				SetMainMenuSkin();
			}
			continue;
		}

		if ( !idStr::Icmp( cmd, "close" ) ) {
			// if we aren't in a game, the menu can't be closed
			if ( mapSpawned ) {
				ExitMenu();
			}
			continue;
		}

		if ( !idStr::Icmp( cmd, "resetdefaults" ) ) {
			cmdSystem->BufferCommandText( CMD_EXEC_NOW, "exec default.cfg" );
			// that unbinds everything: the core's own defaults go on again
			cvarSystem->SetCVarInteger( "lr_keyBinds", 0 );
			cvarSystem->SetCVarInteger( "lr_padBinds", 0 );
			guiMainMenu->SetKeyBindingNames();
			continue;
		}


		if ( !idStr::Icmp( cmd, "bind" ) ) {
			if ( args.Argc() - icmd >= 2 ) {
				int key = atoi( args.Argv( icmd++ ) );
				idStr bind = args.Argv( icmd++ );
				// The keyboard and the pad each have their own: a new pad
				// button takes the place of the pad's, and leaves the
				// keyboard and mouse as they are, which keep up to two.
				if ( !idKeyInput::KeyIsBoundTo( key, bind ) ) {
					const bool pad = key >= K_FIRST_JOY && key <= K_LAST_JOY;
					int bound = 0;
					for ( int k = 0; k < K_LAST_KEY; k++ ) {
						if ( ( k >= K_FIRST_JOY && k <= K_LAST_JOY ) == pad && idKeyInput::KeyIsBoundTo( k, bind ) ) {
							bound++;
						}
					}
					for ( int k = 0; bound >= ( pad ? 1 : 2 ) && k < K_LAST_KEY; k++ ) {
						if ( ( k >= K_FIRST_JOY && k <= K_LAST_JOY ) == pad && idKeyInput::KeyIsBoundTo( k, bind ) ) {
							idKeyInput::SetBinding( k, "" );
						}
					}
				}
				idKeyInput::SetBinding( key, bind );
				guiMainMenu->SetKeyBindingNames();
			}
			continue;
		}

		if ( !idStr::Icmp( cmd, "play" ) ) {
			if ( args.Argc() - icmd >= 1 ) {
				idStr snd = args.Argv( icmd++ );
				int channel = 1;
				if ( snd.Length() == 1 ) {
					channel = atoi( snd );
					snd = args.Argv( icmd++ );
				}
				menuSoundWorld->PlayShaderDirectly( snd, channel );

			}
			continue;
		}

		if ( !idStr::Icmp( cmd, "music" ) ) {
			if ( args.Argc() - icmd >= 1 ) {
				idStr snd = args.Argv( icmd++ );
				menuSoundWorld->PlayShaderDirectly( snd, 2 );
			}
			continue;
		}

		// triggered from mainmenu or mpmain
		if ( !idStr::Icmp( cmd, "sound" ) ) {
			idStr vcmd;
			if ( args.Argc() - icmd >= 1 ) {
				vcmd = args.Argv( icmd++ );
			}
			if ( !vcmd.Length() || !vcmd.Icmp( "speakers" ) ) {
				/*
				   The "Surround Speakers" row, repurposed. Its original job -
				   switch to 5.1 - is permanently impossible here (libretro
				   audio is stereo), which left the row a toggle whose only
				   function was showing an error. It now drives the binaural
				   renderer: Yes = s_HRTF on. No restart (the mixer reads the
				   cvar per block and live-toggles cleanly), no failure
				   dialog (there is no failure mode). The row's display value
				   (s_numberOfSpeakers) is synced back from s_HRTF at InitHW,
				   so it shows the real state after restarts and config loads.
				*/
				cvarSystem->SetCVarBool( "s_HRTF", cvarSystem->GetCVarInteger( "s_numberOfSpeakers" ) == 6 );
			}
			if ( !vcmd.Icmp( "eax" ) ) {
				// EFX reverb was removed along with OpenAL; nothing to toggle
			}
			if ( !vcmd.Icmp( "drivar" ) ) {
				cmdSystem->BufferCommandText( CMD_EXEC_NOW, "s_restart\n" );
			}
			continue;
		}

		if ( !idStr::Icmp( cmd, "video" ) ) {
			idStr vcmd;
			if ( args.Argc() - icmd >= 1 ) {
				vcmd = args.Argv( icmd++ );
			}

			int oldSpec = com_machineSpec.GetInteger();

			if ( idStr::Icmp( vcmd, "low" ) == 0 ) {
				com_machineSpec.SetInteger( 0 );
			} else if ( idStr::Icmp( vcmd, "medium" ) == 0 ) {
				com_machineSpec.SetInteger( 1 );
			} else  if ( idStr::Icmp( vcmd, "high" ) == 0 ) {
				com_machineSpec.SetInteger( 2 );
			} else  if ( idStr::Icmp( vcmd, "ultra" ) == 0 ) {
				com_machineSpec.SetInteger( 3 );
			} else if ( idStr::Icmp( vcmd, "recommended" ) == 0 ) {
				cmdSystem->BufferCommandText( CMD_EXEC_NOW, "setMachineSpec\n" );
			}

			if ( oldSpec != com_machineSpec.GetInteger() ) {
				guiActive->SetStateInt( "com_machineSpec", com_machineSpec.GetInteger() );
				guiActive->StateChanged( com_frameTime );
				cmdSystem->BufferCommandText( CMD_EXEC_NOW, "execMachineSpec\n" );
			}

			if ( idStr::Icmp( vcmd, "restart" )  == 0) {
				guiActive->HandleNamedEvent( "cvar write render" );
				cmdSystem->BufferCommandText( CMD_EXEC_NOW, "vid_restart\n" );
			}

			continue;
		}

		if ( !idStr::Icmp( cmd, "clearBind" ) ) {
			if ( args.Argc() - icmd >= 1 ) {
				idKeyInput::UnbindBinding( args.Argv( icmd++ ) );
				guiMainMenu->SetKeyBindingNames();
			}
			continue;
		}

		// FIXME: obsolete
		if ( !idStr::Icmp( cmd, "chatdone" ) ) {
			idStr temp = guiActive->State().GetString( "chattext" );
			temp += "\r";
			guiActive->SetStateString( "chattext", "" );
			continue;
		}

		if ( !idStr::Icmp ( cmd, "exec" ) ) {

			//Backup the language so we can restore it after defaults.
			idStr lang = cvarSystem->GetCVarString("sys_lang");

			cmdSystem->BufferCommandText( CMD_EXEC_NOW, args.Argv( icmd++ ) );
			if ( idStr::Icmp( "cvar_restart", args.Argv( icmd - 1 ) ) == 0 ) {
				cmdSystem->BufferCommandText( CMD_EXEC_NOW, "exec default.cfg" );
				cmdSystem->BufferCommandText( CMD_EXEC_NOW, "setMachineSpec\n" );

				//Make sure that any r_brightness changes take effect
				float bright = cvarSystem->GetCVarFloat("r_brightness");
				cvarSystem->SetCVarFloat("r_brightness", 0.0f);
				cvarSystem->SetCVarFloat("r_brightness", bright);

				//Force user info modified after a reset to defaults
				cvarSystem->SetModifiedFlags(CVAR_USERINFO);

				guiActive->SetStateInt( "com_machineSpec", com_machineSpec.GetInteger() );

				//Restore the language
				cvarSystem->SetCVarString("sys_lang", lang);

			}
			continue;
		}

		if ( !idStr::Icmp ( cmd, "loadBinds" ) ) {
			guiMainMenu->SetKeyBindingNames();
			continue;
		}

		if ( !idStr::Icmp( cmd, "systemCvars" ) ) {
			guiActive->HandleNamedEvent( "cvar read render" );
			guiActive->HandleNamedEvent( "cvar read sound" );
			continue;
		}

		if ( !idStr::Icmp( cmd, "SetCDKey" ) ) {
			// we can't do this from inside the HandleMainMenuCommands code, otherwise the message box stuff gets confused
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "promptKey\n" );
			continue;
		}

		if ( !idStr::Icmp( cmd, "CheckUpdate" ) ) {
			idAsyncNetwork::client.SendVersionCheck();
			continue;
		}

		if ( !idStr::Icmp( cmd, "CheckUpdate2" ) ) {
			idAsyncNetwork::client.SendVersionCheck( true );
			continue;
		}

		if ( !idStr::Icmp( cmd, "checkKeys" ) ) {
#if ID_ENFORCE_KEY
			// not a strict check so you silently auth in the background without bugging the user
			if ( !session->CDKeysAreValid( false ) ) {
				cmdSystem->BufferCommandText( CMD_EXEC_NOW, "promptKey force" );
				cmdSystem->ExecuteCommandBuffer();
			}
#endif
			continue;
		}

		// triggered from mainmenu or mpmain
		if ( !idStr::Icmp( cmd, "punkbuster" ) ) {
			idStr vcmd;
			if ( args.Argc() - icmd >= 1 ) {
				vcmd = args.Argv( icmd++ );
			}
			// filtering PB based on enabled/disabled
			idAsyncNetwork::client.serverList.ApplyFilter( );
			SetPbMenuGuiVars();
			continue;
		}
	}
}

/*
==============
idSessionLocal::HandleChatMenuCommands

Executes any commands returned by the gui
==============
*/
void idSessionLocal::HandleChatMenuCommands( const char *menuCommand ) {
	// execute the command from the menu
	int i;
	idCmdArgs args;

	args.TokenizeString( menuCommand, false );

	for ( i = 0; i < args.Argc(); ) {
		const char *cmd = args.Argv( i++ );

		if ( idStr::Icmp( cmd, "chatactive" ) == 0 ) {
			//chat.chatMode = CHAT_GLOBAL;
			continue;
		}
		if ( idStr::Icmp( cmd, "chatabort" ) == 0 ) {
			//chat.chatMode = CHAT_NONE;
			continue;
		}
		if ( idStr::Icmp( cmd, "netready" ) == 0 ) {
			bool b = cvarSystem->GetCVarBool( "ui_ready" );
			cvarSystem->SetCVarBool( "ui_ready", !b );
			continue;
		}
		if ( idStr::Icmp( cmd, "netstart" ) == 0 ) {
			cmdSystem->BufferCommandText( CMD_EXEC_NOW, "netcommand start\n" );
			continue;
		}
	}
}

/*
==============
idSessionLocal::HandleInGameCommands

Executes any commands returned by the gui
==============
*/
void idSessionLocal::HandleInGameCommands( const char *menuCommand ) {
	// execute the command from the menu
	idCmdArgs args;

	args.TokenizeString( menuCommand, false );

	const char *cmd = args.Argv( 0 );
	if ( !idStr::Icmp( cmd, "close" ) ) {
		if ( guiActive ) {
			sysEvent_t  ev;
			ev.evType = SE_NONE;
			guiActive->HandleEvent( &ev, com_frameTime );
			guiActive->Activate( false, com_frameTime );
			guiActive = NULL;
		}
	}
}

/*
==============
idSessionLocal::DispatchCommand
==============
*/
void idSessionLocal::DispatchCommand( idUserInterface *gui, const char *menuCommand, bool doIngame ) {

	if ( !gui ) {
		gui = guiActive;
	}

	if ( gui == guiMainMenu ) {
		HandleMainMenuCommands( menuCommand );
		return;
	} else if ( gui == guiLink ) {
		HandleLinkMenuCommands( menuCommand );
		return;
	} else if ( gui == guiIntro) {
		HandleIntroMenuCommands( menuCommand );
	} else if ( gui == guiMsg ) {
		HandleMsgCommands( menuCommand );
	} else if ( gui == guiTakeNotes ) {
		HandleNoteCommands( menuCommand );
	} else if ( gui == guiRestartMenu ) {
		HandleRestartMenuCommands( menuCommand );
	} else if ( game && guiActive && guiActive->State().GetBool( "gameDraw" ) ) {
		const char *cmd = game->HandleGuiCommands( menuCommand );
		if ( !cmd ) {
			guiActive = NULL;
		} else if ( idStr::Icmp( cmd, "main" ) == 0 ) {
			StartMenu();
		} else if ( strstr( cmd, "sound " ) == cmd ) {
			// pipe the GUI sound commands not handled by the game to the main menu code
			HandleMainMenuCommands( cmd );
		}
	} else if ( guiHandle ) {
		if ( (*guiHandle)( menuCommand ) ) {
			return;
		}
	} else if ( !doIngame ) {
		common->DPrintf( "idSessionLocal::DispatchCommand: no dispatch found for command '%s'\n", menuCommand );
	}

	if ( doIngame ) {
		HandleInGameCommands( menuCommand );
	}
}


/*
==============
idSessionLocal::MenuEvent

Executes any commands returned by the gui
==============
*/
void idSessionLocal::MenuEvent( const sysEvent_t *event ) {
	const char	*menuCommand;

	if ( guiActive == NULL ) {
		return;
	}

	if ( guiActive == guiLink && LinkMenuEvent( event ) ) {
		return;
	}

	menuCommand = guiActive->HandleEvent( event, com_frameTime );

	if ( !menuCommand || !menuCommand[0] ) {
		// If the menu didn't handle the event, and it's a key down event for an F key, run the bind
		if ( event->evType == SE_KEY && event->evValue2 == 1 && event->evValue >= K_F1 && event->evValue <= K_F12 ) {
			idKeyInput::ExecKeyBinding( event->evValue );
		}
		return;
	}

	DispatchCommand( guiActive, menuCommand );
}

/*
=================
idSessionLocal::GuiFrameEvents
=================
*/
void idSessionLocal::GuiFrameEvents() {
	const char	*cmd;
	sysEvent_t  ev;
	idUserInterface	*gui;

	// DG: if joy_gamepadLayout changes, the binding names in the main/controls menu must be updated
	if ( joy_gamepadLayout.IsModified() ) {
		if ( guiMainMenu != NULL ) {
			guiMainMenu->SetKeyBindingNames();
		}
		joy_gamepadLayout.ClearModified();
	}

	// stop generating move and button commands when a local console or menu is active
	// running here so SP, async networking and no game all go through it
	if ( console->Active() || guiActive ) {
		usercmdGen->InhibitUsercmd( INHIBIT_SESSION, true );
	} else {
		usercmdGen->InhibitUsercmd( INHIBIT_SESSION, false );
	}

	if ( imageAhead ) {
		return;
	}
	if ( guiTest ) {
		gui = guiTest;
	} else if ( guiActive ) {
		gui = guiActive;
	} else {
		return;
	}

	memset( &ev, 0, sizeof( ev ) );

	ev.evType = SE_NONE;
	cmd = gui->HandleEvent( &ev, com_frameTime );
	if ( cmd && cmd[0] ) {
		DispatchCommand( guiActive, cmd );
	}
}

/*
=================
idSessionLocal::BoxDialogSanityCheck
=================
*/
bool idSessionLocal::BoxDialogSanityCheck( void ) {
	if ( !common->IsInitialized() ) {
		common->DPrintf( "message box sanity check: !common->IsInitialized()\n" );
		return false;
	}
	if ( !guiMsg ) {
		return false;
	}
	if ( guiMsgRestore ) {
		common->DPrintf( "message box sanity check: recursed\n" );
		return false;
	}
	if ( cvarSystem->GetCVarInteger( "net_serverDedicated" ) ) {
		common->DPrintf( "message box sanity check: not compatible with dedicated server\n" );
		return false;
	}
	return true;
}

/*
=================
idSessionLocal::MessageBox
=================
*/
const char* idSessionLocal::MessageBox( msgBoxType_t type, const char *message, const char *title, bool wait, const char *fire_yes, const char *fire_no, bool network ) {

	common->DPrintf( "MessageBox: %s - %s\n", title ? title : "", message ? message : "" );

	if ( !BoxDialogSanityCheck() ) {
		return NULL;
	}

	guiMsg->SetStateString( "title", title ? title : "" );
	guiMsg->SetStateString( "message", message ? message : "" );
	if ( type == MSG_WAIT ) {
		guiMsg->SetStateString( "visible_msgbox", "0" );
		guiMsg->SetStateString( "visible_waitbox", "1" );
	} else {
		guiMsg->SetStateString( "visible_msgbox", "1" );
		guiMsg->SetStateString( "visible_waitbox", "0" );
	}

	guiMsg->SetStateString( "visible_entry", "0" );
	guiMsg->SetStateString( "visible_cdkey", "0" );
	switch ( type ) {
		case MSG_INFO:
			guiMsg->SetStateString( "mid", "" );
			guiMsg->SetStateString( "visible_mid", "0" );
			guiMsg->SetStateString( "visible_left", "0" );
			guiMsg->SetStateString( "visible_right", "0" );
			break;
		case MSG_OK:
			guiMsg->SetStateString( "mid", common->GetLanguageDict()->GetString( "#str_04339" ) );
			guiMsg->SetStateString( "visible_mid", "1" );
			guiMsg->SetStateString( "visible_left", "0" );
			guiMsg->SetStateString( "visible_right", "0" );
			break;
		case MSG_ABORT:
			guiMsg->SetStateString( "mid", common->GetLanguageDict()->GetString( "#str_04340" ) );
			guiMsg->SetStateString( "visible_mid", "1" );
			guiMsg->SetStateString( "visible_left", "0" );
			guiMsg->SetStateString( "visible_right", "0" );
			break;
		case MSG_OKCANCEL:
			guiMsg->SetStateString( "left", common->GetLanguageDict()->GetString( "#str_04339" ) );
			guiMsg->SetStateString( "right", common->GetLanguageDict()->GetString( "#str_04340" ) );
			guiMsg->SetStateString( "visible_mid", "0" );
			guiMsg->SetStateString( "visible_left", "1" );
			guiMsg->SetStateString( "visible_right", "1" );
			break;
		case MSG_YESNO:
			guiMsg->SetStateString( "left", common->GetLanguageDict()->GetString( "#str_04341" ) );
			guiMsg->SetStateString( "right", common->GetLanguageDict()->GetString( "#str_04342" ) );
			guiMsg->SetStateString( "visible_mid", "0" );
			guiMsg->SetStateString( "visible_left", "1" );
			guiMsg->SetStateString( "visible_right", "1" );
			break;
		case MSG_PROMPT:
			guiMsg->SetStateString( "left", common->GetLanguageDict()->GetString( "#str_04339" ) );
			guiMsg->SetStateString( "right", common->GetLanguageDict()->GetString( "#str_04340" ) );
			guiMsg->SetStateString( "visible_mid", "0" );
			guiMsg->SetStateString( "visible_left", "1" );
			guiMsg->SetStateString( "visible_right", "1" );
			guiMsg->SetStateString( "visible_entry", "1" );
			guiMsg->HandleNamedEvent( "Prompt" );
			break;
		case MSG_CDKEY:
			guiMsg->SetStateString( "left", common->GetLanguageDict()->GetString( "#str_04339" ) );
			guiMsg->SetStateString( "right", common->GetLanguageDict()->GetString( "#str_04340" ) );
			guiMsg->SetStateString( "visible_msgbox", "0" );
			guiMsg->SetStateString( "visible_cdkey", "1" );
			guiMsg->SetStateString( "visible_hasxp", fileSystem->HasD3XP() ? "1" : "0" );
			// the current cdkey / xpkey values may have bad/random data in them
			// it's best to avoid printing them completely, unless the key is good
			if ( cdkey_state == CDKEY_OK ) {
				guiMsg->SetStateString( "str_cdkey", cdkey );
				guiMsg->SetStateString( "visible_cdchk", "0" );
			} else {
				guiMsg->SetStateString( "str_cdkey", "" );
				guiMsg->SetStateString( "visible_cdchk", "1" );
			}
			guiMsg->SetStateString( "str_cdchk", "" );
			if ( xpkey_state == CDKEY_OK ) {
				guiMsg->SetStateString( "str_xpkey", xpkey );
				guiMsg->SetStateString( "visible_xpchk", "0" );
			} else {
				guiMsg->SetStateString( "str_xpkey", "" );
				guiMsg->SetStateString( "visible_xpchk", "1" );
			}
			guiMsg->SetStateString( "str_xpchk", "" );
			guiMsg->HandleNamedEvent( "CDKey" );
			break;
		case MSG_WAIT:
			break;
		default:
			common->Printf( "idSessionLocal::MessageBox: unknown msg box type\n" );
	}
	msgFireBack[ 0 ] = fire_yes ? fire_yes : "";
	msgFireBack[ 1 ] = fire_no ? fire_no : "";
	guiMsgRestore = guiActive;
	guiActive = guiMsg;
	guiMsg->SetCursor( 325, 290 );
	guiActive->Activate( true, com_frameTime );
	msgRunning = true;
	msgRetIndex = -1;

	if ( wait ) {
		/*
		   Blocking wait is impossible in a libretro core: retro_run must
		   return every frame, and input only arrives when it does. The
		   original nested GUIFrame pump rendered (GL swaps still reach
		   the frontend) but could never receive the click that ends it -
		   the process hung with the dialog visibly up, which is exactly
		   what the surround-speakers "unable to locate 3D audio" dialog
		   did. Degrade instead of spinning:

		   - MSG_OK / MSG_WAIT / MSG_ABORT / MSG_INFO: every caller
		     ignores the return value. Leave the dialog up non-blocking -
		     the normal per-frame session flow renders it and OK
		     dismisses it through HandleMsgCommands - and return NULL,
		     which is what the original returned for a stopped box.

		   - Question types (MSG_YESNO, MSG_OKCANCEL, MSG_PROMPT,
		     MSG_CDKEY): callers dereference the return unconditionally
		     and branch on it, so an answer must exist NOW. Take the
		     decline ("" = no/cancel/empty everywhere it is checked),
		     and tear the box down first so a later click cannot fire
		     stale firebacks into a decision already taken.
		*/
		if ( type == MSG_OK || type == MSG_WAIT || type == MSG_ABORT || type == MSG_INFO ) {
			return NULL;
		}
		common->Warning( "MessageBox: modal '%s' cannot block in a libretro core, answering no/cancel", title ? title : "" );
		msgRunning = false;
		guiActive = guiMsgRestore;
		guiMsgRestore = NULL;
		if ( guiActive ) {
			guiActive->Activate( true, com_frameTime );
		}
		msgFireBack[ 0 ] = "";
		return msgFireBack[ 0 ].c_str();
	}
	return NULL;
}

/*
=================
idSessionLocal::DownloadProgressBox
=================
*/
void idSessionLocal::DownloadProgressBox( backgroundDownload_t *bgl, const char *title, int progress_start, int progress_end ) {
	if ( !BoxDialogSanityCheck() ) {
		return;
	}

	guiMsg->SetStateString( "visible_msgbox", "1" );
	guiMsg->SetStateString( "visible_waitbox", "0" );

	guiMsg->SetStateString( "visible_entry", "0" );
	guiMsg->SetStateString( "visible_cdkey", "0" );

	guiMsg->SetStateString( "mid", "Cancel" );
	guiMsg->SetStateString( "visible_mid", "1" );
	guiMsg->SetStateString( "visible_left", "0" );
	guiMsg->SetStateString( "visible_right", "0" );

	guiMsg->SetStateString( "title", title );
	guiMsg->SetStateString( "message", "Connecting.." );

	guiMsgRestore = guiActive;
	guiActive = guiMsg;
	msgRunning = true;

	/*
	   Same nested-GUIFrame pump as the old MessageBox wait branch, same
	   impossibility in a libretro core (see the comment there): the loop
	   would render but never receive the input that ends it, hanging
	   retro_run. This path is only reachable through multiplayer
	   server-pushed pak downloads; degrade by aborting the transfer and
	   returning, which is the loop's own user-cancel outcome.
	*/
	common->Warning( "DownloadProgressBox: cannot block in a libretro core, aborting download" );
	bgl->url.status = DL_ABORTING;
	msgRunning = false;
	guiActive = guiMsgRestore;
	guiMsgRestore = NULL;
}

/*
=================
idSessionLocal::StopBox
=================
*/
void idSessionLocal::StopBox() {
	if ( guiActive == guiMsg ) {
		HandleMsgCommands( "stop" );
	}
}

/*
=================
idSessionLocal::HandleMsgCommands
=================
*/
void idSessionLocal::HandleMsgCommands( const char *menuCommand ) {
	assert( guiActive == guiMsg );
	// "stop" works even on first frame
	if ( idStr::Icmp( menuCommand, "stop" ) == 0 ) {
		// force hiding the current dialog
		guiActive = guiMsgRestore;
		guiMsgRestore = NULL;
		msgRunning = false;
		msgRetIndex = -1;
	}
	if ( msgIgnoreButtons ) {
		common->DPrintf( "MessageBox HandleMsgCommands 1st frame ignore\n" );
		return;
	}
	if ( idStr::Icmp( menuCommand, "mid" ) == 0 || idStr::Icmp( menuCommand, "left" ) == 0 ) {
		guiActive = guiMsgRestore;
		guiMsgRestore = NULL;
		msgRunning = false;
		msgRetIndex = 0;
		DispatchCommand( guiActive, msgFireBack[ 0 ].c_str() );
	} else if ( idStr::Icmp( menuCommand, "right" ) == 0 ) {
		guiActive = guiMsgRestore;
		guiMsgRestore = NULL;
		msgRunning = false;
		msgRetIndex = 1;
		DispatchCommand( guiActive, msgFireBack[ 1 ].c_str() );
	}
}

/*
=================
idSessionLocal::HandleNoteCommands
=================
*/
#define NOTEDATFILE "C:/notenumber.dat"

void idSessionLocal::HandleNoteCommands( const char *menuCommand ) {
	guiActive = NULL;

	if ( idStr::Icmp( menuCommand,  "note" ) == 0 && mapSpawned ) {

		idFile *file = NULL;
		// libretro: no blocking sleeps. Dev-only viewnotes path; a single
		// open attempt is sufficient (the retry+sleep never helped in
		// practice and would stall the frontend).
		file = fileSystem->OpenExplicitFileRead( NOTEDATFILE );
		int noteNumber = 1000;
		if ( file ) {
			file->Read( &noteNumber, 4 );
			fileSystem->CloseFile( file );
		}

		int i;
		idStr str, noteNum, shotName, workName, fileName = "viewnotes/";
		idStrList fileList;

		const char *severity = NULL;
		const char *p = guiTakeNotes->State().GetString( "notefile" );
		if ( p == NULL || *p == '\0' ) {
			p = cvarSystem->GetCVarString( "ui_name" );
		}

		bool extended = guiTakeNotes->State().GetBool( "extended" );
		if ( extended ) {
			if ( guiTakeNotes->State().GetInt( "severity" ) == 1 ) {
				severity = "WishList_Viewnotes/";
			} else {
				severity = "MustFix_Viewnotes/";
			}
			fileName += severity;

			const idDecl *mapDecl = declManager->FindType(DECL_ENTITYDEF, mapSpawnData.serverInfo.GetString( "si_map" ), false );
			const idDeclEntityDef *mapInfo = static_cast<const idDeclEntityDef *>(mapDecl);

			if ( mapInfo ) {
				fileName += mapInfo->dict.GetString( "devname" );
			} else {
				fileName += mapSpawnData.serverInfo.GetString( "si_map" );
				fileName.StripFileExtension();
			}

			int count = guiTakeNotes->State().GetInt( "person_numsel" );
			if ( count == 0 ) {
				fileList.Append( fileName + "/Nobody" );
			} else {
				for ( i = 0; i < count; i++ ) {
					int person = guiTakeNotes->State().GetInt( va( "person_sel_%i", i ) );
					workName = fileName + "/";
					workName += guiTakeNotes->State().GetString( va( "person_item_%i", person ), "Nobody" );
					fileList.Append( workName );
				}
			}
		} else {
			fileName += "maps/";
			fileName += mapSpawnData.serverInfo.GetString( "si_map" );
			fileName.StripFileExtension();
			fileList.Append( fileName );
		}

		bool bCon = cvarSystem->GetCVarBool( "con_noPrint" );
		cvarSystem->SetCVarBool( "con_noPrint", true );
		for ( i = 0; i < fileList.Num(); i++ ) {
			workName = fileList[i];
			workName += "/";
			workName += p;
			int workNote = noteNumber;
			R_ScreenshotFilename( workNote, workName, shotName );

			noteNum = shotName;
			noteNum.StripPath();
			noteNum.StripFileExtension();

			if ( severity && *severity ) {
				workName = severity;
				workName += "viewNotes";
			}

			sprintf( str, "recordViewNotes \"%s\" \"%s\" \"%s\"\n", workName.c_str(), noteNum.c_str(), guiTakeNotes->State().GetString( "note" ) );

			cmdSystem->BufferCommandText( CMD_EXEC_NOW, str );
			cmdSystem->ExecuteCommandBuffer();

			UpdateScreen();
			renderSystem->TakeScreenshot( renderSystem->GetScreenWidth(), renderSystem->GetScreenHeight(), shotName, 1, NULL );
		}
		noteNumber++;

		file = fileSystem->OpenExplicitFileWrite( "p:/viewnotes/notenumber.dat" );
		if ( file ) {
			file->Write( &noteNumber, 4 );
			fileSystem->CloseFile( file );
		}

		cmdSystem->BufferCommandText( CMD_EXEC_NOW, "closeViewNotes\n" );
		cvarSystem->SetCVarBool( "con_noPrint", bCon );
	}
}

/*
===============
idSessionLocal::SetCDKeyGuiVars
===============
*/
void idSessionLocal::SetCDKeyGuiVars( void ) {
	if ( !guiMainMenu ) {
		return;
	}
	guiMainMenu->SetStateString( "str_d3key_state", common->GetLanguageDict()->GetString( va( "#str_071%d", 86 + cdkey_state ) ) );
	guiMainMenu->SetStateString( "str_xpkey_state", common->GetLanguageDict()->GetString( va( "#str_071%d", 86 + xpkey_state ) ) );
}

/*
===============================================================================

	The link cable

	Two consoles joined by a cable (sys/libretro/link_port) agree on a game on
	the link page, and the one at end 0 starts it for both.  A deathmatch is
	the engine's own network game with the cable for its wire: that console is
	the server and plays on it, the other one connects.

===============================================================================
*/

enum {
	LINK_ROW_MODE = 0,
	LINK_ROW_MAP,
	LINK_ROW_RULE,				// frag limit, or how hard the campaign is
	LINK_ROW_TIME,
	LINK_ROW_START,
	LINK_ROW_BACK,
	LINK_ROWS
};

// the lines the page has in a co-operative game
enum {
	LINK_ROW_RESUME = 0,
	LINK_ROW_JOIN,
	LINK_ROW_LEAVE,
	LINK_GAME_ROWS
};

#define LINK_NO_MAP "-"		// there is none to play

static const int linkFragLimits[] = { 0, 5, 10, 15, 20, 25, 30, 50 };
static const int linkTimeLimits[] = { 0, 5, 10, 15, 20, 30, 60 };

/*
=================
LinkStep

The value after or before the one given, round the ends
=================
*/
static int LinkStep( const int *values, int num, int value, int dir ) {
	int i;
	for ( i = 0; i < num - 1 && values[ i ] < value; i++ ) {
	}
	return values[ ( i + dir + num ) % num ];
}

/*
=================
LinkMaps

The maps of a mode, in the order the paks declare them.  The paks can declare
some that they do not hold, as a demo's do, and hold some they do not declare:
those are for a campaign when there is nothing else.
Returns where the map named stands, or -1.
=================
*/
static int LinkMaps( unsigned mode, const char *map, idStrList &maps ) {
	const char *key = mode == B3MENU_COOPERATIVE ? "singleplayer" : com_quake4 ? "DM" : "Deathmatch";

	maps.Clear();
	for ( int i = 0; i < fileSystem->GetNumMaps(); i++ ) {
		const idDict *dict = fileSystem->GetMapDecl( i );
		if ( dict && dict->GetBool( key ) ) {
			const idStr path = dict->GetString( "path" );
			if ( fileSystem->ReadFile( va( "maps/%s.map", path.c_str() ), NULL ) > 0 ) {
				maps.Append( path );
			}
		}
	}
	if ( !maps.Num() && mode == B3MENU_COOPERATIVE ) {
		idFileList *files = fileSystem->ListFiles( "maps/game", ".map", true );
		for ( int i = 0; i < files->GetNumFiles(); i++ ) {
			idStr path = idStr( "game/" ) + files->GetFile( i );
			maps.Append( path.StripFileExtension() );
		}
		fileSystem->FreeFileList( files );
	}
	for ( int i = 0; i < maps.Num(); i++ ) {
		if ( !maps[ i ].Icmp( map ) ) {
			return i;
		}
	}
	return -1;
}

static void LinkSetMap( b3menu_rules &rules, const idStrList &maps, int num ) {
	rules.resume = 0;
	idStr::Copynz( rules.map, maps.Num() ? maps[ num ].c_str() : LINK_NO_MAP, sizeof( rules.map ) );
}

/*
===============================================================================

	The kept game

	Each console of a co-operative game writes down where it goes whenever that
	is another level, and what the players take along: all of them the same.
	Any one of them can go on from it later, with who is there then.

	It is a few numbers, LINK_KEPT_MAGIC, the size and how many dictionaries
	follow: what it is of, what the levels' scripts keep, and a player each.

===============================================================================
*/
#define LINK_KEPT_FILE		"savegames/linkplay.kept"
#define LINK_KEPT_MAGIC		0x314b4c42
#define LINK_KEPT_START		12
#define LINK_KEPT_MOST		( 48 * 1024 )	// what a console takes unread

/*
=================
LinkKeptDicts

How many there are, or 0 if it is no such thing: it may come from another
console, and is read without a look afterwards
=================
*/
static int LinkKeptDicts( const idList<byte> &kept ) {
	idBitMsg msg;
	int at = LINK_KEPT_START;

	if ( kept.Num() < LINK_KEPT_START || kept.Num() > LINK_KEPT_MOST ) {
		return 0;
	}
	msg.Init( kept.Ptr(), kept.Num() );
	msg.SetSize( kept.Num() );
	msg.BeginReading();
	const int magic = msg.ReadInt();
	const int size = msg.ReadInt();
	const int dicts = msg.ReadInt();
	if ( magic != LINK_KEPT_MAGIC || size != kept.Num() || dicts < 3 || dicts > 2 + B3LINK_ENDS ) {
		return 0;
	}
	for ( int i = 0; i < dicts; i++ ) {
		if ( at + 4 > size ) {
			return 0;
		}
		const int pairs = kept[ at ] | ( kept[ at + 1 ] << 8 ) | ( kept[ at + 2 ] << 16 );
		if ( kept[ at + 3 ] || pairs > size ) {
			return 0;
		}
		at += 4;
		for ( int j = 0; j < 2 * pairs; j++ ) {
			const int from = at;
			while ( at < size && kept[ at ] ) {
				at++;
			}
			if ( at == size || at - from >= MAX_STRING_CHARS || ( at == from && !( j & 1 ) ) ) {
				return 0;
			}
			at++;
		}
	}
	return at == size ? dicts : 0;
}

/*
=================
idSessionLocal::LinkKeptLook

What it is of.  False for one that is of no use here
=================
*/
bool idSessionLocal::LinkKeptLook( const idList<byte> &kept, idDict &head ) {
	head.Clear();
	if ( !LinkKeptDicts( kept ) ) {
		return false;
	}
	idFile_Memory file( "kept", (const char *)kept.Ptr(), kept.Num() );
	file.Seek( LINK_KEPT_START, FS_SEEK_SET );
	head.ReadFromFileHandle( &file );
	return head.GetString( "map" )[ 0 ] && !idStr::Cmp( head.GetString( "data" ), va( "%x", linkDataChecksum ) )
		&& fileSystem->ReadFile( va( "maps/%s.map", head.GetString( "map" ) ), NULL ) > 0;
}

/*
=================
idSessionLocal::LinkKeptRead

The one of this console
=================
*/
void idSessionLocal::LinkKeptRead( void ) {
	void *buffer = NULL;
	idDict head;

	linkKept.Clear();
	linkKeptMap.Clear();
	linkKeptSkill = 1;
	const int size = fileSystem->ReadFile( LINK_KEPT_FILE, &buffer );
	if ( size > 0 && size <= LINK_KEPT_MOST && buffer ) {
		linkKept.SetNum( size );
		memcpy( linkKept.Ptr(), buffer, size );
	}
	if ( buffer ) {
		fileSystem->FreeFile( buffer );
	}
	if ( LinkKeptLook( linkKept, head ) ) {
		linkKeptMap = head.GetString( "map" );
		linkKeptSkill = head.GetInt( "skill" ) & 3;
	} else {
		linkKept.Clear();
	}
}

/*
=================
idSessionLocal::LinkSetKept
=================
*/
void idSessionLocal::LinkSetKept( b3menu_rules &rules ) {
	idStr::Copynz( rules.map, linkKeptMap, sizeof( rules.map ) );
	rules.skill = (unsigned)linkKeptSkill;
	rules.resume = b3link_index() + 1;
}

/*
=================
idSessionLocal::CoopKeep

The players go to another level
=================
*/
void idSessionLocal::CoopKeep( const char *map, const char *filter ) {
	idFile_Memory file( "kept" );
	idDict head;
	int players = 0;

	head.Set( "map", map );
	head.Set( "filter", filter );
	head.Set( "skill", cvarSystem->GetCVarString( "g_skill" ) );
	head.Set( "data", va( "%x", linkDataChecksum ) );
	for ( int i = 0; i < coopPlayers; i++ ) {
		if ( !coopLeft[ i ] ) {
			head.Set( va( "name%d", players++ ), coopUserInfo[ i ].GetString( "ui_name" ) );
		}
	}
	file.WriteInt( LINK_KEPT_MAGIC );
	file.WriteInt( 0 );
	file.WriteInt( 2 + players );
	head.WriteToFileHandle( &file );
	game->GetPersistentLevelInfo().WriteToFileHandle( &file );
	for ( int i = 0; i < coopPlayers; i++ ) {
		if ( !coopLeft[ i ] ) {
			mapSpawnData.persistentPlayerInfo[ i ].WriteToFileHandle( &file );
		}
	}
	const int size = file.Length();
	if ( size > LINK_KEPT_MOST ) {
		return;
	}
	linkKept.SetNum( size );
	memcpy( linkKept.Ptr(), file.GetDataPtr(), size );
	for ( int i = 0; i < 4; i++ ) {
		linkKept[ 4 + i ] = (byte)( size >> ( 8 * i ) );
	}
	linkKeptMap = map;
	linkKeptSkill = head.GetInt( "skill" ) & 3;

	void *buffer = Mem_Alloc( size );
	memcpy( buffer, linkKept.Ptr(), size );
	if ( !fileSystem->WriteFileInBackground( LINK_KEPT_FILE, buffer, size ) ) {
		Mem_Free( buffer );
	}
}

/*
=================
idSessionLocal::LinkMenuOpen
=================
*/
void idSessionLocal::LinkMenuOpen( void ) {
	if ( guiLink == NULL ) {
		guiLink = uiManager->FindGui( LINK_GUI_NAME, true, false, true );
		if ( guiLink == NULL ) {
			return;
		}
	}
	linkSelected = linkGame != LINK_NONE ? (int)LINK_ROW_RESUME : (int)LINK_ROW_START;
	linkOpenedTime = com_frameTime;
	LinkMenuGuiVars();
	SetGUI( guiLink, NULL );
	// the pointer out of the way of the lines, which it would choose from
	guiLink->SetCursor( 580, 440 );
}

/*
=================
idSessionLocal::LinkNotReady

What keeps the console at another end out of a game, or NULL
=================
*/
const char *idSessionLocal::LinkNotReady( unsigned end ) {
	const b3menu_console *peer = b3menu_peer( end );

	if ( !peer->here ) {
		return va( "Console %u has not answered yet.", end + 1 );
	}
	if ( peer->data_checksum != linkDataChecksum ) {
		return va( "Console %u does not hold the same game data.", end + 1 );
	}
	if ( peer->tick_rate != (unsigned)USERCMD_HZ ) {
		return va( "Unlocked Framerate is not set the same on console %u.", end + 1 );
	}
	if ( peer->playing ) {
		return "A game is being played. It has to end first.";
	}
	if ( !peer->on_page ) {
		return va( "Player %u has to open Link Play in the main menu.", end + 1 );
	}
	return NULL;
}

/*
=================
idSessionLocal::LinkReady

A bit for each end that would be in a game started now, this one among them
=================
*/
unsigned idSessionLocal::LinkReady( int &others ) {
	unsigned ready = 1u << b3link_index();

	others = 0;
	for ( unsigned i = 0; i < B3LINK_ENDS; i++ ) {
		if ( i != b3link_index() && ( b3link_ends() & ( 1u << i ) ) && !LinkNotReady( i ) ) {
			ready |= 1u << i;
			others++;
		}
	}
	return ready;
}

/*
=================
idSessionLocal::LinkCannotStart

Why not, for the page to say, or NULL
=================
*/
const char *idSessionLocal::LinkCannotStart( void ) {
	int others;

	if ( !idStr::Cmp( b3menu_get_rules()->map, LINK_NO_MAP ) ) {
		return "There is no map for this in the game data.";
	}
	if ( b3link_get_state() != B3LINK_CONNECTED ) {
		return "Another console has to be on the cable first.";
	}
	if ( b3link_index() && b3menu_peer( 0 )->playing && b3menu_peer( 0 )->open ) {
		// this one asks to be let in
		if ( b3menu_peer( 0 )->data_checksum != linkDataChecksum ) {
			return "The game that is being played is of other game data.";
		}
		if ( b3menu_peer( 0 )->tick_rate != (unsigned)USERCMD_HZ ) {
			return "Unlocked Framerate is not set the same in the game that is being played.";
		}
		return NULL;
	}
	// the console at end 0 starts every game, so it is in it
	const unsigned ready = LinkReady( others );
	for ( unsigned i = 0; i < B3LINK_ENDS; i++ ) {
		if ( ( !others || !i ) && i != b3link_index() && ( b3link_ends() & ( 1u << i ) ) ) {
			const char *why = LinkNotReady( i );
			if ( why ) {
				return why;
			}
		}
	}
	if ( b3menu_get_rules()->resume && !( ready & ( 1u << ( b3menu_get_rules()->resume - 1 ) ) ) ) {
		return va( "Player %u has the game to go on with, and is not ready.", b3menu_get_rules()->resume );
	}
	return NULL;
}

/*
=================
idSessionLocal::LinkMenuGuiVars
=================
*/
void idSessionLocal::LinkMenuGuiVars( void ) {
	const b3menu_rules *rules = b3menu_get_rules();
	const bool coop = rules->mode == B3MENU_COOPERATIVE;
	const bool join = b3link_index() && b3menu_peer( 0 )->playing && b3menu_peer( 0 )->open;
	const char *status, *detail;
	idStr value;

	if ( linkGame == LINK_AHEAD || ( linkGame != LINK_NONE && coopLate ) ) {
		guiLink->SetStateInt( "link_state", (int)b3link_get_state() );
		guiLink->SetStateString( "link_status", "JOINING THE GAME" );
		guiLink->SetStateString( "link_detail", linkGame == LINK_AHEAD ? "You come in as soon as the others can stop for it." :
			!coopStateSize ? "The others stop for a moment." :
			va( "The game comes over: %d%%", (int)( 100.0f * coopStateDone / coopStateSize ) ) );
		// it can be given up until the others have stopped
		guiLink->SetStateInt( "link_sel", linkGame == LINK_AHEAD ? (int)LINK_ROW_BACK : -1 );
		for ( int i = 0; i < LINK_ROWS; i++ ) {
			guiLink->SetStateInt( va( "link_row%d", i ), linkGame == LINK_AHEAD && i == LINK_ROW_BACK );
		}
		guiLink->SetStateString( va( "link_name%d", (int)LINK_ROW_BACK ), "BACK" );
		guiLink->SetStateString( va( "link_value%d", (int)LINK_ROW_BACK ), "" );
		guiLink->SetStateString( "link_hint", linkGame == LINK_AHEAD ? "BOTTOM BUTTON OR RIGHT BUTTON: BACK" : "" );
		guiLink->StateChanged( com_frameTime );
		return;
	}
	if ( linkGame != LINK_NONE ) {
		// in a game: the page is what stops it
		guiLink->SetStateInt( "link_state", (int)b3link_get_state() );
		guiLink->SetStateString( "link_status", "THE GAME WAITS FOR YOU" );
		guiLink->SetStateString( "link_detail", CoopLeft() > 2 ? "The other players wait as well while this page is open." : "The other player waits as well while this page is open." );
		guiLink->SetStateInt( "link_sel", linkSelected );
		for ( int i = 0; i < LINK_ROWS; i++ ) {
			guiLink->SetStateInt( va( "link_row%d", i ), i < LINK_GAME_ROWS && !( coopVersus && i == LINK_ROW_JOIN ) );
			guiLink->SetStateString( va( "link_value%d", i ), "" );
		}
		guiLink->SetStateString( "link_name0", "RESUME" );
		guiLink->SetStateString( "link_name1", CoopLeft() > 2 ? "GO TO ANOTHER PLAYER" : "GO TO THE OTHER PLAYER" );
		guiLink->SetStateString( "link_name2", "LEAVE THE GAME" );
		guiLink->SetStateString( "link_hint", "UP, DOWN: CHOOSE A LINE\nBOTTOM BUTTON: PRESS IT     RIGHT BUTTON: BACK TO THE GAME" );
		guiLink->StateChanged( com_frameTime );
		return;
	}

	switch ( b3link_get_state() ) {
	case B3LINK_NONE:
		status = "NO LINK CABLE";
		detail = "Start a link session or netplay in the frontend, with one to three more consoles running this game.";
		break;
	case B3LINK_WAITING:
		status = "WAITING FOR ANOTHER CONSOLE";
		detail = "The cable is in, and nothing is at its other end yet.";
		break;
	default:
		detail = LinkCannotStart();
		status = va( "CONNECTED - YOU ARE PLAYER %u", b3link_index() + 1 );
		if ( detail == NULL && join ) {
			detail = "A game is being played. You can come into it.";
		} else if ( detail == NULL ) {
			int others, there = 0;
			LinkReady( others );
			for ( unsigned i = 0; i < B3LINK_ENDS; i++ ) {
				there += ( b3link_ends() >> i ) & 1;
			}
			if ( others + 1 < there ) {
				detail = va( "%d of %d players are ready. The game starts without the others.", others + 1, there );
			} else if ( there > 2 ) {
				detail = va( "All %d players are here. Any one can choose the game and start it.", there );
			} else {
				detail = "Both players are here. Either one can choose the game and start it.";
			}
		}
		break;
	}
	if ( linkMessage.Length() ) {
		detail = linkMessage.c_str();
	}
	guiLink->SetStateInt( "link_state", (int)b3link_get_state() );
	guiLink->SetStateString( "link_status", status );
	guiLink->SetStateString( "link_detail", detail );
	guiLink->SetStateInt( "link_sel", linkSelected );

	for ( int i = 0; i < LINK_ROWS; i++ ) {
		guiLink->SetStateInt( va( "link_row%d", i ), !( coop && i == LINK_ROW_TIME ) );
	}

	guiLink->SetStateString( "link_name0", "GAME" );
	guiLink->SetStateString( "link_value0", coop ? "CO-OPERATIVE" : "DEATHMATCH" );

	guiLink->SetStateString( "link_name1", rules->resume ? "CONTINUE AT" : "MAP" );
	value = rules->map;
	value.StripPath();
	for ( int i = 0; i < fileSystem->GetNumMaps(); i++ ) {
		const idDict *dict = fileSystem->GetMapDecl( i );
		if ( dict && !idStr::Icmp( dict->GetString( "path" ), rules->map ) ) {
			const char *name = dict->GetString( "name" );
			if ( name[ 0 ] ) {
				value = common->GetLanguageDict()->GetString( name );
			}
			break;
		}
	}
	guiLink->SetStateString( "link_value1", value );

	if ( coop ) {
		// the names the new game menu has for them
		static const char *doom3Skills[] = { "#str_04089", "#str_04091", "#str_04093", "#str_04095" };
		static const char *quake4Skills[] = { "#str_200014", "#str_200015", "#str_200016", "#str_200017" };
		const char * const *skills = com_quake4 ? quake4Skills : doom3Skills;
		guiLink->SetStateString( "link_name2", "DIFFICULTY" );
		guiLink->SetStateString( "link_value2", common->GetLanguageDict()->GetString( skills[ rules->skill & 3 ] ) );
	} else {
		guiLink->SetStateString( "link_name2", "FRAG LIMIT" );
		guiLink->SetStateString( "link_value2", rules->frag_limit ? va( "%u", rules->frag_limit ) : "NONE" );
	}
	guiLink->SetStateString( "link_name3", "TIME LIMIT" );
	guiLink->SetStateString( "link_value3", rules->time_limit ? va( "%u MIN", rules->time_limit ) : "NONE" );
	guiLink->SetStateString( "link_name4", join ? "JOIN THE GAME" : "START" );
	guiLink->SetStateString( "link_value4", "" );
	guiLink->SetStateString( "link_name5", "BACK" );
	guiLink->SetStateString( "link_value5", "" );
	guiLink->SetStateString( "link_hint", "UP, DOWN: CHOOSE A LINE     LEFT, RIGHT: CHANGE IT\nBOTTOM BUTTON: PRESS IT     RIGHT BUTTON: BACK" );
	guiLink->StateChanged( com_frameTime );
}

/*
=================
idSessionLocal::LinkMenuChange
=================
*/
void idSessionLocal::LinkMenuChange( int row, int dir ) {
	b3menu_rules rules = *b3menu_get_rules();
	const bool coop = rules.mode == B3MENU_COOPERATIVE;
	idStrList maps;
	int num;

	if ( linkGame != LINK_NONE ) {
		return;
	}

	switch ( row ) {
	case LINK_ROW_MODE:
		rules.mode = coop ? B3MENU_DEATHMATCH : B3MENU_COOPERATIVE;
		LinkMaps( rules.mode, "", maps );
		if ( !maps.Num() ) {
			linkMessage = coop ? "This game data has no map for a deathmatch." : "This game data has no map for a co-operative game.";
			menuSoundWorld->PlayShaderDirectly( "guisounds_menuclickdown" );
			return;
		}
		if ( !coop && linkKept.Num() ) {
			LinkSetKept( rules );
		} else {
			LinkSetMap( rules, maps, 0 );
		}
		break;
	case LINK_ROW_MAP:
		num = LinkMaps( rules.mode, rules.map, maps );
		if ( maps.Num() ) {
			// this console's kept game comes behind the last map
			const int all = maps.Num() + ( coop && linkKept.Num() ? 1 : 0 );
			if ( rules.resume ) {
				num = all == maps.Num() && dir > 0 ? -1 : maps.Num();
			} else if ( num < 0 ) {
				num = -dir;
			}
			num = ( num + dir + all ) % all;
			if ( num == maps.Num() ) {
				LinkSetKept( rules );
			} else {
				LinkSetMap( rules, maps, num );
			}
		}
		break;
	case LINK_ROW_RULE:
		if ( coop ) {
			rules.skill = ( rules.skill + dir + 4 ) & 3;
		} else {
			rules.frag_limit = LinkStep( linkFragLimits, sizeof( linkFragLimits ) / sizeof( linkFragLimits[ 0 ] ), rules.frag_limit, dir );
		}
		break;
	case LINK_ROW_TIME:
		rules.time_limit = LinkStep( linkTimeLimits, sizeof( linkTimeLimits ) / sizeof( linkTimeLimits[ 0 ] ), rules.time_limit, dir );
		break;
	default:
		return;
	}
	menuSoundWorld->PlayShaderDirectly( "guisounds_click3" );
	b3menu_set_rules( &rules );
}

/*
=================
idSessionLocal::LinkMenuPress
=================
*/
void idSessionLocal::LinkMenuPress( int row ) {
	if ( linkGame == LINK_AHEAD ) {
		if ( com_frameTime - linkOpenedTime >= 100 ) {
			linkMessage = "You did not join the game.";	// LinkFrame does it
		}
		return;
	}
	if ( linkGame != LINK_NONE && coopLate ) {
		return;
	}
	if ( linkGame != LINK_NONE ) {
		if ( row == LINK_ROW_LEAVE ) {
			linkMessage = "You left the game.";		// LinkFrame does it
			return;
		}
		if ( row == LINK_ROW_JOIN ) {
			coopImpulse = IMPULSE_61;
		}
		SetGUI( NULL, NULL );
		return;
	}
	linkMessage.Clear();
	if ( row == LINK_ROW_START ) {
		const char *why = LinkCannotStart();
		if ( why ) {
			menuSoundWorld->PlayShaderDirectly( "guisounds_menuclickdown" );
			linkMessage = why;
			return;
		}
		menuSoundWorld->PlayShaderDirectly( "guisounds_menuclickup" );
		if ( b3link_index() == 0 ) {
			LinkStart();
		} else {
			b3menu_ask_start( NULL );
		}
	} else if ( row == LINK_ROW_BACK ) {
		menuSoundWorld->PlayShaderDirectly( "guisounds_menuclickdown" );
		StartMenu();
	} else {
		LinkMenuChange( row, 1 );
	}
}

/*
=================
idSessionLocal::LinkMenuEvent

The pad and the arrow keys go through the lines of the page; the mouse, and
the stick that stands in for it, are the GUI's
=================
*/
bool idSessionLocal::LinkMenuEvent( const sysEvent_t *event ) {
	static const int same[][ 2 ] = {
		{ K_JOY_DPAD_UP, K_UPARROW }, { K_JOY_DPAD_DOWN, K_DOWNARROW },
		{ K_JOY_DPAD_LEFT, K_LEFTARROW }, { K_JOY_DPAD_RIGHT, K_RIGHTARROW }
	};
	int dir = 0;

	if ( event->evType != SE_KEY || !event->evValue2 ) {
		return false;
	}
	// a frontend with a keyboard for its pad gives one press as both
	for ( int i = 0; i < 4; i++ ) {
		if ( event->evValue == same[ i ][ 0 ] || event->evValue == same[ i ][ 1 ] ) {
			const bool again = linkMoved == i + 1 && linkMovedKey != event->evValue && com_frameTime - linkMovedTime < 50;
			linkMoved = again ? 0 : i + 1;
			linkMovedKey = event->evValue;
			linkMovedTime = com_frameTime;
			if ( again ) {
				return true;
			}
		}
	}
	switch ( event->evValue ) {
	case K_UPARROW:
	case K_JOY_DPAD_UP:
		dir = -1;
		break;
	case K_DOWNARROW:
	case K_JOY_DPAD_DOWN:
		dir = 1;
		break;
	case K_LEFTARROW:
	case K_JOY_DPAD_LEFT:
		linkMessage.Clear();
		LinkMenuChange( linkSelected, -1 );
		return true;
	case K_RIGHTARROW:
	case K_JOY_DPAD_RIGHT:
		linkMessage.Clear();
		LinkMenuChange( linkSelected, 1 );
		return true;
	case K_ENTER:
		if ( com_frameTime - linkOpenedTime < 100 ) {
			return true;		// the same press as the Start that opened the page
		}
		// fall through
	case K_JOY_BTN_SOUTH:
		LinkMenuPress( linkSelected );
		return true;
	default:
		return false;
	}
	if ( linkGame != LINK_NONE ) {
		linkSelected = ( linkSelected + dir + LINK_GAME_ROWS ) % LINK_GAME_ROWS;
		if ( coopVersus && linkSelected == LINK_ROW_JOIN ) {
			linkSelected = ( linkSelected + dir + LINK_GAME_ROWS ) % LINK_GAME_ROWS;
		}
		menuSoundWorld->PlayShaderDirectly( "guisounds_click3" );
		return true;
	}
	linkMessage.Clear();
	linkSelected = ( linkSelected + dir + LINK_ROWS ) % LINK_ROWS;
	if ( linkSelected == LINK_ROW_TIME && b3menu_get_rules()->mode == B3MENU_COOPERATIVE ) {
		linkSelected += dir;
	}
	menuSoundWorld->PlayShaderDirectly( "guisounds_click3" );
	return true;
}

/*
=================
idSessionLocal::HandleLinkMenuCommands
=================
*/
void idSessionLocal::HandleLinkMenuCommands( const char *menuCommand ) {
	idCmdArgs args;

	args.TokenizeString( menuCommand, false );
	if ( !idStr::Icmp( args.Argv( 0 ), "linkPoint" ) ) {
		linkSelected = atoi( args.Argv( 1 ) );
	} else if ( !idStr::Icmp( args.Argv( 0 ), "linkPress" ) ) {
		linkSelected = atoi( args.Argv( 1 ) );
		LinkMenuPress( linkSelected );
	} else if ( !idStr::Icmp( args.Argv( 0 ), "linkBack" ) ) {
		LinkMenuPress( linkGame != LINK_NONE ? (int)LINK_ROW_RESUME : (int)LINK_ROW_BACK );
	}
}

/*
=================
idSessionLocal::LinkSetCVar

For the length of a link game: LinkRestoreCVars puts back what was there
=================
*/
void idSessionLocal::LinkSetCVar( const char *name, const char *value ) {
	if ( linkSavedCVars.FindKey( name ) == NULL ) {
		linkSavedCVars.Set( name, cvarSystem->GetCVarString( name ) );
	}
	cvarSystem->SetCVarString( name, value );
}

/*
=================
idSessionLocal::LinkRestoreCVars
=================
*/
void idSessionLocal::LinkRestoreCVars( void ) {
	for ( int i = 0; i < linkSavedCVars.GetNumKeyVals(); i++ ) {
		const idKeyValue *kv = linkSavedCVars.GetKeyVal( i );
		cvarSystem->SetCVarString( kv->GetKey(), kv->GetValue() );
	}
	linkSavedCVars.Clear();
}

/*
=================
idSessionLocal::LinkStart

Console 0: starts what the page says, on every console that is ready
=================
*/
void idSessionLocal::LinkStart( void ) {
	int others;
	const unsigned players = LinkReady( others );

	b3menu_go( b3menu_game() + 1, players );
	LinkBegin();
}

/*
=================
idSessionLocal::LinkBegin
=================
*/
void idSessionLocal::LinkBegin( void ) {
	linkMessage.Clear();
	coopPlayers = coopSelf = 0;
	for ( unsigned i = 0; i < B3LINK_ENDS; i++ ) {
		if ( b3menu_players() & ( 1u << i ) ) {
			if ( i == b3link_index() ) {
				coopSelf = coopPlayers;
			}
			coopEnds[ coopPlayers ] = i;
			coopCables[ coopPlayers ] = b3link_generation( i );
			coopLeaves[ coopPlayers ] = COOP_STAYS;
			coopLeft[ coopPlayers ] = false;
			coopPlayers++;
		}
	}

	// consoles that never were given a name are told apart by one
	if ( !idStr::Icmp( cvarSystem->GetCVarString( "ui_name" ), "Player" ) ) {
		LinkSetCVar( "ui_name", va( "Player %d", coopSelf + 1 ) );
	}

	CoopBegin( *b3menu_get_rules() );
}

/*
=================
idSessionLocal::LinkAhead

This console wants into the game that is on.  Most of what there is to wait for
is the level, so it loads that while the others play on, and asks again then
=================
*/
void idSessionLocal::LinkAhead( void ) {
	const b3menu_game_on *on = b3menu_joined();

	linkMessage.Clear();
	Stop();
	linkGame = LINK_AHEAD;
	linkAheadAsked = false;
	coopVersus = on->rules.mode != B3MENU_COOPERATIVE;
	coopSelf = 0;
	game->SetCoop( coopVersus ? 0 : -1, coopVersus );
	mapSpawnData.userInfo[ 0 ] = *cvarSystem->MoveCVarsToDict( CVAR_USERINFO );
	mapSpawnData.persistentPlayerInfo[ 0 ].Clear();
	mapSpawnData.serverInfo = *cvarSystem->MoveCVarsToDict( CVAR_SERVERINFO );
	mapSpawnData.serverInfo.Set( "si_gameType", coopVersus ? "deathmatch" : "singleplayer" );
	mapSpawnData.serverInfo.Delete( "devmap" );
	mapSpawnData.syncedCVars = *cvarSystem->MoveCVarsToDict( CVAR_NETWORKSYNC );
	MoveToNewMap( on->rules.map );
}

/*
=================
idSessionLocal::LinkTellLevel

Player 0: for one who wants to come in, and has not got it loaded
=================
*/
void idSessionLocal::LinkTellLevel( unsigned end ) {
	b3menu_game_on on;

	memset( &on, 0, sizeof( on ) );
	on.rules = coopRules;
	on.rules.resume = 0;
	idStr::Copynz( on.rules.map, mapSpawnData.serverInfo.GetString( "si_map" ), sizeof( on.rules.map ) );
	on.game = b3menu_game();
	b3menu_let_in( end, &on );
}

/*
=================
idSessionLocal::LinkAheadOver

Why it is not to be, or NULL
=================
*/
const char *idSessionLocal::LinkAheadOver( void ) {
	if ( b3link_get_state() != B3LINK_CONNECTED || !b3menu_peer( 0 )->here ) {
		return "The link cable came out.";
	}
	if ( !b3menu_peer( 0 )->playing ) {
		return "The game is over.";
	}
	if ( !b3menu_peer( 0 )->open ) {
		return "There is no more room in the game.";
	}
	if ( !MapLoadInProgress() && !mapSpawned ) {
		return "The level of the game could not be loaded.";
	}
	if ( !MapLoadInProgress() && !linkAheadAsked ) {
		linkAheadAsked = true;
		soundSystem->SetMute( true );
		LinkMenuOpen();
		b3menu_ask_start( mapSpawnData.serverInfo.GetString( "si_map" ) );
	}
	return NULL;
}

/*
=================
idSessionLocal::LinkJoin

This console is let into the game that is on
=================
*/
void idSessionLocal::LinkJoin( void ) {
	const b3menu_game_on *on = b3menu_joined();

	linkMessage.Clear();
	coopPlayers = (int)on->players;
	coopSelf = 0;
	for ( int i = 0; i < coopPlayers; i++ ) {
		const bool gone = on->ends[ i ] == B3MENU_GONE;

		if ( on->ends[ i ] == b3link_index() ) {
			coopSelf = i;
		}
		coopEnds[ i ] = on->ends[ i ];
		coopCables[ i ] = b3link_generation( on->ends[ i ] );
		coopLeaves[ i ] = gone ? 0 : COOP_STAYS;
		coopLeft[ i ] = gone;
	}
	if ( coopSelf == 0 ) {
		b3menu_leave();
		return;
	}
	if ( !idStr::Icmp( cvarSystem->GetCVarString( "ui_name" ), "Player" ) ) {
		LinkSetCVar( "ui_name", va( "Player %d", coopSelf + 1 ) );
	}
	CoopBegin( on->rules );
	coopEpoch = (int)on->epoch;
	coopLate = true;
	StartMenu();
	LinkMenuOpen();
}

static void CoopStateForget( void );

/*
=================
idSessionLocal::LinkEnd

Back to the link page
=================
*/
void idSessionLocal::LinkEnd( const char *why ) {
	if ( linkGame == LINK_NONE ) {
		return;
	}
	b3menu_leave();
	Stop();
	if ( linkGame == LINK_COOP ) {
		game->SetCoop( -1, false );
		coopStarted = false;
		coopAsked = 0;
		coopJoin = -1;
		coopJoinWait = coopLate = false;
		coopScores.Clear();
		for ( int i = 0; i < COOP_PLAYERS; i++ ) {
			coopUserInfo[ i ].Clear();
			if ( i ) {
				mapSpawnData.userInfo[ i ].Clear();
				mapSpawnData.persistentPlayerInfo[ i ].Clear();
			}
		}
		CoopStateForget();
		if ( coopState.GetDataPtr() ) {
			coopState.Clear( true );
		}
		mapSpawnData.serverInfo.Delete( "devmap" );
	} else {
		game->SetCoop( -1, false );
	}
	linkGame = LINK_NONE;
	LinkRestoreCVars();
	soundSystem->SetMute( false );
	StartMenu();
	LinkMenuOpen();
	linkMessage = why;
}

/*
=================
idSessionLocal::LinkFrame

Once a frame, ahead of the network and the game
=================
*/
void idSessionLocal::LinkFrame( void ) {
	b3menu_console self;
	b3menu_event event;
	const char *over = NULL;
	unsigned from, left = 0;

	if ( guiMainMenu == NULL ) {
		return;
	}
	if ( linkGame == LINK_NONE && b3link_get_state() == B3LINK_NONE && guiActive != guiLink ) {
		return;
	}
	if ( b3menu_get_rules()->map[ 0 ] == '\0' ) {
		b3menu_rules rules;
		idStrList maps;

		memset( &rules, 0, sizeof( rules ) );
		rules.mode = B3MENU_DEATHMATCH;
		rules.frag_limit = 10;
		rules.time_limit = 10;
		rules.skill = 1;
		LinkMaps( rules.mode, "", maps );
		if ( !maps.Num() ) {
			rules.mode = B3MENU_COOPERATIVE;
			LinkMaps( rules.mode, "", maps );
		}
		linkDataChecksum = (unsigned int)declManager->GetChecksum();
		LinkKeptRead();
		if ( rules.mode == B3MENU_COOPERATIVE && linkKept.Num() ) {
			LinkSetKept( rules );
		} else {
			LinkSetMap( rules, maps, 0 );
		}
		b3menu_set_rules( &rules );
	}
	if ( linkGame == LINK_NONE && b3link_index() == 0 && b3menu_get_rules()->resume > 1
			&& !( b3link_ends() & ( 1u << ( b3menu_get_rules()->resume - 1 ) ) ) ) {
		// who had the game to go on with is not there any more
		b3menu_rules rules = *b3menu_get_rules();
		idStrList maps;

		LinkMaps( rules.mode, "", maps );
		LinkSetMap( rules, maps, 0 );
		b3menu_set_rules( &rules );
	}

	self.here			= true;
	self.on_page		= ( guiLink != NULL && guiActive == guiLink ) || linkGame == LINK_AHEAD;
	self.playing		= linkGame == LINK_COOP;
	self.open			= CoopOpen();
	self.tick_rate		= (unsigned)USERCMD_HZ;
	self.data_checksum	= linkDataChecksum;
	b3menu_speak( &self );

	while ( ( event = b3menu_listen( &from ) ) != B3MENU_NOTHING ) {
		switch ( event ) {
		case B3MENU_START_ASKED:
		case B3MENU_READY_ASKED:
			if ( linkGame == LINK_NONE && b3link_index() == 0 && LinkCannotStart() == NULL ) {
				LinkStart();
			} else if ( CoopOpen() && event == B3MENU_READY_ASKED && !idStr::Icmp( b3menu_ready_level(), mapSpawnData.serverInfo.GetString( "si_map" ) ) ) {
				coopAsked |= 1u << from;
				coopAskedMap = b3menu_ready_level();
			} else if ( CoopOpen() && LinkNotReady( from ) == NULL ) {
				LinkTellLevel( from );
			}
			break;
		case B3MENU_JOIN:
			if ( b3menu_joined()->players ) {
				if ( linkGame == LINK_AHEAD && linkAheadAsked ) {
					LinkJoin();
				} else {
					b3menu_leave();		// it was given up meanwhile
				}
			} else if ( ( linkGame == LINK_NONE && self.on_page ) || ( linkGame == LINK_AHEAD && linkAheadAsked && linkMessage.IsEmpty() ) ) {
				LinkAhead();		// or again, the others are in another level now
			}
			break;
		case B3MENU_GO:
			if ( !( b3menu_players() & ( 1u << b3link_index() ) ) ) {
				break;
			}
			if ( linkGame != LINK_COOP && self.on_page ) {
				LinkBegin();
			} else {
				b3menu_leave();
			}
			break;
		case B3MENU_LEFT:
			left |= 1u << from;
			coopAsked &= ~( 1u << from );
			break;
		default:
			break;
		}
	}

	if ( coopAsked && coopAskedMap.Icmp( mapSpawnData.serverInfo.GetString( "si_map" ) ) ) {
		// the players have gone on to another level: who waits loads it as well
		for ( unsigned i = 0; i < B3LINK_ENDS; i++ ) {
			if ( coopAsked & ( 1u << i ) ) {
				LinkTellLevel( i );
			}
		}
		coopAsked = 0;
	}

	if ( linkGame != LINK_COOP ) {
		// of a game this console is not in
		b3link_flush( B3LINK_CHANNEL_SYNC );
	}
	if ( linkGame != LINK_NONE ) {
		over = linkGame == LINK_AHEAD ? LinkAheadOver() : CoopMissing( left );
		if ( !over && linkGame == LINK_COOP && coopStarted && !mapSpawned && !MapLoadInProgress() ) {
			over = "The game is over.";
		}
		if ( over && linkMessage.IsEmpty() ) {
			linkMessage = over;
		}
		// a map half loaded is loaded to its end first
		if ( linkMessage.Length() && !MapLoadInProgress() ) {
			idStr why = linkMessage;
			LinkEnd( why );
		}
	}

	if ( guiLink != NULL && guiActive == guiLink ) {
		LinkMenuGuiVars();
	}
}

/*
===============================================================================

	The game of several consoles

	Each console runs the whole game for all of the players, tic by tic, by its
	own player's commands and the ones the others sent of theirs: the same
	commands give the same game, so nothing of the game itself goes over the
	cable.  A tic waits until every command for it is here, which is also how
	they keep together over a level load or a player in a menu.

	What the game reads that one player may have set and another not goes over
	first: who the players are, and the game's own cvars, player 0's.

	Who leaves a game that has more than one other is out of it from one tic on,
	the same one everywhere, and player 0 says which.

===============================================================================
*/

enum {
	// each has coopEpoch behind it
	COOP_MSG_WHO = 1,			// userinfo, and player 0's cvars behind it
	COOP_MSG_COMMAND,			// tic, usercmd, how far ahead it is of each player's
	COOP_MSG_HASH,				// tic, idGame::CoopStateHash after it
	COOP_MSG_STATE,				// tic, size: a saved game follows
	COOP_MSG_STATE_DATA,		// a part of it
	COOP_MSG_LEAVES,			// player 0's: who, and from which tic on
	COOP_MSG_KEPT,				// size, a part: the game that goes on, ahead of his WHO
	COOP_MSG_JOIN,				// player 0's: who comes in, and his end
	COOP_MSG_INFOS,				// player 0's: every player's userinfo, for the one who came
	COOP_MSG_SCORES				// player 0's: of the match that begins again
};

/*
=================
LinkImpulse_f

The game's own way to have an impulse made with the next command
=================
*/
void LinkImpulse_f( const idCmdArgs &args ) {
	sessLocal.coopImpulse = atoi( args.Argv( 1 ) );
}

/*
=================
LinkPlay_f
=================
*/
void LinkPlay_f( const idCmdArgs &args ) {
	if ( sessLocal.linkGame == idSessionLocal::LINK_NONE ) {
		sessLocal.Stop();
		sessLocal.StartMenu();
		sessLocal.LinkMenuOpen();
	}
}

/*
=================
idSessionLocal::CoopPlayerAt

The player at an end of the cable, or -1
=================
*/
int idSessionLocal::CoopPlayerAt( unsigned end ) const {
	int player = -1;

	// (who left can have been at the end where another one is now)
	for ( int i = 0; i < coopPlayers; i++ ) {
		if ( coopEnds[ i ] == end && ( player < 0 || coopLeaves[ i ] == COOP_STAYS ) ) {
			player = i;
		}
	}
	return player;
}

/*
=================
idSessionLocal::CoopReady

The tic for which a command is not here yet
=================
*/
int idSessionLocal::CoopReady( void ) const {
	int ready = coopMade;

	for ( int i = 0; i < coopPlayers; i++ ) {
		if ( i != coopSelf && coopTaken[ i ] < ready && coopTaken[ i ] < coopLeaves[ i ] ) {
			ready = coopTaken[ i ];
		}
	}
	return ready;
}

/*
=================
idSessionLocal::CoopLeft

How many go on
=================
*/
int idSessionLocal::CoopLeft( void ) const {
	int num = 0;

	for ( int i = 0; i < coopPlayers; i++ ) {
		num += coopLeaves[ i ] == COOP_STAYS;
	}
	return num;
}

/*
=================
idSessionLocal::CoopLeave
=================
*/
void idSessionLocal::CoopLeave( int player, int tic ) {
	if ( player == coopJoin && coopJoinWait ) {
		// he was not in the game yet; a deathmatch goes on as if nothing had
		// been, and a co-operative one from the saved game
		coopJoin = -1;
		coopJoinWait = !coopVersus;
		coopLeaves[ player ] = 0;
		coopLeft[ player ] = true;
		return;
	}
	coopLeaves[ player ] = tic;
	// with nothing of his loaded yet he is not loaded at all
	coopLeft[ player ] = tic == 0 && !mapSpawned && !MapLoadInProgress();
}

/*
=================
idSessionLocal::CoopMissing

Looks for players who are not there any more.  left has a bit for each end
that said so.  Returns why the game is over, or NULL
=================
*/
const char *idSessionLocal::CoopMissing( unsigned left ) {
	bool gone[ COOP_PLAYERS ];
	bool some = false;

	if ( b3link_get_state() != B3LINK_CONNECTED || b3link_generation( coopEnds[ coopSelf ] ) != coopCables[ coopSelf ] ) {
		return "The link cable came out, and the game with it.";
	}
	for ( int i = 0; i < coopPlayers; i++ ) {
		const unsigned end = coopEnds[ i ];
		const bool pulled = !( b3link_ends() & ( 1u << end ) ) || b3link_generation( end ) != coopCables[ i ];

		gone[ i ] = coopLeaves[ i ] == COOP_STAYS && ( pulled || ( left & ( 1u << end ) ) );
		some |= gone[ i ];
		if ( gone[ i ] && ( i == 0 || coopPlayers == 2 || ( !coopStarted && !coopLate ) ) ) {
			return pulled ? "The link cable came out, and the game with it."
				: coopPlayers == 2 ? "The other player left the game." : "One of the players left the game.";
		}
	}
	if ( some && coopSelf == 0 ) {
		// what he sent has to be here first: nobody has more of it
		CoopListen();
		for ( int i = 1; i < coopPlayers; i++ ) {
			if ( gone[ i ] ) {
				byte buffer[ 16 ];
				idBitMsg msg;

				msg.Init( buffer, sizeof( buffer ) );
				msg.WriteByte( COOP_MSG_LEAVES );
				msg.WriteByte( coopEpoch );
				msg.WriteByte( i );
				msg.WriteInt( coopTaken[ i ] );
				b3link_send( B3LINK_CHANNEL_SYNC, msg.GetData(), msg.GetSize() );
				CoopLeave( i, coopTaken[ i ] );
			}
		}
	}
	if ( CoopLeft() < 2 ) {
		return "The other players left the game.";
	}
	return NULL;
}

/*
=================
idSessionLocal::CoopOpen

Player 0: another one can come in
=================
*/
bool idSessionLocal::CoopOpen( void ) const {
	if ( linkGame != LINK_COOP || !coopStarted || coopSelf ) {
		return false;
	}
	for ( int i = 0; i < coopPlayers; i++ ) {
		if ( coopLeft[ i ] ) {
			return true;
		}
	}
	return coopPlayers < COOP_PLAYERS;
}

/*
=================
idSessionLocal::CoopAdmit

Player 0: lets one in who asked for it, when the game is such that it can stop
=================
*/
void idSessionLocal::CoopAdmit( void ) {
	b3menu_game_on on;
	byte buffer[ 16 ];
	idBitMsg msg;
	unsigned end = 0;
	int player = coopPlayers;

	if ( !coopAsked || !CoopOpen() || coopParted || coopStateSize || coopJoin >= 0 || !coopTic || !game->CoopMayJoin() ) {
		return;
	}
	for ( int i = coopPlayers - 1; i >= 0; i-- ) {
		if ( coopLeft[ i ] ) {
			player = i;
		} else if ( coopLeaves[ i ] != COOP_STAYS ) {
			return;			// one is about to go
		}
	}
	for ( ; end < B3LINK_ENDS; end++ ) {
		if ( !( coopAsked & ( 1u << end ) ) ) {
			continue;
		}
		if ( !( b3link_ends() & ( 1u << end ) ) || LinkNotReady( end ) ) {
			coopAsked &= ~( 1u << end );
			continue;
		}
		const int there = CoopPlayerAt( end );
		if ( there < 0 || coopLeaves[ there ] != COOP_STAYS ) {
			break;
		}
		// it was in the game before, and is about to be out of it
	}
	if ( end == B3LINK_ENDS ) {
		return;
	}
	coopAsked &= ~( 1u << end );

	coopPlayers = Max( coopPlayers, player + 1 );
	coopEnds[ player ] = end;
	coopCables[ player ] = b3link_generation( end );
	coopLeaves[ player ] = COOP_STAYS;
	coopLeft[ player ] = false;
	coopHeard &= ~( 1u << player );
	coopJoin = player;
	coopJoinWait = true;

	memset( &on, 0, sizeof( on ) );
	on.rules = coopRules;
	on.rules.resume = 0;
	on.game = b3menu_game();
	on.epoch = (unsigned)coopEpoch;
	on.players = (unsigned)coopPlayers;
	for ( int i = 0; i < coopPlayers; i++ ) {
		on.ends[ i ] = coopLeft[ i ] ? B3MENU_GONE : coopEnds[ i ];
	}
	b3menu_let_in( end, &on );

	msg.Init( buffer, sizeof( buffer ) );
	msg.WriteByte( COOP_MSG_JOIN );
	msg.WriteByte( coopEpoch );
	msg.WriteByte( player );
	msg.WriteByte( end );
	b3link_send( B3LINK_CHANNEL_SYNC, msg.GetData(), msg.GetSize() );
}

/*
=================
idSessionLocal::CoopJoinTell

Player 0: who all are, and the game's cvars, ahead of the saved game
=================
*/
void idSessionLocal::CoopJoinTell( void ) {
	static byte buffer[ B3LINK_MAX_MESSAGE ];
	idDict infos[ COOP_PLAYERS ];
	idBitMsg msg;

	for ( int i = 0; i < coopPlayers; i++ ) {
		if ( i != coopJoin && !coopLeft[ i ] && !idStr::Icmp( coopUserInfo[ i ].GetString( "ui_name" ), coopUserInfo[ coopJoin ].GetString( "ui_name" ) ) ) {
			coopUserInfo[ coopJoin ].Set( "ui_name", va( "%s %d", idStr( coopUserInfo[ coopJoin ].GetString( "ui_name" ) ).c_str(), coopJoin + 1 ) );
			i = -1;
		}
	}
	for ( int i = 0; i < coopPlayers; i++ ) {
		infos[ i ] = coopUserInfo[ i ];
	}
	CoopSpeak();
	msg.Init( buffer, sizeof( buffer ) );
	msg.SetAllowOverflow( true );
	msg.WriteByte( COOP_MSG_INFOS );
	msg.WriteByte( coopEpoch );
	for ( int i = 0; i < coopPlayers; i++ ) {
		coopUserInfo[ i ] = infos[ i ];
		mapSpawnData.userInfo[ i ] = infos[ i ];
		msg.WriteDeltaDict( infos[ i ], NULL );
	}
	if ( msg.IsOverflowed() || !b3link_send( B3LINK_CHANNEL_SYNC, msg.GetData(), msg.GetSize() ) ) {
		linkMessage = "The settings of the players do not fit over the cable.";
	}
}

/*
=================
idSessionLocal::CoopBegin
=================
*/
void idSessionLocal::CoopBegin( const b3menu_rules &with ) {
	const b3menu_rules *rules = &coopRules;

	coopRules = with;
	Stop();
	linkGame = LINK_COOP;
	coopVersus = rules->mode != B3MENU_COOPERATIVE;
	coopStarted = coopSpoken = coopParted = false;
	coopHeard = 1u << coopSelf;
	coopTic = coopMade = 0;
	memset( coopTaken, 0, sizeof( coopTaken ) );
	b3pace_reset( &coopPace );
	coopLatched = com_ticNumber;
	coopStalled = 0;
	coopImpulse = 0;
	coopAgreed = 0;
	coopEpoch = (int)( b3menu_game() * 16 ) & 0xff;
	coopPartings = 0;
	coopPartedTic = 0;
	coopStateSize = coopStateDone = 0;
	coopAsked = 0;
	coopJoin = -1;
	coopJoinWait = coopLate = false;
	coopKept.Clear();
	coopScores.Clear();
	memset( coopCmds, 0, sizeof( coopCmds ) );
	memset( coopHashes, -1, sizeof( coopHashes ) );

	LinkSetCVar( "g_skill", va( "%u", rules->skill ) );
	LinkSetCVar( "g_nightmare", cvarSystem->GetCVarString( "g_nightmare" ) );
	LinkSetCVar( "developer", "0" );
	if ( coopVersus ) {
		LinkSetCVar( "ui_spectate", "Play" );
		LinkSetCVar( "ui_ready", "Ready" );
		LinkSetCVar( "si_gameType", "deathmatch" );
		LinkSetCVar( "si_map", rules->map );
		LinkSetCVar( "si_fragLimit", va( "%u", rules->frag_limit ) );
		LinkSetCVar( "si_timeLimit", va( "%u", rules->time_limit ) );
		LinkSetCVar( "si_maxPlayers", va( "%d", coopPlayers ) );
		LinkSetCVar( "si_warmup", "0" );
		LinkSetCVar( "g_mapCycle", "" );		// the same map again
	}
}

/*
=================
idSessionLocal::CoopKeptSend

As it is: what is taken from it has to be the same everywhere, to the letter
=================
*/
void idSessionLocal::CoopKeptSend( void ) {
	static byte buffer[ 12288 ];
	idBitMsg msg;

	if ( !linkKept.Num() || linkKeptMap.Icmp( coopRules.map ) ) {
		return;
	}
	coopKept = linkKept;
	for ( int at = 0; at < linkKept.Num(); ) {
		const int part = Min( linkKept.Num() - at, (int)sizeof( buffer ) - 16 );
		msg.Init( buffer, sizeof( buffer ) );
		msg.BeginWriting();
		msg.WriteByte( COOP_MSG_KEPT );
		msg.WriteByte( coopEpoch );
		msg.WriteInt( linkKept.Num() );
		msg.WriteData( linkKept.Ptr() + at, part );
		b3link_send( B3LINK_CHANNEL_SYNC, msg.GetData(), msg.GetSize() );
		at += part;
	}
}

/*
=================
idSessionLocal::CoopKeptTake

Gives every player what he had.  He is known by his name; who has another one
takes the place of somebody who is not here, and whoever is left over comes
with what the first one has
=================
*/
bool idSessionLocal::CoopKeptTake( void ) {
	idDict head, level, infos[ B3LINK_ENDS ];
	int whose[ COOP_PLAYERS ];
	bool taken[ B3LINK_ENDS ];

	if ( !LinkKeptLook( coopKept, head ) || idStr::Icmp( head.GetString( "map" ), coopRules.map ) ) {
		return false;
	}
	const int num = LinkKeptDicts( coopKept ) - 2;
	idFile_Memory file( "kept", (const char *)coopKept.Ptr(), coopKept.Num() );
	file.Seek( LINK_KEPT_START, FS_SEEK_SET );
	head.ReadFromFileHandle( &file );
	level.ReadFromFileHandle( &file );
	for ( int i = 0; i < num; i++ ) {
		infos[ i ].ReadFromFileHandle( &file );
		taken[ i ] = false;
	}
	for ( int i = 0; i < coopPlayers; i++ ) {
		whose[ i ] = -1;
		for ( int j = 0; j < num && whose[ i ] < 0; j++ ) {
			if ( !taken[ j ] && !idStr::Icmp( coopUserInfo[ i ].GetString( "ui_name" ), head.GetString( va( "name%d", j ) ) ) ) {
				whose[ i ] = j;
				taken[ j ] = true;
			}
		}
	}
	for ( int i = 0; i < coopPlayers; i++ ) {
		for ( int j = 0; j < num && whose[ i ] < 0; j++ ) {
			if ( !taken[ j ] ) {
				whose[ i ] = j;
				taken[ j ] = true;
			}
		}
		mapSpawnData.persistentPlayerInfo[ i ] = infos[ whose[ i ] < 0 ? 0 : whose[ i ] ];
	}
	LinkSetCVar( "si_entityFilter", head.GetString( "filter" ) );
	game->SetPersistentLevelInfo( level );
	return true;
}

/*
=================
idSessionLocal::CoopSpeak
=================
*/
void idSessionLocal::CoopSpeak( void ) {
	static byte buffer[ B3LINK_MAX_MESSAGE ];
	const int self = coopSelf;
	idBitMsg msg;

	if ( !coopStarted && !coopVersus && coopRules.resume && coopEnds[ self ] == coopRules.resume - 1 ) {
		CoopKeptSend();
	}
	msg.Init( buffer, sizeof( buffer ) );
	msg.SetAllowOverflow( true );
	msg.WriteByte( COOP_MSG_WHO );
	msg.WriteByte( coopEpoch );
	coopUserInfo[ self ] = *cvarSystem->MoveCVarsToDict( CVAR_USERINFO );
	cvarSystem->ClearModifiedFlags( CVAR_USERINFO );
	msg.WriteDeltaDict( coopUserInfo[ self ], NULL );
	if ( self == 0 ) {
		idDict cvars = *cvarSystem->MoveCVarsToDict( CVAR_GAME );
		for ( int i = cvars.GetNumKeyVals() - 1; i >= 0; i-- ) {
			// the players' own, which went before
			if ( !idStr::Icmpn( cvars.GetKeyVal( i )->GetKey(), "ui_", 3 ) ) {
				cvars.Delete( cvars.GetKeyVal( i )->GetKey() );
			}
		}
		msg.WriteDeltaDict( cvars, NULL );
	}
	if ( msg.IsOverflowed() ) {
		linkMessage = "The settings of this console do not fit over the cable.";
		return;
	}
	coopSpoken = b3link_send( B3LINK_CHANNEL_SYNC, msg.GetData(), msg.GetSize() );

	// as the others get it: a letter that does not go over a cable is another
	// one there
	idBitMsg back;
	back.Init( buffer, sizeof( buffer ) );
	back.SetSize( msg.GetSize() );
	back.BeginReading();
	back.ReadByte();
	back.ReadByte();
	back.ReadDeltaDict( coopUserInfo[ self ], NULL );
}

/*
=================
idSessionLocal::CoopCompare

A player's game against this console's
=================
*/
void idSessionLocal::CoopCompare( int which, int tic, unsigned int hash ) {
	const int slot = ( tic / COOP_HASH_TICS ) % COOP_HASHES;

	coopHashes[ slot ].tic[ which ] = tic;
	coopHashes[ slot ].hash[ which ] = hash;
	for ( int i = 0; i < coopPlayers; i++ ) {
		const int other = which == coopSelf ? i : which;

		if ( which != coopSelf && i != coopSelf ) {
			continue;
		}
		if ( other == coopSelf || coopHashes[ slot ].tic[ other ] != tic || coopHashes[ slot ].tic[ coopSelf ] != tic ) {
			continue;
		}
		if ( coopHashes[ slot ].hash[ other ] == coopHashes[ slot ].hash[ coopSelf ] ) {
			coopAgreed++;
			continue;
		}
		if ( coopParted ) {
			continue;
		}
		coopParted = true;
		common->Warning( "co-operative: the games of players %d and %d differ at tic %d", coopSelf + 1, other + 1, tic );
		// all start again from player 0's (CoopSendState), unless that has been
		// no help
		coopPartings = tic - coopPartedTic < 60 * USERCMD_HZ ? coopPartings + 1 : 1;
		coopPartedTic = tic;
		if ( coopPartings > 4 ) {
			linkMessage = "The consoles do not run the game alike, and cannot play it together.";
		}
	}
}

/*
=================
idSessionLocal::CoopListen
=================
*/
void idSessionLocal::CoopListen( void ) {
	static byte buffer[ B3LINK_MAX_MESSAGE + 1 ];
	unsigned from;
	int size;

	// (what comes behind a saved game is for after it is loaded)
	while ( !( coopSelf && coopStateSize && coopStateDone >= coopStateSize )
			&& ( size = b3link_recv( B3LINK_CHANNEL_SYNC, &from, buffer, sizeof( buffer ) - 1 ) ) >= 0 ) {
		const int other = CoopPlayerAt( from );
		idBitMsg msg;

		if ( other < 0 || other == coopSelf ) {
			continue;
		}
		msg.Init( buffer, sizeof( buffer ) );
		msg.SetSize( size );
		msg.BeginReading();
		const int kind = msg.ReadByte();
		const int epoch = msg.ReadByte();
		if ( coopVersus && other == 0 && ( coopStarted || coopLate ) && epoch == ( ( coopEpoch + 1 ) & 0xff ) ) {
			CoopAgain();
		}
		if ( kind == COOP_MSG_LEAVES && other == 0 ) {
			const int player = msg.ReadByte();
			const int tic = msg.ReadInt();
			if ( player > 0 && player < coopPlayers && player != coopSelf && coopLeaves[ player ] == COOP_STAYS ) {
				CoopLeave( player, epoch == coopEpoch ? tic : 0 );
			}
			continue;
		}
		if ( kind == COOP_MSG_JOIN && other == 0 && epoch == coopEpoch && coopStarted ) {
			const int player = msg.ReadByte();
			const unsigned end = (unsigned)msg.ReadByte();
			if ( player > 0 && player < COOP_PLAYERS && player <= coopPlayers && player != coopSelf ) {
				coopPlayers = Max( coopPlayers, player + 1 );
				coopEnds[ player ] = end;
				coopCables[ player ] = b3link_generation( end );
				coopLeaves[ player ] = COOP_STAYS;
				coopLeft[ player ] = false;
				coopJoin = player;
				coopJoinWait = true;
			}
			continue;
		}
		if ( epoch != coopEpoch ) {
			continue;		// of an earlier game, or from before the last saved one
		}
		switch ( kind ) {
		case COOP_MSG_WHO: {
			coopUserInfo[ other ].Clear();
			msg.ReadDeltaDict( coopUserInfo[ other ], NULL );
			if ( other == 0 ) {
				idDict cvars;
				msg.ReadDeltaDict( cvars, NULL );
				for ( int i = 0; i < cvars.GetNumKeyVals(); i++ ) {
					const idKeyValue *kv = cvars.GetKeyVal( i );
					if ( cvarSystem->Find( kv->GetKey() ) && kv->GetValue().Cmp( cvarSystem->GetCVarString( kv->GetKey() ) ) ) {
						LinkSetCVar( kv->GetKey(), kv->GetValue() );
					}
				}
			}
			coopHeard |= 1u << other;
			break;
		}
		case COOP_MSG_COMMAND: {
			const int tic = msg.ReadInt();
			if ( tic != coopTaken[ other ] ) {
				break;
			}
			usercmd_t &cmd = coopCmds[ other ][ tic % COOP_WINDOW ];
			memset( &cmd, 0, sizeof( cmd ) );
			cmd.buttons = msg.ReadByte();
			cmd.flags = msg.ReadByte();
			cmd.impulse = msg.ReadChar();
			cmd.forwardmove = msg.ReadChar();
			cmd.rightmove = msg.ReadChar();
			cmd.upmove = msg.ReadChar();
			cmd.angles[ 0 ] = msg.ReadShort();
			cmd.angles[ 1 ] = msg.ReadShort();
			cmd.angles[ 2 ] = msg.ReadShort();
			cmd.mx = msg.ReadShort();
			cmd.my = msg.ReadShort();
			coopTaken[ other ]++;
			for ( int i = 0; i < coopPlayers; i++ ) {
				const int lead = msg.ReadChar();
				if ( i == coopSelf ) {
					b3pace_heard( &coopPace, (unsigned)other, coopMade, coopTaken[ other ], coopTaken[ other ], lead );
				}
			}
			break;
		}
		case COOP_MSG_HASH: {
			const int tic = msg.ReadInt();
			CoopCompare( other, tic, (unsigned int)msg.ReadInt() );
			break;
		}
		case COOP_MSG_INFOS: {
			for ( int i = 0; other == 0 && i < coopPlayers; i++ ) {
				msg.ReadDeltaDict( coopUserInfo[ i ], NULL );
				mapSpawnData.userInfo[ i ] = coopUserInfo[ i ];
			}
			break;
		}
		case COOP_MSG_SCORES: {
			if ( other == 0 ) {
				msg.ReadDeltaDict( coopScores, NULL );
			}
			break;
		}
		case COOP_MSG_KEPT: {
			const int whole = msg.ReadInt();
			const int part = size - msg.GetReadCount();
			if ( !coopStarted && coopRules.resume && from == coopRules.resume - 1 && part > 0
					&& whole <= LINK_KEPT_MOST && coopKept.Num() + part <= whole ) {
				const int at = coopKept.Num();
				coopKept.AssureSize( whole );
				coopKept.SetNum( at + part, false );
				memcpy( coopKept.Ptr() + at, buffer + msg.GetReadCount(), part );
			}
			break;
		}
		case COOP_MSG_STATE: {
			const int tic = msg.ReadInt();
			const int whole = msg.ReadInt();
			if ( other == 0 ) {
				CoopExpectState( tic, whole );
			}
			break;
		}
		case COOP_MSG_STATE_DATA: {
			if ( other == 0 ) {
				CoopReadState( buffer + msg.GetReadCount(), size - msg.GetReadCount() );
			}
			break;
		}
		default:
			break;
		}
	}
}

/*
The saved game goes over the cable deflated, and a part of it each frame: some
megabytes are a few hundred kilobytes then, and no frame has to do all of it
*/
#define COOP_STATE_MOST		( 64 * 1024 * 1024 )
#define COOP_STATE_STEP		( 1024 * 1024 )		// deflated in a frame

static void *	coop_deflate;
static void *	coop_inflate;
static bool		coop_stateOut;			// all of it is deflated and sent

static void CoopStateForget( void ) {
	rdeflate_free( coop_deflate );
	rinflate_free( coop_inflate );
	coop_deflate = coop_inflate = NULL;
}

/*
=================
idSessionLocal::CoopSendState

Console 0: the game as it is here, saved, and sent as the cable has room.
The other consoles wait for it: nothing is made for a tic, or run, meanwhile.
=================
*/
void idSessionLocal::CoopSendState( void ) {
	static byte buffer[ 12288 ];
	idBitMsg msg;
	int left = COOP_STATE_STEP;

	if ( !coopStateSize ) {
		coopState.Clear( false );
		if ( !SaveGame( "link", true, NULL, &coopState ) || !coopState.Length() || coopState.Length() > COOP_STATE_MOST ) {
			linkMessage = "The game could not be saved for the other players.";
			return;
		}
		if ( coop_deflate ) {
			rdeflate_reset( coop_deflate, 3, -15 );
		} else if ( ( coop_deflate = rdeflate_new( 3, -15 ) ) == NULL ) {
			linkMessage = "There is no memory to send the game to the other players.";
			return;
		}
		coop_stateOut = false;
		syncNextGameFrame = false;
		coopStateTic = coopTic;
		coopStateSize = coopState.Length();
		coopStateDone = 0;
		msg.Init( buffer, sizeof( buffer ) );
		msg.WriteByte( COOP_MSG_STATE );
		msg.WriteByte( coopEpoch );
		msg.WriteInt( coopStateTic );
		msg.WriteInt( coopStateSize );
		b3link_send( B3LINK_CHANNEL_SYNC, msg.GetData(), msg.GetSize() );
	}
	while ( !coop_stateOut ) {
		int filled = 2;

		if ( left <= 0 || b3link_room() < sizeof( buffer ) + 256 ) {
			return;
		}
		buffer[ 0 ] = COOP_MSG_STATE_DATA;
		buffer[ 1 ] = (byte)coopEpoch;
		while ( filled < (int)sizeof( buffer ) && left > 0 && !coop_stateOut ) {
			const int part = Min( coopStateSize - coopStateDone, 65536 );
			size_t read = 0, wrote = 0;

			rdeflate_set_in( coop_deflate, (const uint8_t *)coopState.GetDataPtr() + coopStateDone, part );
			rdeflate_set_out( coop_deflate, buffer + filled, sizeof( buffer ) - filled );
			if ( coopStateDone + part == coopStateSize ) {
				rdeflate_finish( coop_deflate );
			}
			const int status = rdeflate_process( coop_deflate, &read, &wrote );
			if ( status == RDEFLATE_PROCESS_ERROR || ( status != RDEFLATE_PROCESS_END && !read && !wrote ) ) {
				linkMessage = "The game could not be sent to the other players.";
				return;
			}
			coopStateDone += (int)read;
			left -= (int)read;
			filled += (int)wrote;
			coop_stateOut = status == RDEFLATE_PROCESS_END;
		}
		if ( filled > 2 && !b3link_send( B3LINK_CHANNEL_SYNC, buffer, filled ) ) {
			linkMessage = "The game could not be sent to the other players.";
			return;
		}
	}
	CoopTakeState();
}

/*
=================
idSessionLocal::CoopExpectState

Another console: one is on its way
=================
*/
void idSessionLocal::CoopExpectState( int tic, int size ) {
	if ( size <= 0 || size > COOP_STATE_MOST ) {
		linkMessage = "The game came over the cable damaged.";
		return;
	}
	if ( coop_inflate ) {
		rinflate_reset( coop_inflate, -15 );
	} else if ( ( coop_inflate = rinflate_new( -15 ) ) == NULL ) {
		linkMessage = "There is no memory for the game of the others.";
		return;
	}
	coopStateTic = tic;
	coopStateSize = size;
	coopStateDone = 0;
	coopState.Clear( false );
}

/*
=================
idSessionLocal::CoopReadState

Another console: a part of it came
=================
*/
void idSessionLocal::CoopReadState( const byte *data, int size ) {
	static byte buffer[ 65536 ];

	if ( !coopStateSize || !coop_inflate ) {
		return;
	}
	while ( coopStateDone < coopStateSize ) {
		size_t read = 0, wrote = 0;

		rinflate_set_in( coop_inflate, data, size );
		rinflate_set_out( coop_inflate, buffer, Min( (int)sizeof( buffer ), coopStateSize - coopStateDone ) );
		const int status = rinflate_process( coop_inflate, &read, &wrote );
		if ( status == RDEFLATE_PROCESS_ERROR ) {
			linkMessage = "The game came over the cable damaged.";
			return;
		}
		coopState.Write( buffer, (int)wrote );
		coopStateDone += (int)wrote;
		data += read;
		size -= (int)read;
		if ( status == RDEFLATE_PROCESS_END || ( !read && !wrote ) ) {
			break;
		}
	}
}

/*
=================
idSessionLocal::CoopTakeState

All of it is here, on this console: the same one is loaded on each
=================
*/
void idSessionLocal::CoopTakeState( void ) {
	idFile_Memory *file = new idFile_Memory( "link.save", (const char *)coopState.GetDataPtr(), coopStateSize );

	if ( coopLate ) {
		coopLate = false;
		coopStarted = true;
		coopJoin = coopSelf;
		cvarSystem->ClearModifiedFlags( CVAR_USERINFO );
		game->SetCoop( coopSelf, false );
	}
	coopJoinWait = false;
	coopEpoch = ( coopEpoch + 1 ) & 0xff;
	coopTic = coopMade = coopStateTic;
	for ( int i = 0; i < COOP_PLAYERS; i++ ) {
		coopTaken[ i ] = coopStateTic;
	}
	b3pace_reset( &coopPace );
	for ( int i = 0; i < coopPlayers; i++ ) {
		// who was out by then is not in it, and who was not goes now
		coopLeft[ i ] = coopLeaves[ i ] < coopStateTic;
		if ( coopLeaves[ i ] != COOP_STAYS ) {
			coopLeaves[ i ] = Min( coopLeaves[ i ], coopStateTic );
		}
	}
	coopStateSize = coopStateDone = 0;
	coopParted = false;
	memset( coopHashes, -1, sizeof( coopHashes ) );
	common->Printf( "co-operative: all go on from the saved game of tic %d\n", coopStateTic );
	SetGUI( NULL, NULL );
	if ( !LoadGame( "link", file ) ) {
		linkMessage = "The two games went apart, and could not be brought together.";
	}
}

/*
=================
idSessionLocal::CoopAgain

A deathmatch has little to lose: its consoles, once they have gone apart or
somebody comes in, begin the map again rather than to send one's to the others.
Player 0's console does it first, and says how the match stands: that is there
ahead of any command of its player's, and so of the first tic
=================
*/
void idSessionLocal::CoopAgain( void ) {
	coopScores.Clear();
	if ( coopSelf == 0 ) {
		game->GetMatchScores( coopScores );
	}
	coopJoin = -1;
	coopJoinWait = coopLate = false;
	coopEpoch = ( coopEpoch + 1 ) & 0xff;
	coopTic = coopMade = 0;
	memset( coopTaken, 0, sizeof( coopTaken ) );
	for ( int i = 0; i < coopPlayers; i++ ) {
		if ( coopLeaves[ i ] != COOP_STAYS ) {
			coopLeaves[ i ] = 0;
			coopLeft[ i ] = true;		// he is not loaded
		}
	}
	b3pace_reset( &coopPace );
	coopParted = false;
	memset( coopHashes, -1, sizeof( coopHashes ) );
	if ( coopSelf == 0 ) {
		static byte buffer[ 4096 ];
		idBitMsg msg;

		msg.Init( buffer, sizeof( buffer ) );
		msg.SetAllowOverflow( true );
		msg.WriteByte( COOP_MSG_SCORES );
		msg.WriteByte( coopEpoch );
		msg.WriteDeltaDict( coopScores, NULL );
		// as the others get it
		idBitMsg back;
		back.Init( buffer, sizeof( buffer ) );
		back.SetSize( msg.GetSize() );
		back.BeginReading();
		back.ReadByte();
		back.ReadByte();
		back.ReadDeltaDict( coopScores, NULL );
		if ( msg.IsOverflowed() || !b3link_send( B3LINK_CHANNEL_SYNC, msg.GetData(), msg.GetSize() ) ) {
			linkMessage = "The scores of the match do not fit over the cable.";
		}
	}
	LinkSetCVar( "si_maxPlayers", va( "%d", coopPlayers ) );
	common->Printf( "co-operative: the match begins again\n" );
	SetGUI( NULL, NULL );
	CoopStart();
}

/*
=================
idSessionLocal::CoopStart

All know of each other what the game has to know: the same new game on each
=================
*/
void idSessionLocal::CoopStart( void ) {
	const b3menu_rules *rules = &coopRules;
	idStrList maps;

	coopStarted = true;
	cvarSystem->ClearModifiedFlags( CVAR_USERINFO );
	for ( int i = 1; i < coopPlayers; i++ ) {
		for ( int j = 0; j < i; j++ ) {
			if ( !idStr::Icmp( coopUserInfo[ i ].GetString( "ui_name" ), coopUserInfo[ j ].GetString( "ui_name" ) ) ) {
				coopUserInfo[ i ].Set( "ui_name", va( "%s %d", idStr( coopUserInfo[ i ].GetString( "ui_name" ) ).c_str(), i + 1 ) );
				j = -1;
			}
		}
	}
	for ( int i = 0; i < coopPlayers; i++ ) {
		mapSpawnData.userInfo[ i ] = coopUserInfo[ i ];
		mapSpawnData.persistentPlayerInfo[ i ].Clear();
	}
	LinkSetCVar( "si_entityFilter", "" );
	game->SetPersistentLevelInfo( idDict() );
	const bool resumed = !coopVersus && coopRules.resume && CoopKeptTake();
	coopKept.Clear();
	mapSpawnData.serverInfo = *cvarSystem->MoveCVarsToDict( CVAR_SERVERINFO );
	mapSpawnData.serverInfo.Set( "si_gameType", coopVersus ? "deathmatch" : "singleplayer" );
	mapSpawnData.serverInfo.Delete( "devmap" );
	mapSpawnData.syncedCVars = *cvarSystem->MoveCVarsToDict( CVAR_NETWORKSYNC );
	// past the first level the players start with what its makers gave
	// themselves to try it out: about what one has got by then
	if ( !coopVersus && !resumed && LinkMaps( B3MENU_COOPERATIVE, rules->map, maps ) > 0 ) {
		mapSpawnData.serverInfo.Set( "devmap", "1" );
	}
	game->SetCoop( coopSelf, coopVersus );
	MoveToNewMap( rules->map );
}

/*
=================
idSessionLocal::CoopFrame
=================
*/
void idSessionLocal::CoopFrame( void ) {
	const int self = coopSelf;
	const int due = Min( com_ticNumber - coopLatched, 4 );
	int elapsed = due;
	int run, ran;

	coopLatched = lastGameTic = com_ticNumber;

	if ( !coopSpoken ) {
		CoopSpeak();
	}
	CoopListen();
	if ( coopLate ) {
		usercmdGen->GetDirectUsercmd();
		if ( coopStateSize && coopStateDone >= coopStateSize ) {
			CoopTakeState();
		}
		return;
	}
	if ( !coopStarted ) {
		usercmdGen->GetDirectUsercmd();
		if ( coopSpoken && coopHeard == ( 1u << coopPlayers ) - 1 ) {
			CoopStart();
		}
		return;
	}
	if ( mapSpawned && coopParted && coopVersus && !coopJoinWait && linkMessage.IsEmpty() ) {
		usercmdGen->GetDirectUsercmd();
		coopStalled++;
		if ( self == 0 ) {
			CoopAgain();
		}
		return;
	}
	if ( mapSpawned ) {
		CoopAdmit();
	}
	if ( mapSpawned && ( coopParted || coopStateSize || coopJoinWait ) ) {
		usercmdGen->GetDirectUsercmd();
		coopStalled++;
		if ( self == 0 ) {
			if ( coopJoinWait && coopJoin >= 0 && !coopStateSize ) {
				if ( !( coopHeard & ( 1u << coopJoin ) ) ) {
					return;
				}
				CoopJoinTell();
				if ( coopVersus ) {
					CoopAgain();
					return;
				}
			}
			CoopSendState();
		} else if ( coopStateSize && coopStateDone >= coopStateSize ) {
			CoopTakeState();
		}
		return;
	}
	if ( !mapSpawned || guiActive ) {
		// the menu's mouse; the player gives no commands
		usercmdGen->GetDirectUsercmd();
		if ( !mapSpawned ) {
			return;
		}
		elapsed = 0;
	}

	// commands for the tics that have come due
	for ( ; elapsed > 0 && coopMade < coopTic + B3PACE_AHEAD * USERCMD_HZ / 60; elapsed-- ) {
		byte buffer[ 32 ];
		idBitMsg msg;
		usercmd_t cmd;

		if ( !b3pace_make( &coopPace, coopMade ) ) {
			continue;
		}
		if ( coopImpulse ) {
			usercmdGen->MakeImpulse( coopImpulse );
			coopImpulse = 0;
		}
		cmd = usercmdGen->GetDirectUsercmd();
		msg.Init( buffer, sizeof( buffer ) );
		msg.WriteByte( COOP_MSG_COMMAND );
		msg.WriteByte( coopEpoch );
		msg.WriteInt( coopMade );
		msg.WriteByte( cmd.buttons );
		msg.WriteByte( cmd.flags );
		msg.WriteChar( cmd.impulse );
		msg.WriteChar( cmd.forwardmove );
		msg.WriteChar( cmd.rightmove );
		msg.WriteChar( cmd.upmove );
		msg.WriteShort( cmd.angles[ 0 ] );
		msg.WriteShort( cmd.angles[ 1 ] );
		msg.WriteShort( cmd.angles[ 2 ] );
		msg.WriteShort( cmd.mx );
		msg.WriteShort( cmd.my );
		for ( int i = 0; i < coopPlayers; i++ ) {
			msg.WriteChar( i == self ? 0 : idMath::ClampInt( -128, 127, coopMade + 1 - coopTaken[ i ] ) );
		}
		if ( !b3link_send( B3LINK_CHANNEL_SYNC, msg.GetData(), msg.GetSize() ) ) {
			break;
		}
		cmd.gameFrame = cmd.gameTime = cmd.duplicateCount = cmd.sequence = 0;
		coopCmds[ self ][ coopMade % COOP_WINDOW ] = cmd;
		coopMade++;
	}

	run = b3pace_run( &coopPace, due, CoopReady() - coopTic );
	for ( ran = 0; ran < run; ran++ ) {
		if ( coopTic == 0 && coopScores.GetNumKeyVals() ) {
			game->SetMatchScores( coopScores );
			coopScores.Clear();
		}
		if ( coopJoin >= 0 ) {
			game->CoopJoin( coopJoin, coopUserInfo[ coopJoin ] );
			coopJoin = -1;
		}
		for ( int i = 0; i < coopPlayers; i++ ) {
			if ( coopLeaves[ i ] <= coopTic && !coopLeft[ i ] ) {
				coopLeft[ i ] = true;
				game->ServerClientDisconnect( i );
			}
		}
		RunGameTic();
		if ( mapSpawned && coopTic % COOP_HASH_TICS == 0 ) {
			byte buffer[ 16 ];
			idBitMsg msg;
			const unsigned int hash = game->CoopStateHash();

			msg.Init( buffer, sizeof( buffer ) );
			msg.WriteByte( COOP_MSG_HASH );
			msg.WriteByte( coopEpoch );
			msg.WriteInt( coopTic );
			msg.WriteInt( (int)hash );
			b3link_send( B3LINK_CHANNEL_SYNC, msg.GetData(), msg.GetSize() );
			CoopCompare( self, coopTic, hash );
		}
		coopTic++;
		if ( !mapSpawned || MapLoadInProgress() || syncNextGameFrame ) {
			syncNextGameFrame = false;
			ran++;
			break;
		}
	}
	coopStalled = ran || ( !due && coopStalled == 0 ) ? 0 : coopStalled + 1;
}

/*
=================
idSessionLocal::CoopDrawWaiting

On top of the game, once it has stood still long enough to be noticed
=================
*/
void idSessionLocal::CoopDrawWaiting( void ) {
	const idStr text = coopJoinWait ? "ANOTHER PLAYER COMES IN" : CoopLeft() > 2 ? "WAITING FOR THE OTHER PLAYERS" : "WAITING FOR THE OTHER PLAYER";

	if ( coopStalled < 20 || guiActive ) {
		return;
	}
	renderSystem->SetColor4( 0.05f, 0.08f, 0.11f, 0.8f );
	renderSystem->DrawStretchPic( 160, 214, 320, 30, 0, 0, 1, 1, whiteMaterial );
	renderSystem->DrawSmallStringExt( 320 - text.Length() * SMALLCHAR_WIDTH / 2, 221, text, colorWhite, true, declManager->FindMaterial( "textures/bigchars" ) );
}
