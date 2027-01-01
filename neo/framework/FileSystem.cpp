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

#ifdef WIN32
#include <io.h>	// for _read
#else
	#include <sys/types.h>
	#include <sys/stat.h>
	#include <unistd.h>
#endif

#include <streams/file_stream.h>
#include <libretro.h>
// before the idlib headers, for the reason File.cpp gives: retro_atomic.h
// reaches <atomic>, and Str.h's strcmp macros break libc++'s <cstring>
#include <retro_atomic.h>
#ifdef HAVE_THREADS
#include <retro_spsc.h>
#include <rthreads/retro_eventcount.h>
#endif

#include "sys/platform.h"


#include "idlib/hashing/MD4.h"
#include "framework/Licensee.h"
#include "framework/rzip.h"
#include "framework/bgread.h"
#include "framework/workpool.h"
#include "framework/EventLoop.h"
#include "framework/DeclEntityDef.h"
#include "framework/DeclManager.h"

#include "framework/rzip.h"
#include "framework/FileSystem.h"

/*
=============================================================================

DOOM FILESYSTEM

All of Doom's data access is through a hierarchical file system, but the contents of
the file system can be transparently merged from several sources.

A "relativePath" is a reference to game file data, which must include a terminating zero.
"..", "\\", and ":" are explicitly illegal in qpaths to prevent any references
outside the Doom directory system.

The "base path" is the path to the directory holding all the game directories and
usually the executable. It defaults to the current directory, but can be overridden
with "+set fs_basepath c:\doom" on the command line. The base path cannot be modified
at all after startup.

The "save path" is the path to the directory where game files will be saved. It defaults
to the base path, but can be overridden with a "+set fs_savepath c:\doom" on the
command line. Any files that are created during the game (demos, screenshots, etc.) will
be created reletive to the save path.

The "cd path" is the path to an alternate hierarchy that will be searched if a file
is not located in the base path. A user can do a partial install that copies some
data to a base path created on their hard drive and leave the rest on the cd. It defaults
to the current directory, but it can be overridden with "+set fs_cdpath g:\doom" on the
command line.

The "dev path" is the path to an alternate hierarchy where the editors and tools used
during development (Radiant, AF editor, dmap, runAAS) will write files to. It defaults to
the cd path, but can be overridden with a "+set fs_devpath c:\doom" on the command line.

If a user runs the game directly from a CD, the base path would be on the CD. This
should still function correctly, but all file writes will fail (harmlessly).

The "base game" is the directory under the paths where data comes from by default, and
can be either "base" or "demo".

The "current game" may be the same as the base game, or it may be the name of another
directory under the paths that should be searched for files before looking in the base
game. The game directory is set with "+set fs_game myaddon" on the command line. This is
the basis for addons.

No other directories outside of the base game and current game will ever be referenced by
filesystem functions.

To save disk space and speed up file loading, directory trees can be collapsed into zip
files. The files use a ".pk4" extension to prevent users from unzipping them accidentally,
but otherwise they are simply normal zip files. A game directory can have multiple zip
files of the form "pak0.pk4", "pak1.pk4", etc. Zip files are searched in decending order
from the highest number to the lowest, and will always take precedence over the filesystem.
This allows a pk4 distributed as a patch to override all existing data.

Because we will have updated executables freely available online, there is no point to
trying to restrict demo / oem versions of the game with code changes. Demo / oem versions
should be exactly the same executables as release versions, but with different data that
automatically restricts where game media can come from to prevent add-ons from working.

After the paths are initialized, Doom will look for the product.txt file. If not found
and verified, the game will run in restricted mode. In restricted mode, only files
contained in demo/pak0.pk4 will be available for loading, and only if the zip header is
verified to not have been modified. A single exception is made for DoomConfig.cfg. Files
can still be written out in restricted mode, so screenshots and demos are allowed.
Restricted mode can be tested by setting "+set fs_restrict 1" on the command line, even
if there is a valid product.txt under the basepath or cdpath.

If the "fs_copyfiles" cvar is set to 1, then every time a file is sourced from the cd
path, it will be copied over to the save path. This is a development aid to help build
test releases and to copy working sets of files.

If the "fs_copyfiles" cvar is set to 2, any file found in fs_cdpath that is newer than
it's fs_savepath version will be copied to fs_savepath (in addition to the fs_copyfiles 1
behaviour).

If the "fs_copyfiles" cvar is set to 3, files from both basepath and cdpath will be copied
over to the save path. This is useful when copying working sets of files mainly from base
path with an additional cd path (which can be a slower network drive for instance).

If the "fs_copyfiles" cvar is set to 4, files that exist in the cd path but NOT the base path
will be copied to the save path

NOTE: fs_copyfiles and case sensitivity. On fs_caseSensitiveOS 0 filesystems ( win32 ), the
copied files may change casing when copied over.

The relative path "sound/newstuff/test.wav" would be searched for in the following places:

for save path, dev path, base path, cd path:
	for current game, base game:
		search directory
		search zip files

downloaded files, to be written to save path + current game's directory

The filesystem can be safely shutdown and reinitialized with different
basedir / cddir / game combinations, but all other subsystems that rely on it
(sound, video) must also be forced to restart.


"fs_caseSensitiveOS":
This cvar is set on operating systems that use case sensitive filesystems (Linux and OSX)
It is a common situation to have the media reference filenames, whereas the file on disc
only matches in a case-insensitive way. When "fs_caseSensitiveOS" is set, the filesystem
will always do a case insensitive search.
IMPORTANT: This only applies to files, and not to directories. There is no case-insensitive
matching of directories. All directory names should be lowercase, when "com_developer" is 1,
the filesystem will warn when it catches bad directory situations (regardless of the
"fs_caseSensitiveOS" setting)
When bad casing in directories happen and "fs_caseSensitiveOS" is set, BuildOSPath will
attempt to correct the situation by forcing the path to lowercase. This assumes the media
is stored all lowercase.

"additional mod path search":
fs_game_base can be used to set an additional search path
in search order, fs_game, fs_game_base, BASEGAME
for instance to base a mod of D3 + D3XP assets, fs_game mymod, fs_game_base d3xp

=============================================================================
*/



// define to fix special-cases for GetPackStatus so that files that shipped in
// the wrong place for Doom 3 don't break pure servers.
#define DOOM3_PURE_SPECIAL_CASES

typedef bool (*pureExclusionFunc_t)( const struct pureExclusion_s &excl, int l, const idStr &name );

typedef struct pureExclusion_s {
	int					nameLen;
	int					extLen;
	const char *		name;
	const char *		ext;
	pureExclusionFunc_t	func;
} pureExclusion_t;

bool excludeExtension( const pureExclusion_t &excl, int l, const idStr &name ) {
	if ( l > excl.extLen && !idStr::Icmp( name.c_str() + l - excl.extLen, excl.ext ) ) {
		return true;
	}
	return false;
}

bool excludePathPrefixAndExtension( const pureExclusion_t &excl, int l, const idStr &name ) {
	if ( l > excl.nameLen && !idStr::Icmp( name.c_str() + l - excl.extLen, excl.ext ) && !name.IcmpPrefixPath( excl.name ) ) {
		return true;
	}
	return false;
}

bool excludeFullName( const pureExclusion_t &excl, int l, const idStr &name ) {
	if ( l == excl.nameLen && !name.Icmp( excl.name ) ) {
		return true;
	}
	return false;
}

static pureExclusion_t pureExclusions[] = {
	{ 0,	0,	NULL,											"/",		excludeExtension },
	{ 0,	0,	NULL,											"\\",		excludeExtension },
	{ 0,	0,	NULL,											".pda",		excludeExtension },
	{ 0,	0,	NULL,											".gui",		excludeExtension },
	{ 0,	0,	NULL,											".pd",		excludeExtension },
	{ 0,	0,	NULL,											".lang",	excludeExtension },
	{ 0,	0,	"sound/VO",										".ogg",		excludePathPrefixAndExtension },
	{ 0,	0,	"sound/VO",										".wav",		excludePathPrefixAndExtension },
#if	defined DOOM3_PURE_SPECIAL_CASES
	// add any special-case files or paths for pure servers here
	{ 0,	0,	"sound/ed/marscity/vo_intro_cutscene.ogg",		NULL,		excludeFullName },
	{ 0,	0,	"sound/weapons/soulcube/energize_01.ogg",		NULL,		excludeFullName },
	{ 0,	0,	"sound/xian/creepy/vocal_fx",					".ogg",		excludePathPrefixAndExtension },
	{ 0,	0,	"sound/xian/creepy/vocal_fx",					".wav",		excludePathPrefixAndExtension },
	{ 0,	0,	"sound/feedback",								".ogg",		excludePathPrefixAndExtension },
	{ 0,	0,	"sound/feedback",								".wav",		excludePathPrefixAndExtension },
	{ 0,	0,	"guis/assets/mainmenu/chnote.tga",				NULL,		excludeFullName },
	{ 0,	0,	"sound/levels/alphalabs2/uac_better_place.ogg",	NULL,		excludeFullName },
	{ 0,	0,	"textures/bigchars.tga",						NULL,		excludeFullName },
	{ 0,	0,	"dds/textures/bigchars.dds",					NULL,		excludeFullName },
	{ 0,	0,	"fonts",										".tga",		excludePathPrefixAndExtension },
	{ 0,	0,	"dds/fonts",									".dds",		excludePathPrefixAndExtension },
	{ 0,	0,	"default.cfg",									NULL,		excludeFullName },
	// russian zpak001.pk4
	{ 0,	0,  "fonts",										".dat",		excludePathPrefixAndExtension },
	{ 0,	0,	"guis/temp.guied",								NULL,		excludeFullName },
#endif
	{ 0,	0,	NULL,											NULL,		NULL }
};

// ensures that lengths for pure exclusions are correct
class idInitExclusions {
public:
	idInitExclusions() {
		for ( int i = 0; pureExclusions[i].func != NULL; i++ ) {
			if ( pureExclusions[i].name ) {
				pureExclusions[i].nameLen = idStr::Length( pureExclusions[i].name );
			}
			if ( pureExclusions[i].ext ) {
				pureExclusions[i].extLen = idStr::Length( pureExclusions[i].ext );
			}
		}
	}
};

static idInitExclusions	initExclusions;

#define MAX_ZIPPED_FILE_NAME	2048
#define FILE_HASH_SIZE			1024

typedef struct fileInPack_s {
	idStr    name; // name of the file
	uint64_t pos;  // file info position in zip
	struct fileInPack_s * next;						// next file in the hash
} fileInPack_t;

typedef enum {
	PURE_UNKNOWN = 0, // need to run the pak through GetPackStatus
	PURE_NEUTRAL,	  // neutral regarding pureness. gets in the pure list if referenced
	PURE_ALWAYS,	  // always referenced - for pak* named files, unless NEVER
	PURE_NEVER	  // VO paks. may be referenced, won't be in the pure lists
} pureStatus_t;

typedef struct {
	idList<int>			depends;
	idList<idDict *>	mapDecls;
} addonInfo_t;

typedef struct {
	idStr				pakFilename;				// c:\doom\base\pak0.pk4
	rzip_t *			handle;
	int					checksum;
	int					numfiles;
	int					length;
	bool				referenced;
	bool				addon;						// this is an addon pack - addon_search tells if it's 'active'
	bool				addon_search;				// is in the search list
	addonInfo_t			*addon_info;
	pureStatus_t		pureStatus;
	bool				isNew;						// for downloaded paks
	fileInPack_t		*hashTable[FILE_HASH_SIZE];
	fileInPack_t		*buildBuffer;
} pack_t;

typedef struct {
	idStr				path;						// c:\doom
	idStr				gamedir;					// base
} directory_t;

typedef struct searchpath_s {
	pack_t *			pack;						// only one of pack / dir will be non NULL
	directory_t *		dir;
	struct searchpath_s *next;
} searchpath_t;

// search flags when opening a file
#define FSFLAG_SEARCH_DIRS		( 1 << 0 )
#define FSFLAG_SEARCH_PAKS		( 1 << 1 )
#define FSFLAG_PURE_NOREF		( 1 << 2 )
#define FSFLAG_SEARCH_ADDONS	( 1 << 4 )

// Listings kept for the case-correction probe path.  Stock Doom 3 kept six,
// enough for three search paths times .jpg and .tga, and searched them
// linearly.  A level load probes across the whole tree - textures, models,
// sound, guis, each with their own subdirectories - so six thrashes and every
// eviction costs another directory scan.  The ring is indexed by directory
// name, so a larger one is no slower to search.
#define MAX_CACHED_DIRS 256

// how many OSes to handle game paks for ( we don't have to know them precisely )
#define BINARY_CONFIG "binary.conf"
#define ADDON_CONFIG "addon.conf"

class idDEntry : public idStrList {
public:
						idDEntry() {}
	virtual				~idDEntry() {}

	bool				Matches( const char *directory, const char *extension ) const;
	void				Init( const char *directory, const char *extension, const idStrList &list );
	void				Clear( void );

	// Index of this listing's entries by lowercased name.  A case-insensitive
	// lookup is what the case-correction path in OpenOSFile wants, and doing
	// it by hash keeps a probe O(1) instead of walking every name in the
	// directory and building a path string for each one.
	int					FindName( const char *name ) const;

private:
	idStr				directory;
	idStr				extension;
	idHashIndex			nameHash;
};

class idFileSystemLocal : public idFileSystem {
public:
							idFileSystemLocal( void );

	virtual void			Init( void );
	virtual void			StartBackgroundDownloadThread( void );
	virtual void			Restart( void );
	virtual void			Shutdown( bool reloading );
	virtual const void *	GetFileView( const char *relativePath, int *len, ID_TIME_T *timestamp = NULL );
	virtual void			ReleaseFileView( const void *data );
	virtual bool			IsInitialized( void ) const;
	virtual bool			PerformingCopyFiles( void ) const;
	virtual idModList *		ListMods( void );
	virtual void			FreeModList( idModList *modList );
	virtual idFileList *	ListFiles( const char *relativePath, const char *extension, bool sort = false, bool fullRelativePath = false, const char* gamedir = NULL );
	virtual idFileList *	ListFilesTree( const char *relativePath, const char *extension, bool sort = false, const char* gamedir = NULL );
	virtual void			FreeFileList( idFileList *fileList );
	virtual const char *	OSPathToRelativePath( const char *OSPath );
	virtual const char *	RelativePathToOSPath( const char *relativePath, const char *basePath );
	virtual const char *	BuildOSPath( const char *base, const char *game, const char *relativePath );
	virtual void			CreateOSPath( const char *OSPath );
	virtual bool			FileIsInPAK( const char *relativePath );
	virtual void			UpdatePureServerChecksums( void );
	virtual fsPureReply_t	SetPureServerChecksums( const int pureChecksums[ MAX_PURE_PAKS ], int missingChecksums[ MAX_PURE_PAKS ] );
	virtual void			GetPureServerChecksums( int checksums[ MAX_PURE_PAKS ] );
	virtual void			SetRestartChecksums( const int pureChecksums[ MAX_PURE_PAKS ] );
	virtual	void			ClearPureChecksums( void );
	virtual int				ReadFile( const char *relativePath, void **buffer, ID_TIME_T *timestamp );
	virtual void			FreeFile( void *buffer );
	virtual int				WriteFile( const char *relativePath, const void *buffer, int size, const char *basePath = "fs_savepath" );
	virtual void			RemoveFile( const char *relativePath );
	virtual idFile *		OpenFileReadFlags( const char *relativePath, int searchFlags, pack_t **foundInPak = NULL, bool allowCopyFiles = true, const char* gamedir = NULL );
	virtual idFile *		OpenFileRead( const char *relativePath, bool allowCopyFiles = true, const char* gamedir = NULL );
	virtual idFile *		OpenFileWrite( const char *relativePath, const char *basePath = "fs_savepath" );
	virtual idFile *		OpenFileAppend( const char *relativePath, bool sync = false, const char *basePath = "fs_basepath"   );
	virtual idFile *		OpenFileByMode( const char *relativePath, fsMode_t mode );
	virtual idFile *		OpenExplicitFileRead( const char *OSPath );
	virtual idFile *		OpenExplicitFileWrite( const char *OSPath );
	virtual void			CloseFile( idFile *f );
	virtual void			BackgroundDownload( backgroundDownload_t *bgl );
	virtual bool			BackgroundDownloadAvailable( void );
	virtual void			CompleteBackgroundDownloads( void );
	virtual void			OrphanBackgroundDownload( backgroundDownload_t *bgl );
	virtual bool			WriteFileInBackground( const char *relativePath, void *buffer, int size, const char *basePath = "fs_savepath" );
	virtual bool			PrefetchFile( const char *relativePath );
	virtual void *			TakePrefetch( const char *relativePath, int *len, ID_TIME_T *timestamp );
	virtual void			ClearPrefetches( void );
	virtual int				LocatePakFile( const char *relativePath, struct rzip_s **pak, int *index );
	virtual int				GetPrefetchHits( void ) { return prefetchHits; }
	virtual void			ResetReadCount( void ) { readCount = 0; }
	virtual void			AddToReadCount( int c ) { readCount += c; }
	virtual int				GetReadCount( void ) { return readCount; }
	virtual void			GetIOStats( int &probeMisses, int &pakOpens, int &viewHits, int &probesFromCache ) {
		probeMisses = ioProbeMisses; pakOpens = ioPakOpens; viewHits = ioViewHits;
		probesFromCache = ioProbesFromCache;
	}
	virtual void			ResetIOStats( void ) { ioProbeMisses = ioPakOpens = ioViewHits = ioProbesFromCache = 0; }
	virtual void			FindDLL( const char *basename, char dllPath[ MAX_OSPATH ] );
	virtual void			ClearDirCache( void );
	virtual bool			HasD3XP( void );
	virtual bool			RunningD3XP( void );
	virtual void			CopyFile( const char *fromOSPath, const char *toOSPath );
	virtual int				ValidateDownloadPakForChecksum( int checksum, char path[ MAX_STRING_CHARS ] );
	virtual idFile *		MakeTemporaryFile( void );
	virtual int				AddZipFile( const char *path );
	virtual findFile_t		FindFile( const char *path, bool scheduleAddons );
	virtual int				GetNumMaps();
	virtual const idDict *	GetMapDecl( int i );
	virtual void			FindMapScreenshot( const char *path, char *buf, int len );
	virtual bool			FilenameCompare( const char *s1, const char *s2 ) const;

	static void				Dir_f( const idCmdArgs &args );
	static void				DirTree_f( const idCmdArgs &args );
	static void				Path_f( const idCmdArgs &args );
	static void				TouchFile_f( const idCmdArgs &args );
	static void				TouchFileList_f( const idCmdArgs &args );

private:
	friend void				BackgroundDownloadThread( void *parm );

	searchpath_t *			searchPaths;
	int						readCount;			// total bytes read
	int						ioProbeMisses;		// failed OS-path open attempts
	int						ioPakOpens;			// pak entries opened
	int						ioViewHits;			// zero-copy borrows handed out
	int						ioProbesFromCache;	// probes answered from a cached listing, no syscall
	int						loadCount;			// total files read
	int						loadStack;			// total files in memory
	int						viewsOutstanding;	// GetFileView borrows not yet released
	idStr					gameFolder;			// this will be a single name without separators

	searchpath_t			*addonPaks;			// not loaded up, but we saw them

	idDict					mapDict;			// for GetMapDecl

	static idCVar			fs_debug;
	static idCVar			fs_restrict;
	static idCVar			fs_copyfiles;
	static idCVar			fs_basepath;
	static idCVar			fs_configpath;
	static idCVar			fs_savepath;
	static idCVar			fs_cdpath;
	static idCVar			fs_devpath;
	static idCVar			fs_game;
	static idCVar			fs_game_base;
	static idCVar			fs_gamedirname;
#if defined(BOOM3_VR)
	static idCVar			fs_vr;
#endif
	static idCVar			fs_caseSensitiveOS;
	static idCVar			fs_searchAddons;
	// DG: additional directory to search for game DLLs
	static idCVar			fs_gameDllPath;

	// Background reads. A request is the caller's backgroundDownload_t,
	// handed to the reader thread by pointer over one single-producer/
	// single-consumer ring and handed back over another, so nothing in it
	// is ever touched by both threads at once and there is no lock. The
	// reader parks on an eventcount; the main thread never waits for it.
	enum { MAX_BACKGROUND_READS = 32 };		// in flight; a power of two

	// What crosses the rings. The main thread resolves the file to the
	// handle the read needs, so the reader touches nothing of the engine's:
	// a pak entry's handle is its own inflate stream over the pak, and an
	// OS file's is its own descriptor.
	struct backgroundRead_t {
		backgroundDownload_t *	bgl;
		RFILE *					osFile;		// one of these two
		rzip_file_t *			zipFile;
		retro_atomic_int_t *	cancel;		// optional: nonzero means skip the read
		int *					result;		// optional: where the main thread wants bytes
		int						bytes;		// read so far; set by whoever did the read
		int						write;		// the other direction: bgl's buffer into osFile
	};
	// a write in flight: its record, its buffer, the main thread's to
	// close and free when the thread hands it back
	enum { MAX_BACKGROUND_WRITES = 8 };
	struct backgroundWrite_t {
		backgroundDownload_t	bgl;
		void *					buffer;
	};
	backgroundWrite_t		backgroundWrites[MAX_BACKGROUND_WRITES];
	static void				BackgroundRead( backgroundRead_t &r, retro_atomic_int_t *stop );
	void					BackgroundReadDone( const backgroundRead_t &r );
	bool					QueueBackgroundRead( backgroundDownload_t *bgl, retro_atomic_int_t *cancel, int *result, bool write = false );
	void					StopBackgroundDownloadThread( void );

	// Prefetch: whole files being read in the background ahead of the
	// ReadFile that will ask for them. ReadFile takes the buffer over if
	// the read is back, so a hit costs this thread no open, no read and no
	// copy; if it is not back, this thread reads the file as it always
	// did and tells the reader not to bother.
	struct prefetch_t {
		char					name[256];			// empty: free, or given up on
		int						hash;
		idFile *				f;					// NULL: slot free
		backgroundDownload_t	bgl;
		ID_TIME_T				timestamp;
		int						bytes;				// read, once completed
		retro_atomic_int_t		cancel;				// this thread sets, the reader reads
	};
	enum { MAX_PREFETCH = 16, MAX_PREFETCH_BYTES = 32 * 1024 * 1024 };
	prefetch_t				prefetches[MAX_PREFETCH];
	int						prefetchCount;			// slots in use
	int						prefetchAbandoned;		// given up on, not yet freed
	int						prefetchBytes;
	int						prefetchHits;
	// LocatePakFile's: while on, a pak entry that is found is put down here
	// instead of opened
	bool					locateOnly;
	rzip_t *				locatedPak;
	int						locatedIndex;

	prefetch_t *			FindPrefetch( const char *relativePath );
	void					FreePrefetch( prefetch_t &p );
	void					ReclaimPrefetches( void );
#ifdef HAVE_THREADS
	retro_spsc_t			backgroundRequests;		// main -> reader
	retro_spsc_t			backgroundResults;		// reader -> main
	retro_eventcount_t		backgroundWake;			// reader parks here
#endif
	retro_atomic_int_t		backgroundThread_exit;	// main sets, reader reads
	int						backgroundInFlight;		// main thread only
	backgroundDownload_t *	orphans[MAX_BACKGROUND_READS];	// given up while in flight
	int						orphanCount;
	void					ReapOrphans( bool all );
	bool					backgroundReady;		// rings and eventcount exist
	xthreadInfo				backgroundThread;

	idList<pack_t *>		serverPaks;
	bool					loadedFileFromDir;		// set to true once a file was loaded from a directory - can't switch to pure anymore
	idList<int>				restartChecksums;		// used during a restart to set things in right order
	idList<int>				addonChecksums;			// list of checksums that should go to the search list directly ( for restarts )

	idDEntry				dir_cache[ MAX_CACHED_DIRS ]; // fifo
	int						dir_cache_index;
	int						dir_cache_count;
	idHashIndex				dir_cache_hash;	// directory name -> slot in dir_cache
	int						dir_cache_key[ MAX_CACHED_DIRS ];	// key each slot is filed under, to unfile it on reuse

	int						d3xp;	// 0: didn't check, -1: not installed, 1: installed

private:
	void					ReplaceSeparators( idStr &path, char sep = PATHSEPERATOR_CHAR );
	int						HashFileName( const char *fname ) const;
	int						ListOSFiles( const char *directory, const char *extension, idStrList &list );
	const idDEntry *		FindCachedDir( const char *directory, const char *extension ) const;
	const idDEntry *		ListOSFilesCached( const char *directory, const char *extension );
	RFILE *					OpenOSFile( const char *name, const char *mode, idStr *caseSensitiveName = NULL );
	RFILE *					OpenOSFileCorrectName( idStr &path, const char *mode );
	int						DirectFileLength( RFILE *o );
	int						AddUnique( const char *name, idStrList &list, idHashIndex &hashIndex ) const;
	void					GetExtensionList( const char *extension, idStrList &extensionList ) const;
	int						GetFileList( const char *relativePath, const idStrList &extensions, idStrList &list, idHashIndex &hashIndex, bool fullRelativePath, const char* gamedir = NULL );

	int						GetFileListTree( const char *relativePath, const idStrList &extensions, idStrList &list, idHashIndex &hashIndex, const char* gamedir = NULL );
	pack_t *				LoadZipFile( const char *zipfile );
	void					AddGameDirectory( const char *path, const char *dir );
	void					SetupGameDirectories( const char *gameName );
	void					DropOtherGame( searchpath_t *below );
	void					ClosePack( pack_t *pack );
	void					Startup( void );
							// some files can be obtained from directories without compromising si_pure
	bool					FileAllowedFromDir( const char *path );
							// searches all the paks, no pure check
	pack_t *				GetPackForChecksum( int checksum, bool searchAddons = false );
							// searches all the paks, no pure check
	pack_t *				FindPakForFileChecksum( const char *relativePath, int fileChecksum, bool bReference );
	idFile_InZip *			ReadFileFromZip( pack_t *pak, fileInPack_t *pakFile, const char *relativePath );
	int						GetFileChecksum( idFile *file );
	pureStatus_t			GetPackStatus( pack_t *pak );
	addonInfo_t *			ParseAddonDef( const char *buf, const int len );
	void					FollowAddonDependencies( pack_t *pak );

};

idCVar	idFileSystemLocal::fs_restrict( "fs_restrict", "", CVAR_SYSTEM | CVAR_INIT | CVAR_BOOL, "" );
idCVar	idFileSystemLocal::fs_debug( "fs_debug", "0", CVAR_SYSTEM | CVAR_INTEGER, "", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar	idFileSystemLocal::fs_copyfiles( "fs_copyfiles", "0", CVAR_SYSTEM | CVAR_INIT | CVAR_INTEGER, "", 0, 4, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar	idFileSystemLocal::fs_basepath( "fs_basepath", "", CVAR_SYSTEM | CVAR_INIT, "" );
idCVar	idFileSystemLocal::fs_configpath( "fs_configpath", "", CVAR_SYSTEM | CVAR_INIT, "" );
idCVar	idFileSystemLocal::fs_savepath( "fs_savepath", "", CVAR_SYSTEM | CVAR_INIT, "" );
idCVar	idFileSystemLocal::fs_cdpath( "fs_cdpath", "", CVAR_SYSTEM | CVAR_INIT, "" );
idCVar	idFileSystemLocal::fs_devpath( "fs_devpath", "", CVAR_SYSTEM | CVAR_INIT, "" );
idCVar	idFileSystemLocal::fs_game( "fs_game", "", CVAR_SYSTEM | CVAR_INIT | CVAR_SERVERINFO, "mod path" );
idCVar  idFileSystemLocal::fs_gamedirname( "fs_gamedirname", "", CVAR_SYSTEM | CVAR_INIT, "name of the directory holding the game data when it is not \"base\"" );
#if defined(BOOM3_VR)
idCVar  idFileSystemLocal::fs_vr( "fs_vr", "0", CVAR_SYSTEM | CVAR_INIT | CVAR_BOOL, "mount the VR replacement packs: base_vr over base, d3xp_vr over d3xp" );
#endif
idCVar  idFileSystemLocal::fs_game_base( "fs_game_base", "", CVAR_SYSTEM | CVAR_INIT | CVAR_SERVERINFO, "alternate mod path, searched after the main fs_game path, before the basedir" );
#if defined(__AROS__) || defined(WIN32)
idCVar	idFileSystemLocal::fs_caseSensitiveOS( "fs_caseSensitiveOS", "0", CVAR_SYSTEM | CVAR_BOOL, "" );
#else
idCVar	idFileSystemLocal::fs_caseSensitiveOS( "fs_caseSensitiveOS", "1", CVAR_SYSTEM | CVAR_BOOL, "" );
#endif
idCVar	idFileSystemLocal::fs_searchAddons( "fs_searchAddons", "0", CVAR_SYSTEM | CVAR_BOOL, "search all addon pk4s ( disables addon functionality )" );

idCVar idFileSystemLocal::fs_gameDllPath( "fs_gameDllPath", "", CVAR_SYSTEM | CVAR_INIT, "additional directory to search the game .dll (.so/.dylib/...) in; searched before all other places (if set)" );

idFileSystemLocal	fileSystemLocal;
idFileSystem *		fileSystem = &fileSystemLocal;

/*
================
idFileSystemLocal::idFileSystemLocal
================
*/
idFileSystemLocal::idFileSystemLocal( void ) {
	searchPaths = NULL;
	readCount = 0;
	locateOnly = false;
	locatedPak = NULL;
	locatedIndex = 0;
	ioProbeMisses = ioPakOpens = ioViewHits = ioProbesFromCache = 0;
	loadCount = 0;
	loadStack = 0;
	dir_cache_index = 0;
	dir_cache_count = 0;
	d3xp = 0;
	loadedFileFromDir = false;
	memset( &backgroundThread, 0, sizeof( backgroundThread ) );
	retro_atomic_int_init( &backgroundThread_exit, 0 );
	backgroundInFlight = 0;
	orphanCount = 0;
	for ( int w = 0; w < MAX_BACKGROUND_WRITES; w++ ) {
		backgroundWrites[w].buffer = NULL;
		backgroundWrites[w].bgl.f = NULL;
	}
	backgroundReady = false;
	prefetchCount = 0;
	prefetchAbandoned = 0;
	prefetchBytes = 0;
	prefetchHits = 0;
	for ( int i = 0; i < MAX_PREFETCH; i++ ) {
		prefetches[ i ].name[ 0 ] = 0;
		prefetches[ i ].f = NULL;
		retro_atomic_int_init( &prefetches[ i ].cancel, 0 );
	}
	addonPaks = NULL;
}

/*
================
idFileSystemLocal::HashFileName

return a hash value for the filename
================
*/
int idFileSystemLocal::HashFileName( const char *fname ) const {
	int		i;
	int		hash;
	char	letter;

	hash = 0;
	i = 0;
	while( fname[i] != '\0' ) {
		letter = idStr::ToLower( fname[i] );
		if ( letter == '.' ) {
			break;				// don't include extension
		}
		if ( letter == '\\' ) {
			letter = '/';		// damn path names
		}
		hash += (int)(letter) * (i+119);
		i++;
	}
	hash &= (FILE_HASH_SIZE-1);
	return hash;
}

/*
===========
idFileSystemLocal::FilenameCompare

Ignore case and separator char distinctions

RETURNS false WHEN EQUAL THIS IS SO STUPID IT HURTS!
===========
*/
bool idFileSystemLocal::FilenameCompare( const char *s1, const char *s2 ) const {
	int		c1, c2;

	do {
		c1 = *s1++;
		c2 = *s2++;

		if ( c1 >= 'a' && c1 <= 'z' ) {
			c1 -= ('a' - 'A');
		}
		if ( c2 >= 'a' && c2 <= 'z' ) {
			c2 -= ('a' - 'A');
		}

		if ( c1 == '\\' || c1 == ':' ) {
			c1 = '/';
		}
		if ( c2 == '\\' || c2 == ':' ) {
			c2 = '/';
		}

		if ( c1 != c2 ) {
			return true;		// strings not equal
		}
	} while( c1 );

	return false;		// strings are equal
}

/*
================
FS_VfsModeFromString

Translate an fopen-style mode string ("rb", "wb", "ab", "r+b", ...) to
libretro-common VFS access flags.
================
*/
static unsigned FS_VfsModeFromString( const char *mode ) {
	bool r = strchr( mode, 'r' ) != NULL;
	bool w = strchr( mode, 'w' ) != NULL;
	bool a = strchr( mode, 'a' ) != NULL;
	bool plus = strchr( mode, '+' ) != NULL;

	unsigned flags = 0;
	if ( a ) {
		// append: write, keep existing content
		flags = RETRO_VFS_FILE_ACCESS_WRITE | RETRO_VFS_FILE_ACCESS_UPDATE_EXISTING;
		if ( plus ) flags |= RETRO_VFS_FILE_ACCESS_READ;
	} else if ( w ) {
		// truncate/create for writing
		flags = RETRO_VFS_FILE_ACCESS_WRITE;
		if ( plus ) flags |= RETRO_VFS_FILE_ACCESS_READ;
	} else {
		// read (default)
		flags = RETRO_VFS_FILE_ACCESS_READ;
		if ( plus ) flags |= RETRO_VFS_FILE_ACCESS_WRITE | RETRO_VFS_FILE_ACCESS_UPDATE_EXISTING;
	}
	(void)r;
	return flags;
}

/*
================
FS_IsRegularFile

Some systems will let you open a directory, so what came back has to be
checked.  A path the OS will not stat at all is left to the open to judge,
which is what the check this replaces did.
================
*/
static bool FS_IsRegularFile( const char *path ) {
#ifdef WIN32
	(void)path;
	return true;
#else
	struct stat sb;

	if ( stat( path, &sb ) == -1 ) {
		return true;
	}
	return S_ISREG( sb.st_mode ) != 0;
#endif
}

/*
================
FS_SplitPath

Splits a path into its directory and its last component, the way
idStr::StripFilename and idStr::StripPath do, but into a caller's buffer:
the probe path below runs this on every lookup, and two idStr of a path's
length is two heap allocations a lookup does not need.

Returns the name within fileName, and writes the directory to dir.  False
when the directory will not fit, which leaves the caller on the path that
does not need it.
================
*/
static ID_INLINE bool FS_IsDirSeparator( int c ) {
	// the same test idStr's path helpers make: a backslash separates only
	// where the platform says it does
	if ( c == '/' ) {
		return true;
	}
#ifdef _WIN32
	if ( c == '\\' ) {
		return true;
	}
#endif
	return false;
}

static const char *FS_SplitPath( const char *fileName, char *dir, int dirSize ) {
	int len, pos;

	len = (int)strlen( fileName );
	for ( pos = len; pos > 0 && !FS_IsDirSeparator( fileName[pos - 1] ); pos-- ) {
	}

	// StripFilename caps at the separator, so the directory is what lies
	// before it; with no separator at all it caps at nothing
	pos = ( pos > 0 ) ? pos - 1 : 0;

	// StripTrailing( PATHSEPERATOR_CHAR ) then takes the repeats off
	while ( pos > 0 && fileName[pos - 1] == PATHSEPERATOR_CHAR ) {
		pos--;
	}

	if ( pos >= dirSize ) {
		return NULL;
	}
	memcpy( dir, fileName, pos );
	dir[pos] = '\0';

	for ( pos = len; pos > 0 && !FS_IsDirSeparator( fileName[pos - 1] ); pos-- ) {
	}
	return fileName + pos;
}

/*
================
idFileSystemLocal::OpenOSFile
optional caseSensitiveName is set to case sensitive file name as found on disc (fs_caseSensitiveOS only)
================
*/
RFILE *idFileSystemLocal::OpenOSFile( const char *fileName, const char *mode, idStr *caseSensitiveName ) {
	RFILE *fp;
	unsigned vfsFlags = FS_VfsModeFromString( mode );
	bool readOnly = ( vfsFlags == RETRO_VFS_FILE_ACCESS_READ );
	bool caseSensitive = fs_caseSensitiveOS.GetBool();
	idStr entry;
	const idDEntry *dirEntry = NULL;
	int found = -1;
	char dirBuf[ MAX_OSPATH ];
	const char *baseName = NULL;
	bool split = false;

	// A read-only probe into a directory already listed is answered from the
	// listing.  Most of what the engine asks for is not there - a material
	// tries several extensions, a model several paths - and each of those
	// misses used to cost a stat, a failed open, a copy of the whole listing
	// and a walk over every name in it.  Where the listing is in hand the
	// same answer costs one hash lookup, no allocation and no syscall at all.
	if ( readOnly && caseSensitive ) {
		baseName = FS_SplitPath( fileName, dirBuf, sizeof( dirBuf ) );
		split = ( baseName != NULL );
		if ( split ) {
			dirEntry = FindCachedDir( dirBuf, "" );
			if ( dirEntry ) {
				found = dirEntry->FindName( baseName );
				if ( found == -1 ) {
					ioProbeMisses++;	// a searchpath probe that hit nothing
					ioProbesFromCache++;
					return NULL;
				}
				// The listing has the name as it really is on disc.  A listing
				// holds directories too, so the same regular-file check the
				// direct path makes still has to be made, and it is made before
				// the open: opening first would save a syscall on a miss, but a
				// miss has already been answered above, and an open that comes
				// before the check can block on a fifo.
				entry = dirBuf;
				entry += PATHSEPERATOR_CHAR;
				entry += (*dirEntry)[found];
				if ( !FS_IsRegularFile( entry ) ) {
					ioProbeMisses++;
					ioProbesFromCache++;
					return NULL;
				}
				fp = filestream_open( entry, vfsFlags, RETRO_VFS_FILE_ACCESS_HINT_NONE );
				if ( fp ) {
					if ( caseSensitiveName ) {
						*caseSensitiveName = (*dirEntry)[found];
					}
					if ( fs_debug.GetInteger() && (*dirEntry)[found].Cmp( baseName ) ) {
						common->Printf( "idFileSystemLocal::OpenFileRead: changed %s to %s\n", fileName, entry.c_str() );
					}
					ioProbesFromCache++;
					return fp;
				}
				// listed but would not open: fall through and let the direct
				// path report it the way it always has
			}
		}
	}

	// some systems will let you fopen a directory
	if ( !FS_IsRegularFile( fileName ) ) {
		if ( readOnly ) {
			ioProbeMisses++;
		}
		return NULL;
	}

	fp = filestream_open( fileName, vfsFlags, RETRO_VFS_FILE_ACCESS_HINT_NONE );

	if ( !fp && caseSensitive ) {
		// Not found under the name asked for.  List the directory - the
		// listing is kept, so the misses that follow in the same directory
		// are answered above without touching the OS - and look the name up
		// in it case-insensitively.
		if ( !split ) {
			baseName = FS_SplitPath( fileName, dirBuf, sizeof( dirBuf ) );
			if ( !baseName ) {
				if ( readOnly ) {
					ioProbeMisses++;
				}
				return NULL;
			}
			split = true;
		}

		dirEntry = ListOSFilesCached( dirBuf, "" );
		if ( !dirEntry ) {
			if ( readOnly ) {
				ioProbeMisses++;
			}
			return NULL;
		}

		found = dirEntry->FindName( baseName );
		if ( found != -1 ) {
			entry = dirBuf;
			entry += PATHSEPERATOR_CHAR;
			entry += (*dirEntry)[found];
			fp = filestream_open( entry, vfsFlags, RETRO_VFS_FILE_ACCESS_HINT_NONE );
			if ( fp ) {
				if ( caseSensitiveName ) {
					*caseSensitiveName = (*dirEntry)[found];
				}
				if ( fs_debug.GetInteger() ) {
					common->Printf( "idFileSystemLocal::OpenFileRead: changed %s to %s\n", fileName, entry.c_str() );
				}
			} else {
				// not supposed to happen if ListOSFiles is doing it's job correctly
				common->Warning( "idFileSystemLocal::OpenFileRead: fs_caseSensitiveOS 1 could not open %s", entry.c_str() );
			}
		}
	} else if ( caseSensitiveName ) {
		*caseSensitiveName = fileName;
		caseSensitiveName->StripPath();
	}
	if ( fp == NULL && readOnly ) {
		ioProbeMisses++;	// a searchpath probe that hit nothing
	}
	return fp;
}

/*
================
idFileSystemLocal::OpenOSFileCorrectName
================
*/
RFILE *idFileSystemLocal::OpenOSFileCorrectName( idStr &path, const char *mode ) {
	idStr caseName;
	RFILE *f = OpenOSFile( path.c_str(), mode, &caseName );
	if ( f ) {
		path.StripFilename();
		path += PATHSEPERATOR_STR;
		path += caseName;
	}
	return f;
}

/*
================
idFileSystemLocal::DirectFileLength
================
*/
int idFileSystemLocal::DirectFileLength( RFILE *o ) {
	return (int)filestream_get_size( o );
}

/*
============
idFileSystemLocal::CreateOSPath

Creates any directories needed to store the given filename
============
*/
void idFileSystemLocal::CreateOSPath( const char *OSPath ) {
	char	*ofs;

	// make absolutely sure that it can't back up the path
	// FIXME: what about c: ?
	if ( strstr( OSPath, ".." ) || strstr( OSPath, "::" ) ) {
#ifdef _DEBUG
		common->DPrintf( "refusing to create relative path \"%s\"\n", OSPath );
#endif
		return;
	}

	idStr path( OSPath );
	for( ofs = &path[ 1 ]; *ofs ; ofs++ ) {
		if ( *ofs == PATHSEPERATOR_CHAR ) {
			// create the directory
			*ofs = 0;
			Sys_Mkdir( path );
			*ofs = PATHSEPERATOR_CHAR;
		}
	}
}

/*
=================
idFileSystemLocal::CopyFile

Copy a fully specified file from one place to another
=================
*/
void idFileSystemLocal::CopyFile( const char *fromOSPath, const char *toOSPath ) {
	idStr	source = fromOSPath;

	common->Printf( "copy %s to %s\n", fromOSPath, toOSPath );
	if ( !filestream_exists( fromOSPath ) ) {
		// the name as it is on a case sensitive file system
		idStr	caseName;
		RFILE	*f = OpenOSFile( fromOSPath, "rb", &caseName );
		if ( !f ) {
			return;
		}
		filestream_close( f );
		source.StripFilename();
		source += PATHSEPERATOR_STR;
		source += caseName;
	}
	CreateOSPath( toOSPath );
	if ( filestream_copy( source.c_str(), toOSPath ) != 0 ) {
		common->Printf( "could not copy %s to %s\n", source.c_str(), toOSPath );
	}
}

/*
====================
idFileSystemLocal::ReplaceSeparators

Fix things up differently for win/unix/mac
====================
*/
void idFileSystemLocal::ReplaceSeparators( idStr &path, char sep ) {
	// (a "scheme://" is not the system's own: its separator is the one)
	if ( strstr( path.c_str(), "://" ) != NULL ) {
		sep = '/';
	}
	char *s;

	for( s = &path[ 0 ]; *s ; s++ ) {
		if ( *s == '/' || *s == '\\' ) {
			*s = sep;
		}
	}
}

/*
===================
idFileSystemLocal::BuildOSPath
===================
*/
const char *idFileSystemLocal::BuildOSPath( const char *base, const char *game, const char *relativePath ) {
	static char OSPath[MAX_STRING_CHARS];
	idStr newPath;

	if ( fs_caseSensitiveOS.GetBool() || com_developer.GetBool() ) {
		// extract the path, make sure it's all lowercase
		idStr testPath, fileName;

		sprintf( testPath, "%s/%s", game , relativePath );
		testPath.StripFilename();

		if ( testPath.HasUpper() ) {

			common->DPrintf( "Non-portable: path contains uppercase characters: %s\n", testPath.c_str() );

			// attempt a fixup on the fly
			if ( fs_caseSensitiveOS.GetBool() ) {
				testPath.ToLower();
				fileName = relativePath;
				fileName.StripPath();
				sprintf( newPath, "%s/%s/%s", base, testPath.c_str(), fileName.c_str() );
				ReplaceSeparators( newPath );
				common->DPrintf( "Fixed up to %s\n", newPath.c_str() );
				idStr::Copynz( OSPath, newPath, sizeof( OSPath ) );
				return OSPath;
			}
		}
	}

	idStr strBase = base;
	strBase.StripTrailing( '/' );
	strBase.StripTrailing( '\\' );
	sprintf( newPath, "%s/%s/%s", strBase.c_str(), game, relativePath );
	ReplaceSeparators( newPath );
	idStr::Copynz( OSPath, newPath, sizeof( OSPath ) );
	return OSPath;
}

/*
================
idFileSystemLocal::OSPathToRelativePath

takes a full OS path, as might be found in data from a media creation
program, and converts it to a relativePath by stripping off directories

Returns false if the osPath tree doesn't match any of the existing
search paths.

================
*/
const char *idFileSystemLocal::OSPathToRelativePath( const char *OSPath ) {
	static char relativePath[MAX_STRING_CHARS];
	const char *s, *base;

	/*
	   Pak-qualified OS paths first: idFile_InZip::GetFullPath() produces
	   "<os path of pak>.pk4/<relative path>" (the script compiler feeds
	   these back for every #include), and everything after the pak name
	   IS the relative path - no directory-name guessing required. The
	   old logic below only recognized game directories literally named
	   "base"/fs_game with slash delimiters, so a layout like
	   "base-retail" failed the match and warned once per script.
	*/
	{
		const char *pk = OSPath;
		const char *lastPk = NULL;
		while ( ( pk = strstr( pk, ".pk4" ) ) != NULL ) {
			if ( pk[4] == '/' || pk[4] == '\\' ) {
				lastPk = pk + 5;
			}
			pk += 4;
		}
		if ( lastPk != NULL && *lastPk != '\0' ) {
			strcpy( relativePath, lastPk );
			if ( fs_debug.GetInteger() > 1 ) {
				common->Printf( "idFileSystem::OSPathToRelativePath: %s becomes %s (pak-qualified)\n", OSPath, relativePath );
			}
			return relativePath;
		}
	}

	// skip a drive letter?

	// search for anything with "base" in it
	// Ase files from max may have the form of:
	// "//Purgatory/purgatory/doom/base/models/mapobjects/bitch/hologirl.tga"
	// which won't match any of our drive letter based search paths
	// look for the first complete directory name
	base = strstr( OSPath, BASE_GAMEDIR );
	while ( base ) {
		char c1 = '\0', c2;
		if ( base > OSPath ) {
			c1 = *(base - 1);
		}
		c2 = *( base + strlen( BASE_GAMEDIR ) );
		if ( ( c1 == '/' || c1 == '\\' ) && ( c2 == '/' || c2 == '\\' ) ) {
			break;
		}
		base = strstr( base + 1, BASE_GAMEDIR );
	}

	// fs_game and fs_game_base support - look for first complete name with a mod path
	// ( fs_game searched before fs_game_base )
	const char *fsgame = NULL;
	int igame = 0;
	for ( igame = 0; igame < 2; igame++ ) {
		if ( igame == 0 ) {
			fsgame = fs_game.GetString();
		} else if ( igame == 1 ) {
			fsgame = fs_game_base.GetString();
		}
		if ( base == NULL && fsgame && strlen( fsgame ) ) {
			base = strstr( OSPath, fsgame );
			while ( base ) {
				char c1 = '\0', c2;
				if ( base > OSPath ) {
					c1 = *(base - 1);
				}
				c2 = *( base + strlen( fsgame ) );
				if ( ( c1 == '/' || c1 == '\\' ) && ( c2 == '/' || c2 == '\\' ) ) {
					break;
				}
				base = strstr( base + 1, fsgame );
			}
		}
	}

	if ( base ) {
		// DG: on Windows base might look like "base\\pak008.pk4/script/doom_util.script"
		//     while on Linux it'll be more like "base/pak008.pk4/script/doom_util.script"
		//     I /think/ we want to get rid of the bla.pk4 part, at least that's what happens implicitly on Windows
		//     (I hope these problems don't exist if the file is not from a .pk4, so that case is handled like before)
		s = strstr( base, ".pk4/" );
		if ( s != NULL ) {
			s += 4; // skip ".pk4", but *not* the following '/', that'll be skipped below
		} else {
			s = strchr( base, '/' );
			if ( s == NULL ) {
				s = strchr( base, '\\' );
			}
		}

		if ( s ) {
			strcpy( relativePath, s + 1 );
			if ( fs_debug.GetInteger() > 1 ) {
				common->Printf( "idFileSystem::OSPathToRelativePath: %s becomes %s\n", OSPath, relativePath );
			}
			return relativePath;
		}
	}

	common->Warning( "idFileSystem::OSPathToRelativePath failed on %s", OSPath );

	strcpy( relativePath, "" );
	return relativePath;
}

/*
=====================
idFileSystemLocal::RelativePathToOSPath

Returns a fully qualified path that can be used with stdio libraries
=====================
*/
const char *idFileSystemLocal::RelativePathToOSPath( const char *relativePath, const char *basePath ) {
	const char *path = cvarSystem->GetCVarString( basePath );
	if ( !path[0] ) {
		path = fs_savepath.GetString();
	}
	return BuildOSPath( path, gameFolder, relativePath );
}

/*
=================
idFileSystemLocal::RemoveFile
=================
*/
void idFileSystemLocal::RemoveFile( const char *relativePath ) {
	idStr OSPath;

	if ( fs_devpath.GetString()[0] ) {
		OSPath = BuildOSPath( fs_devpath.GetString(), gameFolder, relativePath );
		remove( OSPath );
	}

	OSPath = BuildOSPath( fs_savepath.GetString(), gameFolder, relativePath );
	remove( OSPath );

	ClearDirCache();
}

/*
================
idFileSystemLocal::FileIsInPAK
================
*/
bool idFileSystemLocal::FileIsInPAK( const char *relativePath ) {
	searchpath_t	*search;
	pack_t			*pak;
	fileInPack_t	*pakFile;
	int				hash;

	if ( !searchPaths ) {
		common->FatalError( "Filesystem call made without initialization\n" );
	}

	if ( !relativePath ) {
		common->FatalError( "idFileSystemLocal::FileIsInPAK: NULL 'relativePath' parameter passed\n" );
	}

	// qpaths are not supposed to have a leading slash
	if ( relativePath[0] == '/' || relativePath[0] == '\\' ) {
		relativePath++;
	}

	// make absolutely sure that it can't back up the path.
	// The searchpaths do guarantee that something will always
	// be prepended, so we don't need to worry about "c:" or "//limbo"
	if ( strstr( relativePath, ".." ) || strstr( relativePath, "::" ) ) {
		return false;
	}

	//
	// search through the path, one element at a time
	//

	hash = HashFileName( relativePath );

	for ( search = searchPaths; search; search = search->next ) {
		// is the element a pak file?
		if ( search->pack && search->pack->hashTable[hash] ) {

			// disregard if it doesn't match one of the allowed pure pak files - or is a localization file
			if ( serverPaks.Num() ) {
				GetPackStatus( search->pack );
				if ( search->pack->pureStatus != PURE_NEVER && !serverPaks.Find( search->pack ) ) {
					continue; // not on the pure server pak list
				}
			}

			// look through all the pak file elements
			pak = search->pack;
			pakFile = pak->hashTable[hash];
			do {
				// case and separator insensitive comparisons
				if ( !FilenameCompare( pakFile->name, relativePath ) ) {
					return true;
				}
				pakFile = pakFile->next;
			} while( pakFile != NULL );
		}
	}
	return false;
}

/*
============
idFileSystemLocal::ReadFile

Filename are relative to the search path
a null buffer will just return the file length and time without loading
timestamp can be NULL if not required
============
*/
int idFileSystemLocal::ReadFile( const char *relativePath, void **buffer, ID_TIME_T *timestamp ) {
	Mem_EngineScope();
	idFile *	f;
	byte *		buf;
	int			len;
	bool		isConfig;

	if ( !searchPaths ) {
		common->FatalError( "Filesystem call made without initialization\n" );
	}

	if ( !relativePath || !relativePath[0] ) {
		common->FatalError( "idFileSystemLocal::ReadFile with empty name\n" );
	}

	if ( timestamp ) {
		*timestamp = FILE_NOT_FOUND_TIMESTAMP;
	}

	if ( buffer ) {
		*buffer = NULL;
	}

	buf = NULL;	// quiet compiler warning

	// if this is a .cfg file and we are playing back a journal, read
	// it from the journal file
	if ( strstr( relativePath, ".cfg" ) == relativePath + strlen( relativePath ) - 4 ) {
		isConfig = true;
		if ( eventLoop && eventLoop->JournalLevel() == 2 ) {
			int		r;

			loadCount++;
			loadStack++;

			common->DPrintf( "Loading %s from journal file.\n", relativePath );
			len = 0;
			r = eventLoop->com_journalDataFile->Read( &len, sizeof( len ) );
			if ( r != sizeof( len ) ) {
				*buffer = NULL;
				return -1;
			}
			buf = (byte *)Mem_ClearedAlloc(len+1);
			*buffer = buf;
			r = eventLoop->com_journalDataFile->Read( buf, len );
			if ( r != len ) {
				common->FatalError( "Read from journalDataFile failed" );
			}

			// guarantee that it will have a trailing 0 for string operations
			buf[len] = 0;

			return len;
		}
	} else {
		isConfig = false;
	}

	// a file the background reader has already read costs nothing here
	if ( buffer && prefetchCount ) {
		*buffer = TakePrefetch( relativePath, &len, timestamp );
		if ( *buffer ) {
			return len;
		}
	}

	// look for it in the filesystem or pack files
	f = OpenFileRead( relativePath, ( buffer != NULL ) );
	if ( f == NULL ) {
		if ( buffer ) {
			*buffer = NULL;
		}
		return -1;
	}
	len = f->Length();

	if ( timestamp ) {
		*timestamp = f->Timestamp();
	}

	if ( !buffer ) {
		CloseFile( f );
		return len;
	}

	loadCount++;
	loadStack++;

	// not cleared: the read fills all of it or the buffer is thrown away
	buf = (byte *)Mem_Alloc(len+1);
	*buffer = buf;

	/*
	   Honest short reads: a truncated or corrupt pak entry used to
	   return partial content as if it were the whole file (the return
	   value was never checked). Fail loudly instead - the
	   data_transfer contract's lesson, applied at the joint this
	   engine's allocator model actually permits (see the vendoring
	   commit for why detach-based adoption is a copy tax here).
	*/
	if ( f->Read( buf, len ) != len ) {
		common->Warning( "idFileSystemLocal::ReadFile: short read on '%s'", relativePath );
		CloseFile( f );
		Mem_Free( buf );
		*buffer = NULL;
		return -1;
	}

	// guarantee that it will have a trailing 0 for string operations
	buf[len] = 0;
	CloseFile( f );

	// if we are journalling and it is a config file, write it to the journal file
	if ( isConfig && eventLoop && eventLoop->JournalLevel() == 1 ) {
		common->DPrintf( "Writing %s to journal file.\n", relativePath );
		eventLoop->com_journalDataFile->Write( &len, sizeof( len ) );
		eventLoop->com_journalDataFile->Write( buf, len );
		eventLoop->com_journalDataFile->Flush();
	}

	return len;
}

/*
=============
idFileSystemLocal::FreeFile
=============
*/
void idFileSystemLocal::FreeFile( void *buffer ) {
	Mem_EngineScope();
	if ( !searchPaths ) {
		common->FatalError( "Filesystem call made without initialization\n" );
	}
	if ( !buffer ) {
		common->FatalError( "idFileSystemLocal::FreeFile( NULL )" );
	}
	loadStack--;

	Mem_Free( buffer );
}

/*
============
idFileSystemLocal::WriteFile

Filenames are relative to the search path
============
*/
int idFileSystemLocal::WriteFile( const char *relativePath, const void *buffer, int size, const char *basePath ) {
	idFile *f;

	if ( !searchPaths ) {
		common->FatalError( "Filesystem call made without initialization\n" );
	}

	if ( !relativePath || !buffer ) {
		common->FatalError( "idFileSystemLocal::WriteFile: NULL parameter" );
	}

	f = idFileSystemLocal::OpenFileWrite( relativePath, basePath );
	if ( !f ) {
		common->Printf( "Failed to open %s\n", relativePath );
		return -1;
	}

	size = f->Write( buffer, size );

	CloseFile( f );

	return size;
}

/*
=================
idFileSystemLocal::ParseAddonDef
=================
*/
addonInfo_t *idFileSystemLocal::ParseAddonDef( const char *buf, const int len ) {
	idLexer		src;
	idToken		token, token2;
	addonInfo_t	*info;

	src.LoadMemory( buf, len, "<addon.conf>" );
	src.SetFlags( DECL_LEXER_FLAGS );
	if ( !src.SkipUntilString( "addonDef" ) ) {
		src.Warning( "ParseAddonDef: no addonDef" );
		return NULL;
	}
	if ( !src.ReadToken( &token ) ) {
		src.Warning( "Expected {" );
		return NULL;
	}
	info = new addonInfo_t;
	// read addonDef
	while ( 1 ) {
		if ( !src.ReadToken( &token ) ) {
			delete info;
			return NULL;
		}
		if ( !token.Icmp( "}" ) ) {
			break;
		}
		if ( token.type != TT_STRING ) {
			src.Warning( "Expected quoted string, but found '%s'", token.c_str() );
			delete info;
			return NULL;
		}
		int checksum;
		if ( sscanf( token.c_str(), "0x%x", &checksum ) != 1 && sscanf( token.c_str(), "%x", &checksum ) != 1 ) {
			src.Warning( "Could not parse checksum '%s'", token.c_str() );
			delete info;
			return NULL;
		}
		info->depends.Append( checksum );
	}
	// read any number of mapDef entries
	while ( 1 ) {
		if ( !src.SkipUntilString( "mapDef" ) ) {
			return info;
		}
		if ( !src.ReadToken( &token ) ) {
			src.Warning( "Expected map path" );
			info->mapDecls.DeleteContents( true );
			delete info;
			return NULL;
		}
		idDict *dict = new idDict;
		dict->Set( "path", token.c_str() );
		if ( !src.ReadToken( &token ) ) {
			src.Warning( "Expected {" );
			info->mapDecls.DeleteContents( true );
			delete dict;
			delete info;
			return NULL;
		}
		while ( 1 ) {
			if ( !src.ReadToken( &token ) ) {
				break;
			}
			if ( !token.Icmp( "}" ) ) {
				break;
			}
			if ( token.type != TT_STRING ) {
				src.Warning( "Expected quoted string, but found '%s'", token.c_str() );
				info->mapDecls.DeleteContents( true );
				delete dict;
				delete info;
				return NULL;
			}

			if ( !src.ReadToken( &token2 ) ) {
				src.Warning( "Unexpected end of file" );
				info->mapDecls.DeleteContents( true );
				delete dict;
				delete info;
				return NULL;
			}

			if ( dict->FindKey( token ) ) {
				src.Warning( "'%s' already defined", token.c_str() );
			}
			dict->Set( token, token2 );
		}
		info->mapDecls.Append( dict );
	}
	assert( false );
	return NULL;
}

/*
=================
idFileSystemLocal::LoadZipFile
=================
*/
static void RZipWarn( const char *fmt, ... ) {
	va_list ap;
	char msg[1024];
	va_start( ap, fmt );
	idStr::vsnPrintf( msg, sizeof( msg ), fmt, ap );
	va_end( ap );
	common->Warning( "%s", msg );
}

pack_t *idFileSystemLocal::LoadZipFile( const char *zipfile ) {
	rzip_set_warn( RZipWarn );

	fileInPack_t *	buildBuffer;
	pack_t *		pack;
	int				i;
	int				hash;
	int				fs_numHeaderLongs;
	int *			fs_headerLongs;
	RFILE			*f;
	int				len;
	int				confHash;
	fileInPack_t	*pakFile;

	f = OpenOSFile( zipfile, "rb" );
	if ( !f ) {
		return NULL;
	}
	len = (int)filestream_get_size( f );
	filestream_close( f );

	fs_numHeaderLongs = 0;

	rzip_t *uf = rzip_open( zipfile );
	if ( uf == NULL ) {
		return NULL;
	}
	int numEntries = rzip_num_entries( uf );

	buildBuffer = new fileInPack_t[numEntries];
	pack = new pack_t;
	for( i = 0; i < FILE_HASH_SIZE; i++ ) {
		pack->hashTable[i] = NULL;
	}

	pack->pakFilename = zipfile;
	pack->handle = uf;
	pack->numfiles = numEntries;
	pack->buildBuffer = buildBuffer;
	pack->referenced = false;
	pack->addon = false;
	pack->addon_search = false;
	pack->addon_info = NULL;
	pack->pureStatus = PURE_UNKNOWN;
	pack->isNew = false;

	pack->length = len;

	fs_headerLongs = (int *)Mem_ClearedAlloc( numEntries * sizeof(int) );
	for ( i = 0; i < numEntries; i++ ) {
		const rzip_entry_t *entry = rzip_entry_at( uf, i );
		if ( entry->uncompressedSize > 0 )
#ifdef MSB_FIRST
			fs_headerLongs[fs_numHeaderLongs++] = D3_Swap32( entry->crc32 );
#else
			fs_headerLongs[fs_numHeaderLongs++] = ( entry->crc32 );
#endif
		hash = HashFileName( entry->name );
		buildBuffer[i].name = entry->name;
		buildBuffer[i].name.ToLower();
		buildBuffer[i].name.BackSlashesToSlashes();
		// the stable entry id: rzip's index into the parsed directory
		buildBuffer[i].pos = (uint64_t)i;
		// add the file to the hash
		buildBuffer[i].next = pack->hashTable[hash];
		pack->hashTable[hash] = &buildBuffer[i];
	}

	// ignore all binary paks
	confHash = HashFileName(BINARY_CONFIG);
	for (pakFile = pack->hashTable[confHash]; pakFile; pakFile = pakFile->next) {
		if (!FilenameCompare(pakFile->name, BINARY_CONFIG)) {
			rzip_close(uf);
			delete[] buildBuffer;
			delete pack;
			Mem_Free( fs_headerLongs );
			return NULL;
		}
	}

	// check if this is an addon pak
	pack->addon = false;
	confHash = HashFileName( ADDON_CONFIG );
	for ( pakFile = pack->hashTable[confHash]; pakFile; pakFile = pakFile->next ) {
		if ( !FilenameCompare( pakFile->name, ADDON_CONFIG ) ) {
			pack->addon = true;
			idFile_InZip *file = ReadFileFromZip( pack, pakFile, ADDON_CONFIG );
			// may be just an empty file if you don't bother about the mapDef
			if ( file && file->Length() ) {
				char *buf;
				buf = new char[ file->Length() + 1 ];
				file->Read( (void *)buf, file->Length() );
				buf[ file->Length() ] = '\0';
				pack->addon_info = ParseAddonDef( buf, file->Length() );
				delete[] buf;
			}
			if ( file ) {
				CloseFile( file );
			}
			break;
		}
	}

	pack->checksum = MD4_BlockChecksum( fs_headerLongs, 4 * fs_numHeaderLongs );
#ifdef MSB_FIRST
	pack->checksum = D3_Swap32( pack->checksum );
#endif

	Mem_Free( fs_headerLongs );

	return pack;
}

/*
===============
idFileSystemLocal::AddZipFile
adds a downloaded pak file to the list so we can work out what we have and what we still need
the isNew flag is set to true, indicating that we cannot add this pak to the search lists without a restart
===============
*/
int idFileSystemLocal::AddZipFile( const char *path ) {
	idStr			fullpath = fs_savepath.GetString();
	pack_t			*pak;
	searchpath_t	*search, *last;

	fullpath.AppendPath( path );
	pak = LoadZipFile( fullpath );
	if ( !pak ) {
		common->Warning( "AddZipFile %s failed\n", path );
		return 0;
	}
	// insert the pak at the end of the search list - temporary until we restart
	pak->isNew = true;
	search = new searchpath_t;
	search->dir = NULL;
	search->pack = pak;
	search->next = NULL;
	last = searchPaths;
	while ( last->next ) {
		last = last->next;
	}
	last->next = search;
	common->Printf( "Appended pk4 %s with checksum 0x%x\n", pak->pakFilename.c_str(), pak->checksum );
	return pak->checksum;
}

/*
===============
idFileSystemLocal::AddUnique
===============
*/
int idFileSystemLocal::AddUnique( const char *name, idStrList &list, idHashIndex &hashIndex ) const {
	int i, hashKey;

	hashKey = hashIndex.GenerateKey( name );
	for ( i = hashIndex.First( hashKey ); i >= 0; i = hashIndex.Next( i ) ) {
		if ( list[i].Icmp( name ) == 0 ) {
			return i;
		}
	}
	i = list.Append( name );
	hashIndex.Add( hashKey, i );
	return i;
}

/*
===============
idFileSystemLocal::GetExtensionList
===============
*/
void idFileSystemLocal::GetExtensionList( const char *extension, idStrList &extensionList ) const {
	int s, e, l;

	l = idStr::Length( extension );
	s = 0;
	while( 1 ) {
		e = idStr::FindChar( extension, '|', s, l );
		if ( e != -1 ) {
			extensionList.Append( idStr( extension, s, e ) );
			s = e + 1;
		} else {
			extensionList.Append( idStr( extension, s, l ) );
			break;
		}
	}
}

/*
===============
idFileSystemLocal::GetFileList

Does not clear the list first so this can be used to progressively build a file list.
When 'sort' is true only the new files added to the list are sorted.
===============
*/
int idFileSystemLocal::GetFileList( const char *relativePath, const idStrList &extensions, idStrList &list, idHashIndex &hashIndex, bool fullRelativePath, const char* gamedir ) {
	searchpath_t *	search;
	fileInPack_t *	buildBuffer;
	int				i, j;
	int				pathLength;
	int				length;
	const char *	name;
	pack_t *		pak;
	idStr			work;

	if ( !searchPaths ) {
		common->FatalError( "Filesystem call made without initialization\n" );
	}

	if ( !extensions.Num() ) {
		return 0;
	}

	if ( !relativePath ) {
		return 0;
	}
	pathLength = strlen( relativePath );
	if ( pathLength ) {
		pathLength++;	// for the trailing '/'
	}

	// search through the path, one element at a time, adding to list
	for( search = searchPaths; search != NULL; search = search->next ) {
		if ( search->dir ) {
			if(gamedir && strlen(gamedir)) {
				if(search->dir->gamedir != gamedir) {
					continue;
				}
			}

			idStrList	sysFiles;
			idStr		netpath;

			netpath = BuildOSPath( search->dir->path, search->dir->gamedir, relativePath );

			for ( i = 0; i < extensions.Num(); i++ ) {

				// scan for files in the filesystem
				ListOSFiles( netpath, extensions[i], sysFiles );

				// if we are searching for directories, remove . and ..
				if ( extensions[i][0] == '/' && extensions[i][1] == 0 ) {
					sysFiles.Remove( "." );
					sysFiles.Remove( ".." );
				}

				for( j = 0; j < sysFiles.Num(); j++ ) {
					// unique the match
					if ( fullRelativePath ) {
						work = relativePath;
						work += "/";
						work += sysFiles[j];
						AddUnique( work, list, hashIndex );
					}
					else {
						AddUnique( sysFiles[j], list, hashIndex );
					}
				}
			}
		} else if ( search->pack ) {
			// look through all the pak file elements

			// exclude any extra packs if we have server paks to search
			if ( serverPaks.Num() ) {
				GetPackStatus( search->pack );
				if ( search->pack->pureStatus != PURE_NEVER && !serverPaks.Find( search->pack ) ) {
					continue; // not on the pure server pak list
				}
			}

			pak = search->pack;
			buildBuffer = pak->buildBuffer;
			for( i = 0; i < pak->numfiles; i++ ) {

				length = buildBuffer[i].name.Length();

				// if the name is not long anough to at least contain the path
				if ( length <= pathLength ) {
					continue;
				}

				name = buildBuffer[i].name;


				// check for a path match without the trailing '/'
				if ( pathLength && idStr::Icmpn( name, relativePath, pathLength - 1 ) != 0 ) {
					continue;
				}

				// ensure we have a path, and not just a filename containing the path
				if ( name[ pathLength ] == '\0' || name[pathLength - 1] != '/' ) {
					continue;
				}

				// make sure the file is not in a subdirectory
				for ( j = pathLength; name[j+1] != '\0'; j++ ) {
					if ( name[j] == '/' ) {
						break;
					}
				}
				if ( name[j+1] ) {
					continue;
				}

				// check for extension match
				for ( j = 0; j < extensions.Num(); j++ ) {
					if ( length >= extensions[j].Length() && extensions[j].Icmp( name + length - extensions[j].Length() ) == 0 ) {
						break;
					}
				}
				if ( j >= extensions.Num() ) {
					continue;
				}

				// unique the match
				if ( fullRelativePath ) {
					work = relativePath;
					work += "/";
					work += name + pathLength;
					work.StripTrailing( '/' );
					AddUnique( work, list, hashIndex );
				} else {
					work = name + pathLength;
					work.StripTrailing( '/' );
					AddUnique( work, list, hashIndex );
				}
			}
		}
	}

	return list.Num();
}

/*
===============
idFileSystemLocal::ListFiles
===============
*/
idFileList *idFileSystemLocal::ListFiles( const char *relativePath, const char *extension, bool sort, bool fullRelativePath, const char* gamedir ) {
	idHashIndex hashIndex( 4096, 4096 );
	idStrList extensionList;

	idFileList *fileList = new idFileList;
	fileList->basePath = relativePath;

	GetExtensionList( extension, extensionList );

	GetFileList( relativePath, extensionList, fileList->list, hashIndex, fullRelativePath, gamedir );

	if ( sort ) {
		idStrListSortPaths( fileList->list );
	}

	return fileList;
}

/*
===============
idFileSystemLocal::GetFileListTree
===============
*/
int idFileSystemLocal::GetFileListTree( const char *relativePath, const idStrList &extensions, idStrList &list, idHashIndex &hashIndex, const char* gamedir ) {
	int i;
	idStrList slash, folders( 128 );
	idHashIndex folderHashIndex( 1024, 128 );

	// recurse through the subdirectories
	slash.Append( "/" );
	GetFileList( relativePath, slash, folders, folderHashIndex, true, gamedir );
	for ( i = 0; i < folders.Num(); i++ ) {
		if ( folders[i][0] == '.' ) {
			continue;
		}
		if ( folders[i].Icmp( relativePath ) == 0 ){
			continue;
		}
		GetFileListTree( folders[i], extensions, list, hashIndex, gamedir );
	}

	// list files in the current directory
	GetFileList( relativePath, extensions, list, hashIndex, true, gamedir );

	return list.Num();
}

/*
===============
idFileSystemLocal::ListFilesTree
===============
*/
idFileList *idFileSystemLocal::ListFilesTree( const char *relativePath, const char *extension, bool sort, const char* gamedir ) {
	idHashIndex hashIndex( 4096, 4096 );
	idStrList extensionList;

	idFileList *fileList = new idFileList();
	fileList->basePath = relativePath;
	fileList->list.SetGranularity( 4096 );

	GetExtensionList( extension, extensionList );

	GetFileListTree( relativePath, extensionList, fileList->list, hashIndex, gamedir );

	if ( sort ) {
		idStrListSortPaths( fileList->list );
	}

	return fileList;
}

/*
===============
idFileSystemLocal::FreeFileList
===============
*/
void idFileSystemLocal::FreeFileList( idFileList *fileList ) {
	delete fileList;
}

/*
===============
idFileSystemLocal::ListMods
===============
*/
idModList *idFileSystemLocal::ListMods( void ) {
	int			i;
	const int	MAX_DESCRIPTION = 256;
	char		desc[ MAX_DESCRIPTION ];

	idStrList	dirs;
	idStrList	pk4s;

	idModList	*list = new idModList;

	const char	*search[ 4 ];
	int			isearch;

	search[0] = fs_savepath.GetString();
	search[1] = fs_devpath.GetString();
	search[2] = fs_basepath.GetString();
	search[3] = fs_cdpath.GetString();

	for ( isearch = 0; isearch < 4; isearch++ ) {
		// skip empty cdpath or such, so we don't search C:\ or / -_-
		if ( search[ isearch ][ 0 ] == '\0' ) {
			continue;
		}

		dirs.Clear();
		pk4s.Clear();

		// scan for directories
		ListOSFiles( search[ isearch ], "/", dirs );

		dirs.Remove( "." );
		dirs.Remove( ".." );
		dirs.Remove( "base" );
		dirs.Remove( "pb" );

		// see if there are any pk4 files in each directory
		for( i = 0; i < dirs.Num(); i++ ) {
			idStr gamepath = BuildOSPath( search[ isearch ], dirs[ i ], "" );
			ListOSFiles( gamepath, ".pk4", pk4s );
			if ( pk4s.Num() ) {
				if ( !list->mods.Find( dirs[ i ] ) ) {
					// DG: ignore d3xp, it's added explicitly later, if available
					if ( dirs[ i ].Icmp( "d3xp" ) ) {
						list->mods.Append( dirs[ i ] );
					}
				}
			}
		}
	}

	list->mods.Sort();

	// read the descriptions for each mod - search all paths
	for ( i = 0; i < list->mods.Num(); i++ ) {

		for ( isearch = 0; isearch < 4; isearch++ ) {

			idStr descfile = BuildOSPath( search[ isearch ], list->mods[ i ], "description.txt" );
			RFILE *f = OpenOSFile( descfile, "r" );
			if ( f ) {
				if ( filestream_gets( f, desc, MAX_DESCRIPTION ) ) {
					list->descriptions.Append( desc );
					filestream_close( f );
					break;
				} else {
					common->DWarning( "Error reading %s", descfile.c_str() );
					filestream_close( f );
					continue;
				}
			}
		}

		if ( isearch == 4 ) {
			list->descriptions.Append( list->mods[ i ] );
		}
	}

	list->mods.Insert( "" );
	list->descriptions.Insert( "Doom 3 (base game)" );

	// DG: if installed, add d3xp with useful description, right below the base game
	if ( HasD3XP() ) {
		list->mods.Insert( "d3xp", 1 );
		list->descriptions.Insert( "Resurrection Of Evil (d3xp)", 1 );
	}

	assert( list->mods.Num() == list->descriptions.Num() );

	return list;
}

/*
===============
idFileSystemLocal::FreeModList
===============
*/
void idFileSystemLocal::FreeModList( idModList *modList ) {
	delete modList;
}

/*
===============
idDEntry::Matches
===============
*/
bool idDEntry::Matches(const char *directory, const char *extension) const {
	if ( !idDEntry::directory.Icmp( directory ) && !idDEntry::extension.Icmp( extension ) ) {
		return true;
	}
	return false;
}

/*
===============
idDEntry::Init
===============
*/
void idDEntry::Init( const char *directory, const char *extension, const idStrList &list ) {
	int i;

	idDEntry::directory = directory;
	idDEntry::extension = extension;
	idStrList::operator=(list);

	nameHash.Clear();
	for ( i = 0; i < idStrList::Num(); i++ ) {
		nameHash.Add( nameHash.GenerateKey( (*this)[i].c_str(), false ), i );
	}
}

/*
===============
idDEntry::FindName

Index of the entry whose name matches case-insensitively, -1 for none.
===============
*/
int idDEntry::FindName( const char *name ) const {
	int i, best = -1;

	// A case-sensitive filesystem can hold both "a.tga" and "A.TGA", and both
	// match here.  The walk this replaces took the first in listing order, so
	// take the lowest index rather than whichever end of the chain comes
	// first; for the single match that is the normal case it is the same
	// index either way.
	for ( i = nameHash.First( nameHash.GenerateKey( name, false ) ); i != -1; i = nameHash.Next( i ) ) {
		if ( !(*this)[i].Icmp( name ) && ( best == -1 || i < best ) ) {
			best = i;
		}
	}
	return best;
}

/*
===============
idDEntry::Clear
===============
*/
void idDEntry::Clear( void ) {
	directory.Clear();
	extension.Clear();
	nameHash.Clear();
	idStrList::Clear();
}

/*
===============
idFileSystemLocal::ListOSFiles

 call to the OS for a listing of files in an OS directory
 optionally, perform some caching of the entries
===============
*/
int	idFileSystemLocal::ListOSFiles( const char *directory, const char *extension, idStrList &list ) {
	const idDEntry *entry;

	if ( !extension ) {
		extension = "";
	}

	if ( !fs_caseSensitiveOS.GetBool() ) {
		return Sys_ListFiles( directory, extension, list );
	}

	entry = ListOSFilesCached( directory, extension );
	if ( !entry ) {
		return -1;
	}
	list = *entry;
	return list.Num();
}

/*
===============
idFileSystemLocal::FindCachedDir

The cached listing for a directory, or NULL when it has not been listed
yet.  Never goes to the OS: a caller that only wants to answer "is this
name here" uses it to avoid paying for a scan it did not ask for.
===============
*/
const idDEntry *idFileSystemLocal::FindCachedDir( const char *directory, const char *extension ) const {
	int i;

	for ( i = dir_cache_hash.First( dir_cache_hash.GenerateKey( directory, false ) ); i != -1; i = dir_cache_hash.Next( i ) ) {
		if ( dir_cache[i].Matches( directory, extension ) ) {
			return &dir_cache[i];
		}
	}
	return NULL;
}

/*
===============
idFileSystemLocal::ListOSFilesCached

The listing for a directory, from the cache or from the OS, handed back
in place.  Copying it out is what ListOSFiles is for; the probe path in
OpenOSFile reads it where it lies, which for a directory of a few hundred
entries is the difference between one hash lookup and a few hundred string
allocations per probe.

The returned entry lives in the FIFO and is valid until the next listing
displaces it, so callers use it and let it go.
===============
*/
const idDEntry *idFileSystemLocal::ListOSFilesCached( const char *directory, const char *extension ) {
	const idDEntry *entry;
	idStrList list;
	int ret, slot;

	if ( !extension ) {
		extension = "";
	}

	entry = FindCachedDir( directory, extension );
	if ( entry ) {
		return entry;
	}

	ret = Sys_ListFiles( directory, extension, list );
	if ( ret == -1 ) {
		return NULL;
	}

	// push a new entry, unfiling whatever this slot held
	slot = dir_cache_index;
	if ( dir_cache_count == MAX_CACHED_DIRS ) {
		dir_cache_hash.Remove( dir_cache_key[slot], slot );
	}
	dir_cache[slot].Init( directory, extension, list );
	dir_cache_key[slot] = dir_cache_hash.GenerateKey( directory, false );
	dir_cache_hash.Add( dir_cache_key[slot], slot );
	dir_cache_index = (dir_cache_index + 1) % MAX_CACHED_DIRS;
	if ( dir_cache_count < MAX_CACHED_DIRS ) {
		dir_cache_count++;
	}

	return &dir_cache[slot];
}

/*
================
idFileSystemLocal::Dir_f
================
*/
void idFileSystemLocal::Dir_f( const idCmdArgs &args ) {
	idStr		relativePath;
	idStr		extension;
	idFileList *fileList;
	int			i;

	if ( args.Argc() < 2 || args.Argc() > 3 ) {
		common->Printf( "usage: dir <directory> [extension]\n" );
		return;
	}

	if ( args.Argc() == 2 ) {
		relativePath = args.Argv( 1 );
		extension = "";
	}
	else {
		relativePath = args.Argv( 1 );
		extension = args.Argv( 2 );
		if ( extension[0] != '.' ) {
			common->Warning( "extension should have a leading dot" );
		}
	}
	relativePath.BackSlashesToSlashes();
	relativePath.StripTrailing( '/' );

	common->Printf( "Listing of %s/*%s\n", relativePath.c_str(), extension.c_str() );
	common->Printf( "---------------\n" );

	fileList = fileSystemLocal.ListFiles( relativePath, extension );

	for ( i = 0; i < fileList->GetNumFiles(); i++ ) {
		common->Printf( "%s\n", fileList->GetFile( i ) );
	}
	common->Printf( "%d files\n", fileList->list.Num() );

	fileSystemLocal.FreeFileList( fileList );
}

/*
================
idFileSystemLocal::DirTree_f
================
*/
void idFileSystemLocal::DirTree_f( const idCmdArgs &args ) {
	idStr		relativePath;
	idStr		extension;
	idFileList *fileList;
	int			i;

	if ( args.Argc() < 2 || args.Argc() > 3 ) {
		common->Printf( "usage: dirtree <directory> [extension]\n" );
		return;
	}

	if ( args.Argc() == 2 ) {
		relativePath = args.Argv( 1 );
		extension = "";
	}
	else {
		relativePath = args.Argv( 1 );
		extension = args.Argv( 2 );
		if ( extension[0] != '.' ) {
			common->Warning( "extension should have a leading dot" );
		}
	}
	relativePath.BackSlashesToSlashes();
	relativePath.StripTrailing( '/' );

	common->Printf( "Listing of %s/*%s /s\n", relativePath.c_str(), extension.c_str() );
	common->Printf( "---------------\n" );

	fileList = fileSystemLocal.ListFilesTree( relativePath, extension );

	for ( i = 0; i < fileList->GetNumFiles(); i++ ) {
		common->Printf( "%s\n", fileList->GetFile( i ) );
	}
	common->Printf( "%d files\n", fileList->list.Num() );

	fileSystemLocal.FreeFileList( fileList );
}

/*
============
idFileSystemLocal::Path_f
============
*/
void idFileSystemLocal::Path_f( const idCmdArgs &args ) {
	searchpath_t *sp;
	idStr status;

	common->Printf( "Current search path:\n" );
	for ( sp = fileSystemLocal.searchPaths; sp; sp = sp->next ) {
		if ( sp->pack ) {
			if ( com_developer.GetBool() ) {
				sprintf( status, "%s (%i files - 0x%x %s", sp->pack->pakFilename.c_str(), sp->pack->numfiles, sp->pack->checksum, sp->pack->referenced ? "referenced" : "not referenced" );
				if ( sp->pack->addon ) {
					status += " - addon)\n";
				} else {
					status += ")\n";
				}
				common->Printf( "%s", status.c_str() );
			} else {
				common->Printf( "%s (%i files)\n", sp->pack->pakFilename.c_str(), sp->pack->numfiles );
			}
			if ( fileSystemLocal.serverPaks.Num() ) {
				if ( fileSystemLocal.serverPaks.Find( sp->pack ) ) {
					common->Printf( "    on the pure list\n" );
				} else {
					common->Printf( "    not on the pure list\n" );
				}
			}
		} else {
			common->Printf( "%s/%s\n", sp->dir->path.c_str(), sp->dir->gamedir.c_str() );
		}
	}

	// show addon packs that are *not* in the search lists
	common->Printf( "Addon pk4s:\n" );
	for ( sp = fileSystemLocal.addonPaks; sp; sp = sp->next ) {
		if ( com_developer.GetBool() ) {
			common->Printf( "%s (%i files - 0x%x)\n", sp->pack->pakFilename.c_str(), sp->pack->numfiles, sp->pack->checksum );
		} else {
			common->Printf( "%s (%i files)\n", sp->pack->pakFilename.c_str(), sp->pack->numfiles );
		}
	}
}

/*
============
idFileSystemLocal::TouchFile_f

The only purpose of this function is to allow game script files to copy
arbitrary files furing an "fs_copyfiles 1" run.
============
*/
void idFileSystemLocal::TouchFile_f( const idCmdArgs &args ) {
	idFile *f;

	if ( args.Argc() != 2 ) {
		common->Printf( "Usage: touchFile <file>\n" );
		return;
	}

	f = fileSystemLocal.OpenFileRead( args.Argv( 1 ) );
	if ( f ) {
		fileSystemLocal.CloseFile( f );
	}
}

/*
============
idFileSystemLocal::TouchFileList_f

Takes a text file and touches every file in it, use one file per line.
============
*/
void idFileSystemLocal::TouchFileList_f( const idCmdArgs &args ) {

	if ( args.Argc() != 2 ) {
		common->Printf( "Usage: touchFileList <filename>\n" );
		return;
	}

	const char *buffer = NULL;
	idParser src( LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_ALLOWMULTICHARLITERALS | LEXFL_ALLOWBACKSLASHSTRINGCONCAT );
	if ( fileSystem->ReadFile( args.Argv( 1 ), ( void** )&buffer, NULL ) && buffer ) {
		src.LoadMemory( buffer, strlen( buffer ), args.Argv( 1 ) );
		if ( src.IsLoaded() ) {
			idToken token;
			while( src.ReadToken( &token ) ) {
				common->Printf( "%s\n", token.c_str() );
				session->UpdateScreen();
				idFile *f = fileSystemLocal.OpenFileRead( token );
				if ( f ) {
					fileSystemLocal.CloseFile( f );
				}
			}
		}
	}

}


/*
================
idFileSystemLocal::AddGameDirectory

Sets gameFolder, adds the directory to the head of the search paths, then loads any pk4 files.
================
*/
void idFileSystemLocal::AddGameDirectory( const char *path, const char *dir ) {
	int				i;
	searchpath_t *	search;
	pack_t *		pak;
	idStr			pakfile;
	idStrList		pakfiles;

	// check if the search path already exists
	for ( search = searchPaths; search; search = search->next ) {
		// if this element is a pak file
		if ( !search->dir ) {
			continue;
		}
		if ( search->dir->path.Cmp( path ) == 0 && search->dir->gamedir.Cmp( dir ) == 0 ) {
			return;
		}
	}

	gameFolder = dir;

	//
	// add the directory to the search path
	//
	search = new searchpath_t;
	search->dir = new directory_t;
	search->pack = NULL;

	search->dir->path = path;
	search->dir->gamedir = dir;
	search->next = searchPaths;
	searchPaths = search;

	// find all pak files in this directory
	pakfile = BuildOSPath( path, dir, "" );
	pakfile[ pakfile.Length() - 1 ] = 0;	// strip the trailing slash

	ListOSFiles( pakfile, ".pk4", pakfiles );

	// sort them so that later alphabetic matches override
	// earlier ones. This makes pak1.pk4 override pak0.pk4
	pakfiles.Sort();

	for ( i = 0; i < pakfiles.Num(); i++ ) {
		pakfile = BuildOSPath( path, dir, pakfiles[i] );
		pak = LoadZipFile( pakfile );
		if ( !pak ) {
			continue;
		}
		// insert the pak after the directory it comes from
		search = new searchpath_t;
		search->dir = NULL;
		search->pack = pak;
		search->next = searchPaths->next;
		searchPaths->next = search;
		common->Printf( "Loaded pk4 %s with checksum 0x%x\n", pakfile.c_str(), pak->checksum );
	}
}

/*
================
idFileSystemLocal::SetupGameDirectories

  Takes care of the correct search order.
================
*/
void idFileSystemLocal::SetupGameDirectories( const char *gameName ) {
	// setup cdpath
	if ( fs_cdpath.GetString()[0] ) {
		AddGameDirectory( fs_cdpath.GetString(), gameName );
	}

	// setup basepath
	if ( fs_basepath.GetString()[0] ) {
		AddGameDirectory( fs_basepath.GetString(), gameName );
	}

	// setup devpath
	if ( fs_devpath.GetString()[0] ) {
		AddGameDirectory( fs_devpath.GetString(), gameName );
	}

	// setup savepath
	if ( fs_savepath.GetString()[0] ) {
		AddGameDirectory( fs_savepath.GetString(), gameName );
	}

	// setup configpath
	if ( fs_configpath.GetString()[0] ) {
		AddGameDirectory( fs_configpath.GetString(), gameName );
	}
}

/*
===============
idFileSystemLocal::DropOtherGame

A directory of the game's own (fs_gamedirname) goes over "base", which has
what is missing in it. Quake 4 misses nothing, and where Doom 3's "base" is
installed beside it that is another game, whose scripts, materials and
settings have no place in this one. What is below in the save directory
stays: Quake 4's savegames were once written there.
===============
*/
void idFileSystemLocal::DropOtherGame( searchpath_t *below ) {
	searchpath_t	**end = &searchPaths;

	while ( *end && *end != below ) {
		end = &( *end )->next;
	}
	if ( !below || end == &searchPaths || !*end ) {
		return;
	}

	*end = NULL;	// of the game's own alone
	const bool whole = ReadFile( "script/doom_main.script", NULL, NULL ) <= 0 && ReadFile( "scripts/main.script", NULL, NULL ) > 0;
	*end = below;
	if ( !whole ) {
		return;
	}
	while ( *end ) {
		searchpath_t *sp = *end;

		if ( sp->dir && sp->dir->path.Icmp( fs_basepath.GetString() ) ) {
			end = &sp->next;
			continue;
		}
		*end = sp->next;
		if ( sp->pack ) {
			ClosePack( sp->pack );
		}
		delete sp->dir;
		delete sp;
	}
	ClearDirCache();
}

/*
===============
idFileSystemLocal::FollowDependencies
===============
*/
void idFileSystemLocal::FollowAddonDependencies( pack_t *pak ) {
	assert( pak );
	if ( !pak->addon_info || !pak->addon_info->depends.Num() ) {
		return;
	}
	int i, num = pak->addon_info->depends.Num();
	for ( i = 0; i < num; i++ ) {
		pack_t *deppak = GetPackForChecksum( pak->addon_info->depends[ i ], true );
		if ( deppak ) {
			// make sure it hasn't been marked for search already
			if ( !deppak->addon_search ) {
				// must clean addonChecksums as we go
				int addon_index = addonChecksums.FindIndex( deppak->checksum );
				if ( addon_index >= 0 ) {
					addonChecksums.RemoveIndex( addon_index );
				}
				deppak->addon_search = true;
				common->Printf( "Addon pk4 %s 0x%x depends on pak %s 0x%x, will be searched\n",
								pak->pakFilename.c_str(), pak->checksum,
								deppak->pakFilename.c_str(), deppak->checksum );
				FollowAddonDependencies( deppak );
			}
		} else {
			common->Printf( "Addon pk4 %s 0x%x depends on unknown pak 0x%x\n",
							pak->pakFilename.c_str(), pak->checksum, pak->addon_info->depends[ i ] );
		}
	}
}

/*
================
idFileSystemLocal::Startup
================
*/
void idFileSystemLocal::Startup( void ) {
	searchpath_t	**search;
	int				i;
	pack_t			*pak;
	int				addon_index;

	common->Printf( "----- Initializing File System -----\n" );

	if ( restartChecksums.Num() ) {
		common->Printf( "restarting in pure mode with %d pak files\n", restartChecksums.Num() );
	}
	if ( addonChecksums.Num() ) {
		common->Printf( "restarting filesystem with %d addon pak file(s) to include\n", addonChecksums.Num() );
	}

	// The stock engine only ever mounts BASE_GAMEDIR ("base") here, so an
	// install whose game data directory is named anything else (e.g.
	// "base-retail") mounts nothing and startup dies with "Couldn't load
	// default.cfg". fs_gamedirname lets the host name the directory that
	// actually holds the data; mount it in addition to "base" so both stock
	// and non-stock layouts work without relying on fs_game, which is also
	// used for mods and is overwritten by the demo fallback. It goes over
	// "base" and is what is written to: in a save directory that all games
	// share, Quake 4 (q4base) and Doom 3 (base) each have their own. What was
	// written to a "base" beside it before that is still read.
	SetupGameDirectories( BASE_GAMEDIR );
	if ( fs_gamedirname.GetString()[0] &&
		 idStr::Icmp( fs_gamedirname.GetString(), BASE_GAMEDIR ) ) {
		searchpath_t *const belowGame = searchPaths;
		SetupGameDirectories( fs_gamedirname.GetString() );
		DropOtherGame( belowGame );
	}
#if defined(BOOM3_VR)
	// The VR pack replaces weapons, their scripts and the player's: over
	// the base game, under a mod or the expansion, as it ships for Doom3Quest.
	if ( fs_vr.GetBool() ) {
		// read from, never written to: configs and saves stay with the game
		const idStr writeFolder = gameFolder;
		SetupGameDirectories( "base_vr" );
		gameFolder = writeFolder;

		// RetroArch keeps the additional hand-model pack in system/boom3.
		idStr systemPath;
		if ( Sys_GetPath( PATH_SYSTEM, systemPath ) ) {
			const idStr writeFolder = gameFolder;
			AddGameDirectory( systemPath, "boom3" );
			gameFolder = writeFolder;
		}
	}
#endif

	// fs_game_base override
	if ( fs_game_base.GetString()[0] &&
		 idStr::Icmp( fs_game_base.GetString(), BASE_GAMEDIR ) ) {
		SetupGameDirectories( fs_game_base.GetString() );
	}

	// fs_game override
	if ( fs_game.GetString()[0] &&
		 idStr::Icmp( fs_game.GetString(), BASE_GAMEDIR ) &&
		 idStr::Icmp( fs_game.GetString(), fs_game_base.GetString() ) ) {
		SetupGameDirectories( fs_game.GetString() );
	}

#if defined(BOOM3_VR)
	// and the expansion's own part of it, over the expansion
	if ( fs_vr.GetBool() && !idStr::Icmp( fs_game.GetString(), "d3xp" ) ) {
		const idStr writeFolder = gameFolder;
		SetupGameDirectories( "d3xp_vr" );
		gameFolder = writeFolder;
	}
#endif

	// currently all addons are in the search list - deal with filtering out and dependencies now
	// scan through and deal with dependencies
	search = &searchPaths;
	while ( *search ) {
		if ( !( *search )->pack || !( *search )->pack->addon ) {
			search = &( ( *search )->next );
			continue;
		}
		pak = ( *search )->pack;
		if ( fs_searchAddons.GetBool() ) {
			// when we have fs_searchAddons on we should never have addonChecksums
			assert( !addonChecksums.Num() );
			pak->addon_search = true;
			search = &( ( *search )->next );
			continue;
		}
		addon_index = addonChecksums.FindIndex( pak->checksum );
		if ( addon_index >= 0 ) {
			assert( !pak->addon_search );	// any pak getting flagged as addon_search should also have been removed from addonChecksums already
			pak->addon_search = true;
			addonChecksums.RemoveIndex( addon_index );
			FollowAddonDependencies( pak );
		}
		search = &( ( *search )->next );
	}

	// now scan to filter out addons not marked addon_search
	search = &searchPaths;
	while ( *search ) {
		if ( !( *search )->pack || !( *search )->pack->addon ) {
			search = &( ( *search )->next );
			continue;
		}
		assert( !( *search )->dir );
		pak = ( *search )->pack;
		if ( pak->addon_search ) {
			common->Printf( "Addon pk4 %s with checksum 0x%x is on the search list\n",
							pak->pakFilename.c_str(), pak->checksum );
			search = &( ( *search )->next );
		} else {
			// remove from search list, put in addons list
			searchpath_t *paksearch = *search;
			*search = ( *search )->next;
			paksearch->next = addonPaks;
			addonPaks = paksearch;
			common->Printf( "Addon pk4 %s with checksum 0x%x is on addon list\n",
							pak->pakFilename.c_str(), pak->checksum );
		}
	}

	// all addon paks found and accounted for
	assert( !addonChecksums.Num() );
	addonChecksums.Clear();	// just in case

	if ( restartChecksums.Num() ) {
		search = &searchPaths;
		while ( *search ) {
			if ( !( *search )->pack ) {
				search = &( ( *search )->next );
				continue;
			}
			if ( ( i = restartChecksums.FindIndex( ( *search )->pack->checksum ) ) != -1 ) {
				if ( i == 0 ) {
					// this pak is the next one in the pure search order
					serverPaks.Append( ( *search )->pack );
					restartChecksums.RemoveIndex( 0 );
					if ( !restartChecksums.Num() ) {
						break; // early out, we're done
					}
					search = &( ( *search )->next );
					continue;
				} else {
					// this pak will be on the pure list, but order is not right yet
					searchpath_t	*aux;
					aux = ( *search )->next;
					if ( !aux ) {
						// last of the list can't be swapped back
						if ( fs_debug.GetBool() ) {
							common->Printf( "found pure checksum %x at index %d, but the end of search path is reached\n", ( *search )->pack->checksum, i );
							idStr checks;
							checks.Clear();
							for ( i = 0; i < serverPaks.Num(); i++ ) {
								checks += va( "%p ", serverPaks[ i ] );
							}
							common->Printf( "%d pure paks - %s \n", serverPaks.Num(), checks.c_str() );
							checks.Clear();
							for ( i = 0; i < restartChecksums.Num(); i++ ) {
								checks += va( "%x ", restartChecksums[ i ] );
							}
							common->Printf( "%d paks left - %s\n", restartChecksums.Num(), checks.c_str() );
						}
						common->FatalError( "Failed to restart with pure mode restrictions for server connect" );
					}
					// put this search path at the end of the list
					searchpath_t *search_end;
					search_end = ( *search )->next;
					while ( search_end->next ) {
						search_end = search_end->next;
					}
					search_end->next = *search;
					*search = ( *search )->next;
					search_end->next->next = NULL;
					continue;
				}
			}
			// this pak is not on the pure list
			search = &( ( *search )->next );
		}
		// the list must be empty
		if ( restartChecksums.Num() ) {
			if ( fs_debug.GetBool() ) {
				idStr checks;
				checks.Clear();
				for ( i = 0; i < serverPaks.Num(); i++ ) {
					checks += va( "%p ", serverPaks[ i ] );
				}
				common->Printf( "%d pure paks - %s \n", serverPaks.Num(), checks.c_str() );
				checks.Clear();
				for ( i = 0; i < restartChecksums.Num(); i++ ) {
					checks += va( "%x ", restartChecksums[ i ] );
				}
				common->Printf( "%d paks left - %s\n", restartChecksums.Num(), checks.c_str() );
			}
			common->FatalError( "Failed to restart with pure mode restrictions for server connect" );
		}
	}

	// add our commands
	cmdSystem->AddCommand( "dir", Dir_f, CMD_FL_SYSTEM, "lists a folder", idCmdSystem::ArgCompletion_FileName );
	cmdSystem->AddCommand( "dirtree", DirTree_f, CMD_FL_SYSTEM, "lists a folder with subfolders" );
	cmdSystem->AddCommand( "path", Path_f, CMD_FL_SYSTEM, "lists search paths" );
	cmdSystem->AddCommand( "touchFile", TouchFile_f, CMD_FL_SYSTEM, "touches a file" );
	cmdSystem->AddCommand( "touchFileList", TouchFileList_f, CMD_FL_SYSTEM, "touches a list of files" );

	// print the current search paths
	Path_f( idCmdArgs() );
}

/*
=====================
idFileSystemLocal::UpdatePureServerChecksums
=====================
*/
void idFileSystemLocal::UpdatePureServerChecksums( void ) {
	searchpath_t	*search;
	int				i;
	pureStatus_t	status;

	serverPaks.Clear();
	for ( search = searchPaths; search; search = search->next ) {
		// is the element a referenced pak file?
		if ( !search->pack ) {
			continue;
		}
		status = GetPackStatus( search->pack );
		if ( status == PURE_NEVER ) {
			continue;
		}
		if ( status == PURE_NEUTRAL && !search->pack->referenced ) {
			continue;
		}
		serverPaks.Append( search->pack );
		if ( serverPaks.Num() >= MAX_PURE_PAKS ) {
			common->FatalError( "MAX_PURE_PAKS ( %d ) exceeded\n", MAX_PURE_PAKS );
		}
	}
	if ( fs_debug.GetBool() ) {
		idStr checks;
		for ( i = 0; i < serverPaks.Num(); i++ ) {
			checks += va( "%x ", serverPaks[ i ]->checksum );
		}
		common->Printf( "set pure list - %d paks ( %s)\n", serverPaks.Num(), checks.c_str() );
	}
}

/*
=====================
idFileSystemLocal::GetPackForChecksum
=====================
*/
pack_t* idFileSystemLocal::GetPackForChecksum( int checksum, bool searchAddons ) {
	searchpath_t	*search;
	for ( search = searchPaths; search; search = search->next ) {
		if ( !search->pack ) {
			continue;
		}
		if ( search->pack->checksum == checksum ) {
			return search->pack;
		}
	}
	if ( searchAddons ) {
		for ( search = addonPaks; search; search = search->next ) {
			assert( search->pack && search->pack->addon );
			if ( search->pack->checksum == checksum ) {
				return search->pack;
			}
		}
	}
	return NULL;
}

/*
===============
idFileSystemLocal::ValidateDownloadPakForChecksum
===============
*/
int idFileSystemLocal::ValidateDownloadPakForChecksum( int checksum, char path[ MAX_STRING_CHARS ] ) {
	int			i;
	idStrList	testList;
	idStr		name;
	idStr		relativePath;
	pack_t		*pak = GetPackForChecksum( checksum );

	if ( !pak ) {
		return 0;
	}

	// validate this pak for a potential download
	// ignore pak*.pk4 for download. those are reserved to distribution and cannot be downloaded
	name = pak->pakFilename;
	name.StripPath();
	if ( strstr( name.c_str(), "pak" ) == name.c_str() ) {
		common->DPrintf( "%s is not a donwloadable pak\n", pak->pakFilename.c_str() );
		return 0;
	}

	// extract a path that includes the fs_game: != OSPathToRelativePath
	testList.Append( fs_savepath.GetString() );
	testList.Append( fs_devpath.GetString() );
	testList.Append( fs_basepath.GetString() );
	testList.Append( fs_cdpath.GetString() );
	for ( i = 0; i < testList.Num(); i ++ ) {
		if ( testList[ i ].Length() && !testList[ i ].Icmpn( pak->pakFilename, testList[ i ].Length() ) ) {
			relativePath = pak->pakFilename.c_str() + testList[ i ].Length() + 1;
			break;
		}
	}
	if ( i == testList.Num() ) {
		common->Warning( "idFileSystem::ValidateDownloadPak: failed to extract relative path for %s", pak->pakFilename.c_str() );
		return 0;
	}
	idStr::Copynz( path, relativePath, MAX_STRING_CHARS );
	return pak->length;
}

/*
=====================
idFileSystemLocal::ClearPureChecksums
=====================
*/
void idFileSystemLocal::ClearPureChecksums( void ) {
	common->DPrintf( "Cleared pure server lock\n" );
	serverPaks.Clear();
}

/*
=====================
idFileSystemLocal::SetPureServerChecksums
set the pure paks according to what the server asks
if that's not possible, identify why and build an answer
can be:
  loadedFileFromDir - some files were loaded from directories instead of paks (a restart in pure pak-only is required)
  missing/wrong checksums - some pak files would need to be installed/updated (downloaded for instance)
  some pak files currently referenced are not referenced by the server
  wrong order - if the pak order doesn't match, means some stuff could have been loaded from somewhere else
server referenced files are prepended to the list if possible ( that doesn't break pureness )
DLL:
  the checksum of the pak containing the DLL is maintained seperately, the server can send different replies by OS
=====================
*/
fsPureReply_t idFileSystemLocal::SetPureServerChecksums( const int pureChecksums[ MAX_PURE_PAKS ], int missingChecksums[ MAX_PURE_PAKS ] ) {
	pack_t			*pack;
	int				i, j, imissing;
	bool			success = true;
	bool			canPrepend = true;

	imissing = 0;
	missingChecksums[ 0 ] = 0;

	if ( pureChecksums[ 0 ] == 0 ) {
		ClearPureChecksums();
		return PURE_OK;
	}

	if ( !serverPaks.Num() ) {
		// there was no pure lockdown yet - lock to what we already have
		UpdatePureServerChecksums();
	}
	i = 0; j = 0;
	while ( pureChecksums[ i ] ) {
		if ( j < serverPaks.Num() && serverPaks[ j ]->checksum == pureChecksums[ i ] ) {
			canPrepend = false; // once you start matching into the list there is no prepending anymore
			i++; j++; // the pak is matched, is in the right order, continue..
		} else {
			pack = GetPackForChecksum( pureChecksums[ i ], true );
			if ( pack && pack->addon && !pack->addon_search ) {
				// this is an addon pack, and it's not on our current search list
				// setting success to false meaning that a restart including this addon is required
				if ( fs_debug.GetBool() ) {
					common->Printf( "pak %s checksumed 0x%x is on addon list. Restart required.\n", pack->pakFilename.c_str(), pack->checksum );
				}
				success = false;
			}
			if ( pack && pack->isNew ) {
				// that's a downloaded pack, we will need to restart
				if ( fs_debug.GetBool() ) {
					common->Printf( "pak %s checksumed 0x%x is a newly downloaded file. Restart required.\n", pack->pakFilename.c_str(), pack->checksum );
				}
				success = false;
			}
			if ( pack ) {
				if ( canPrepend ) {
					// we still have a chance
					if ( fs_debug.GetBool() ) {
						common->Printf( "prepend pak %s checksumed 0x%x at index %d\n", pack->pakFilename.c_str(), pack->checksum, j );
					}
					// NOTE: there is a light possibility this adds at the end of the list if UpdatePureServerChecksums didn't set anything
					serverPaks.Insert( pack, j );
					i++; j++; // continue..
				} else {
					success = false;
					if ( fs_debug.GetBool() ) {
						// verbose the situation
						if ( serverPaks.Find( pack ) ) {
							common->Printf( "pak %s checksumed 0x%x is in the pure list at wrong index. Current index is %d, found at %d\n", pack->pakFilename.c_str(), pack->checksum, j, serverPaks.FindIndex( pack ) );
						} else {
							common->Printf( "pak %s checksumed 0x%x can't be added to pure list because of search order\n", pack->pakFilename.c_str(), pack->checksum );
						}
					}
					i++; // advance server checksums only
				}
			} else {
				// didn't find a matching checksum
				success = false;
				missingChecksums[ imissing++ ] = pureChecksums[ i ];
				missingChecksums[ imissing ] = 0;
				if ( fs_debug.GetBool() ) {
					common->Printf( "checksum not found - 0x%x\n", pureChecksums[ i ] );
				}
				i++; // advance the server checksums only
			}
		}
	}
	while ( j < serverPaks.Num() ) {
		success = false; // just in case some extra pak files are referenced at the end of our local list
		if ( fs_debug.GetBool() ) {
			common->Printf( "pak %s checksumed 0x%x is an extra reference at the end of local pure list\n", serverPaks[ j ]->pakFilename.c_str(), serverPaks[ j ]->checksum );
		}
		j++;
	}

	// we reply to missing after DLL check so it can be part of the list
	if ( imissing ) {
		return PURE_MISSING;
	}

	// one last check
	if ( loadedFileFromDir ) {
		success = false;
		if ( fs_debug.GetBool() ) {
			common->Printf( "SetPureServerChecksums: there are files loaded from dir\n" );
		}
	}
	return ( success ? PURE_OK : PURE_RESTART );
}

/*
=====================
idFileSystemLocal::GetPureServerChecksums
=====================
*/
void idFileSystemLocal::GetPureServerChecksums( int checksums[ MAX_PURE_PAKS ] ) {
	int i;

	for ( i = 0; i < serverPaks.Num(); i++ ) {
		checksums[ i ] = serverPaks[ i ]->checksum;
	}
	checksums[ i ] = 0;
}

/*
=====================
idFileSystemLocal::SetRestartChecksums
=====================
*/
void idFileSystemLocal::SetRestartChecksums( const int pureChecksums[ MAX_PURE_PAKS ] ) {
	int		i;
	pack_t	*pack;

	restartChecksums.Clear();
	i = 0;
	while ( pureChecksums[ i ] ) {
		pack = GetPackForChecksum( pureChecksums[ i ], true );
		if ( !pack ) {
			common->FatalError( "SetRestartChecksums failed: no pak for checksum 0x%x\n", pureChecksums[i] );
		}
		if ( pack->addon && addonChecksums.FindIndex( pack->checksum ) < 0 ) {
			// can't mark it pure if we're not even gonna search it :-)
			addonChecksums.Append( pack->checksum );
		}
		restartChecksums.Append( pureChecksums[ i ] );
		i++;
	}
}

/*
================
idFileSystemLocal::Init

Called only at inital startup, not when the filesystem
is resetting due to a game change
================
*/
void idFileSystemLocal::Init( void ) {
	viewsOutstanding = 0;
	// allow command line parms to override our defaults
	// we have to specially handle this, because normal command
	// line variable sets don't happen until after the filesystem
	// has already been initialized
	common->StartupVariable( "fs_basepath", false );
	common->StartupVariable( "fs_configpath", false );
	common->StartupVariable( "fs_savepath", false );
	common->StartupVariable( "fs_cdpath", false );
	common->StartupVariable( "fs_devpath", false );
	common->StartupVariable( "fs_game", false );
	common->StartupVariable( "fs_game_base", false );
	common->StartupVariable( "fs_gamedirname", false );
#if defined(BOOM3_VR)
	common->StartupVariable( "fs_vr", false );
#endif
	common->StartupVariable( "fs_copyfiles", false );
	common->StartupVariable( "fs_restrict", false );
	common->StartupVariable( "fs_searchAddons", false );

	idStr path;
	if (fs_basepath.GetString()[0] == '\0' && Sys_GetPath(PATH_BASE, path))
		fs_basepath.SetString(path);

	if (fs_savepath.GetString()[0] == '\0' && Sys_GetPath(PATH_SAVE, path))
		fs_savepath.SetString(path);

	if (fs_configpath.GetString()[0] == '\0' && Sys_GetPath(PATH_CONFIG, path))
		fs_configpath.SetString(path);

	if ( fs_devpath.GetString()[0] == '\0' ) {
#ifdef WIN32
		fs_devpath.SetString( fs_cdpath.GetString()[0] ? fs_cdpath.GetString() : fs_basepath.GetString() );
#else
		fs_devpath.SetString( fs_savepath.GetString() );
#endif
	}

	// try to start up normally
	Startup( );

	// spawn a thread to handle background file reads
	StartBackgroundDownloadThread();

	if ( ReadFile( "default.cfg", NULL, NULL ) <= 0 ) {
		// DG: the demo gamedata is in demo/ instead of base/. to make it "just work", add a fallback for that
		// An explicitly configured fs_game_base (the libretro core passes the
		// real content directory name there when the install's game data
		// directory is not literally named "base", e.g. "base-retail") must not
		// be replaced by the demo guess: doing so unmounts the only directory
		// that actually holds the game data and turns a path problem into a
		// confusing "trying again with demo/" failure. Only take the demo
		// fallback when nothing else was asked for.
		bool haveExplicitGameBase =
			( fs_gamedirname.GetString()[0] &&
			  idStr::Icmp( fs_gamedirname.GetString(), BASE_GAMEDIR ) != 0 &&
			  idStr::Icmp( fs_gamedirname.GetString(), "demo" ) != 0 ) ||
			( fs_game_base.GetString()[0] &&
			  idStr::Icmp( fs_game_base.GetString(), BASE_GAMEDIR ) != 0 &&
			  idStr::Icmp( fs_game_base.GetString(), "demo" ) != 0 );

		if ( !haveExplicitGameBase &&
			 ( fs_game.GetString()[0] == '\0' || idStr::Icmp(fs_game.GetString(), BASE_GAMEDIR) == 0 ) ) {
			common->Warning("Couldn't find default.cfg in %s/, trying again with demo/\n", BASE_GAMEDIR);
			fs_game.SetString("demo");
			fs_game_base.SetString("demo");
			Restart();
		} else {
			// if we can't find default.cfg, assume that the paths are
			// busted and error out now, rather than getting an unreadable
			// graphics screen when the font fails to load
			// Dedicated servers can run with no outside files at all
			if ( haveExplicitGameBase ) {
				common->Printf( "Searched for game data in '%s' (fs_game_base) under fs_basepath '%s'.\n",
					fs_game_base.GetString(), fs_basepath.GetString() );
			}
			common->FatalError( "Couldn't load default.cfg" );
		}
	}

	com_quake4 = ReadFile( "script/doom_main.script", NULL, NULL ) <= 0 && ReadFile( "scripts/main.script", NULL, NULL ) > 0;
	if ( com_quake4 ) {
		common->Printf( "The game data is Quake 4's\n" );
	}
}

/*
================
idFileSystemLocal::Restart
================
*/
void idFileSystemLocal::Restart( void ) {
	// free anything we currently have loaded
	Shutdown( true );

	Startup( );

	// spawn a thread to handle background file reads
	StartBackgroundDownloadThread();

	// if we can't find default.cfg, assume that the paths are
	// busted and error out now, rather than getting an unreadable
	// graphics screen when the font fails to load
	if ( ReadFile( "default.cfg", NULL, NULL ) <= 0 ) {
		common->FatalError( "Couldn't load default.cfg" );
	}
}

/*
================
idFileSystemLocal::ClosePack
================
*/
void idFileSystemLocal::ClosePack( pack_t *pack ) {
	rzip_close( pack->handle );
	delete [] pack->buildBuffer;
	if ( pack->addon_info ) {
		pack->addon_info->mapDecls.DeleteContents( true );
		delete pack->addon_info;
	}
	delete pack;
}

/*
================
idFileSystemLocal::Shutdown

Frees all resources and closes all files
================
*/
void idFileSystemLocal::Shutdown( bool reloading ) {
	searchpath_t *sp, *next, *loop;

	if ( viewsOutstanding > 0 ) {
		// closing the paks unmaps them under every outstanding borrow -
		// this is the dangling-pointer bug announcing itself instead of
		// corrupting silently. The holder failed to release before the
		// filesystem went down.
		common->Warning( "idFileSystemLocal::Shutdown: %d file view(s) still borrowed - dangling pointers ahead", viewsOutstanding );
	}
	viewsOutstanding = 0;

	// every read still in flight completes here, before its pak is closed
	workpool_stop();
	ClearPrefetches();
	StopBackgroundDownloadThread();
	// the reader is joined: the slots still out are back now
	ReclaimPrefetches();
	ReapOrphans( true );
	if ( !reloading ) {
		rzip_drain_pool();
	}
#ifdef HAVE_THREADS
	if ( backgroundReady && !reloading ) {
		retro_spsc_free( &backgroundRequests );
		retro_spsc_free( &backgroundResults );
		retro_eventcount_free( &backgroundWake );
		backgroundReady = false;
	}
#endif

	gameFolder.Clear();

	serverPaks.Clear();
	if ( !reloading ) {
		restartChecksums.Clear();
		addonChecksums.Clear();
	}
	loadedFileFromDir = false;

	ClearDirCache();

	// free everything - loop through searchPaths and addonPaks
	for ( loop = searchPaths; loop; loop == searchPaths ? loop = addonPaks : loop = NULL ) {
		for ( sp = loop; sp; sp = next ) {
			next = sp->next;

			if ( sp->pack ) {
				ClosePack( sp->pack );
			}
			if ( sp->dir ) {
				delete sp->dir;
			}
			delete sp;
		}
	}

	// any FS_ calls will now be an error until reinitialized
	searchPaths = NULL;
	addonPaks = NULL;

	cmdSystem->RemoveCommand( "path" );
	cmdSystem->RemoveCommand( "dir" );
	cmdSystem->RemoveCommand( "dirtree" );
	cmdSystem->RemoveCommand( "touchFile" );

	mapDict.Clear();
}

/*
================
idFileSystemLocal::IsInitialized
================
*/
bool idFileSystemLocal::IsInitialized( void ) const {
	return ( searchPaths != NULL );
}


/*
=================================================================================

Opening files

=================================================================================
*/

/*
===========
idFileSystemLocal::FileAllowedFromDir
===========
*/
bool idFileSystemLocal::FileAllowedFromDir( const char *path ) {
	unsigned int l;

	l = strlen( path );

	if ( !strcmp( path + l - 4, ".cfg" )		// for config files
		|| !strcmp( path + l - 4, ".dat" )		// for journal files
		|| !strcmp( path + l - 4, ".dll" )		// dynamic modules are handled a different way for pure
		|| !strcmp( path + l - 3, ".so" )
		|| ( l > 6 && !strcmp( path + l - 6, ".dylib" ) )
		|| ( l > 10 && !strcmp( path + l - 10, ".scriptcfg" ) )	// configuration script, such as map cycle
#if ID_PURE_ALLOWDDS
		 || !strcmp( path + l - 4, ".dds" )
#endif
		 ) {
		// note: cd and xp keys, as well as config.spec are opened through an explicit OS path and don't hit this
		return true;
	}
	// savegames
	if ( strstr( path, "savegames" ) == path &&
		( !strcmp( path + l - 4, ".tga" ) || !strcmp( path + l -4, ".txt" ) || !strcmp( path + l - 5, ".save" ) ) ) {
		return true;
	}
	// screen shots
	if ( strstr( path, "screenshots" ) == path && !strcmp( path + l - 4, ".tga" ) ) {
		return true;
	}
	// objective tgas
	if ( strstr( path, "maps/game" ) == path &&
		!strcmp( path + l - 4, ".tga" ) ) {
		return true;
	}
	// splash screens extracted from addons
	if ( strstr( path, "guis/assets/splash/addon" ) == path &&
		 !strcmp( path + l -4, ".tga" ) ) {
		return true;
	}

	return false;
}

/*
===========
idFileSystemLocal::GetPackStatus
===========
*/
pureStatus_t idFileSystemLocal::GetPackStatus( pack_t *pak ) {
	int				i, l, hashindex;
	fileInPack_t	*file;
	bool			abrt;
	idStr			name;

	if ( pak->pureStatus != PURE_UNKNOWN ) {
		return pak->pureStatus;
	}

	// check content for PURE_NEVER
	i = 0;
	file = pak->buildBuffer;
	for ( hashindex = 0; hashindex < FILE_HASH_SIZE; hashindex++ ) {
		abrt = false;
		file = pak->hashTable[ hashindex ];
		while ( file ) {
			abrt = true;
			l = file->name.Length();
			for ( int j = 0; pureExclusions[j].func != NULL; j++ ) {
				if ( pureExclusions[j].func( pureExclusions[j], l, file->name ) ) {
					abrt = false;
					break;
				}
			}
			if ( abrt ) {
				common->DPrintf( "pak '%s' candidate for pure: '%s'\n", pak->pakFilename.c_str(), file->name.c_str() );
				break;
			}
			file = file->next;
			i++;
		}
		if ( abrt ) {
			break;
		}
	}
	if ( i == pak->numfiles ) {
		pak->pureStatus = PURE_NEVER;
		return PURE_NEVER;
	}

	// check pak name for PURE_ALWAYS
	pak->pakFilename.ExtractFileName( name );
	if ( !name.IcmpPrefixPath( "pak" ) ) {
		pak->pureStatus = PURE_ALWAYS;
		return PURE_ALWAYS;
	}

	pak->pureStatus = PURE_NEUTRAL;
	return PURE_NEUTRAL;
}

/*
===========
idFileSystemLocal::ReadFileFromZip
===========
*/
idFile_InZip * idFileSystemLocal::ReadFileFromZip( pack_t *pak, fileInPack_t *pakFile, const char *relativePath ) {
	// relativePath == pakFile->name according to FilenameCompare()
	// pakFile->Pos is position of that file within the zip

	/*
	   rzip_file_open reads only the immutable parsed directory and, in
	   unmapped mode, opens its own RFILE - so concurrent opens on one
	   pak need no lock in either mode. The critical section that
	   serialized minizip's shared-handle SetOffset+ReOpen pair is gone
	   with the shared handle itself; under the mapped fast path an
	   "open" is a 30-byte local-header parse over the mapping.
	*/
	if ( locateOnly ) {
		locatedPak = pak->handle;
		locatedIndex = (int)pakFile->pos;
		return NULL;
	}

	rzip_file_t *uf = rzip_file_open( pak->handle, (int)pakFile->pos );
	if ( uf == NULL ) {
		common->FatalError( "Couldn't open %s in %s, entry %llu", relativePath, pak->pakFilename.c_str(), pakFile->pos );
	}
	const rzip_entry_t *entry = rzip_entry_at( pak->handle, (int)pakFile->pos );
	ioPakOpens++;

	// create idFile_InZip and set fields accordingly
	idFile_InZip *file = new idFile_InZip();
	file->z = uf;
	file->name = relativePath;
	file->fullPath = pak->pakFilename + "/" + relativePath;
	file->zipFilePos = pakFile->pos;
	file->fileSize = (int)entry->uncompressedSize;

	return file;
}

/*
=================
idFileSystemLocal::GetFileView / ReleaseFileView

Resolution reuses the one true search path walk: open the file the
normal way, ask the idFile whether its backing store can hand the
whole content out as a stable pointer (idFile_InZip over a mapped
stored pak entry says yes), and close the handle - the borrow's
lifetime is the PAK's, not the file object's, so the close is safe
and the fallback costs one open/close, cheap under a mapping.
=================
*/
const void *idFileSystemLocal::GetFileView( const char *relativePath, int *len, ID_TIME_T *timestamp ) {
	Mem_EngineScope();
	if ( len ) {
		*len = 0;
	}
	if ( timestamp ) {
		*timestamp = FILE_NOT_FOUND_TIMESTAMP;
	}
	if ( prefetchCount ) {
		// only files that cannot be borrowed are prefetched: skip the open
		prefetch_t *p = FindPrefetch( relativePath );
		if ( p ) {
			if ( timestamp ) {
				*timestamp = p->timestamp;
			}
			return NULL;
		}
	}
	idFile *f = OpenFileRead( relativePath );
	if ( f == NULL ) {
		return NULL;
	}
	if ( timestamp ) {
		*timestamp = f->Timestamp();   // parity with ReadFile's reporting
	}
	int n = 0;
	const void *view = f->MapView( &n );
	CloseFile( f );
	if ( view == NULL ) {
		return NULL;
	}
	if ( len ) {
		*len = n;
	}
	viewsOutstanding++;
	ioViewHits++;
	return view;
}

void idFileSystemLocal::ReleaseFileView( const void *data ) {
	if ( data == NULL ) {
		return;
	}
	if ( viewsOutstanding <= 0 ) {
		common->Warning( "idFileSystemLocal::ReleaseFileView: release without a borrow" );
		return;
	}
	viewsOutstanding--;
}

/*
===========
idFileSystemLocal::OpenFileReadFlags

Finds the file in the search path, following search flag recommendations
Returns filesize and an open FILE pointer.
Used for streaming data out of either a
separate file or a ZIP file.
===========
*/
idFile *idFileSystemLocal::OpenFileReadFlags( const char *relativePath, int searchFlags, pack_t **foundInPak, bool allowCopyFiles, const char* gamedir ) {
	Mem_EngineScope();
	searchpath_t *	search;
	idStr			netpath;
	pack_t *		pak;
	fileInPack_t *	pakFile;
	directory_t *	dir;
	int				hash;
	RFILE *			fp;

	if ( !searchPaths ) {
		common->FatalError( "Filesystem call made without initialization\n" );
	}

	if ( !relativePath ) {
		common->FatalError( "idFileSystemLocal::OpenFileRead: NULL 'relativePath' parameter passed\n" );
	}

	if ( foundInPak ) {
		*foundInPak = NULL;
	}

	// qpaths are not supposed to have a leading slash
	if ( relativePath[0] == '/' || relativePath[0] == '\\' ) {
		relativePath++;
	}

	// make absolutely sure that it can't back up the path.
	// The searchpaths do guarantee that something will always
	// be prepended, so we don't need to worry about "c:" or "//limbo"
	if ( strstr( relativePath, ".." ) || strstr( relativePath, "::" ) ) {
		return NULL;
	}

	// edge case
	if ( relativePath[0] == '\0' ) {
		return NULL;
	}

	// make sure the doomkey file is only readable by game at initialization
	// any other time the key should only be accessed in memory using the provided functions
	if( common->IsInitialized() && ( idStr::Icmp( relativePath, CDKEY_FILE ) == 0 || idStr::Icmp( relativePath, XPKEY_FILE ) == 0 ) ) {
		return NULL;
	}

	//
	// search through the path, one element at a time
	//

	hash = HashFileName( relativePath );

	for ( search = searchPaths; search; search = search->next ) {
		if ( search->dir && ( searchFlags & FSFLAG_SEARCH_DIRS ) ) {
			// check a file in the directory tree

			// if we are running restricted, the only files we
			// will allow to come from the directory are .cfg files
			if ( fs_restrict.GetBool() || serverPaks.Num() ) {
				if ( !FileAllowedFromDir( relativePath ) ) {
					continue;
				}
			}

			dir = search->dir;

			if(gamedir && strlen(gamedir)) {
				if(dir->gamedir != gamedir) {
					continue;
				}
			}

			netpath = BuildOSPath( dir->path, dir->gamedir, relativePath );
			fp = OpenOSFileCorrectName( netpath, "rb" );
			if ( !fp ) {
				continue;
			}

			idFile_Permanent *file = new idFile_Permanent();
			file->o = fp;
			file->name = relativePath;
			file->fullPath = netpath;
			file->mode = ( 1 << FS_READ );
			file->fileSize = DirectFileLength( file->o );
			if ( fs_debug.GetInteger() ) {
				common->Printf( "idFileSystem::OpenFileRead: %s (found in '%s/%s')\n", relativePath, dir->path.c_str(), dir->gamedir.c_str() );
			}

			if ( !loadedFileFromDir && !FileAllowedFromDir( relativePath ) ) {
				if ( restartChecksums.Num() ) {
					common->FatalError( "'%s' loaded from directory: Failed to restart with pure mode restrictions for server connect", relativePath );
				}
				common->DPrintf( "filesystem: switching to pure mode will require a restart. '%s' loaded from directory.\n", relativePath );
				loadedFileFromDir = true;
			}

			// if fs_copyfiles is set
			if ( allowCopyFiles && fs_copyfiles.GetInteger() ) {

				idStr copypath;
				idStr name;
				copypath = BuildOSPath( fs_savepath.GetString(), dir->gamedir, relativePath );
				netpath.ExtractFileName( name );
				copypath.StripFilename( );
				copypath += PATHSEPERATOR_STR;
				copypath += name;

				bool isFromCDPath = !dir->path.Cmp( fs_cdpath.GetString() );
				bool isFromSavePath = !dir->path.Cmp( fs_savepath.GetString() );
				bool isFromBasePath = !dir->path.Cmp( fs_basepath.GetString() );

				switch ( fs_copyfiles.GetInteger() ) {
					case 1:
						// copy from cd path only
						if ( isFromCDPath ) {
							CopyFile( netpath, copypath );
						}
						break;
					case 2:
						// from cd path + timestamps
						if ( isFromCDPath ) {
							CopyFile( netpath, copypath );
						} else if ( isFromSavePath || isFromBasePath ) {
							idStr sourcepath;
							sourcepath = BuildOSPath( fs_cdpath.GetString(), dir->gamedir, relativePath );
							RFILE *f1 = OpenOSFile( sourcepath, "r" );
							if ( f1 ) {
								ID_TIME_T t1 = Sys_FileTimeStampPath( sourcepath );
								filestream_close( f1 );
								RFILE *f2 = OpenOSFile( copypath, "r" );
								if ( f2 ) {
									ID_TIME_T t2 = Sys_FileTimeStampPath( copypath );
									filestream_close( f2 );
									if ( t1 > t2 ) {
										CopyFile( sourcepath, copypath );
									}
								}
							}
						}
						break;
					case 3:
						if ( isFromCDPath || isFromBasePath ) {
							CopyFile( netpath, copypath );
						}
						break;
					case 4:
						if ( isFromCDPath && !isFromBasePath ) {
							CopyFile( netpath, copypath );
						}
						break;
				}
			}

			return file;
		} else if ( search->pack && ( searchFlags & FSFLAG_SEARCH_PAKS ) ) {

			if ( !search->pack->hashTable[hash] ) {
				continue;
			}

			// disregard if it doesn't match one of the allowed pure pak files
			if ( serverPaks.Num() ) {
				GetPackStatus( search->pack );
				if ( search->pack->pureStatus != PURE_NEVER && !serverPaks.Find( search->pack ) ) {
					continue; // not on the pure server pak list
				}
			}

			// look through all the pak file elements
			pak = search->pack;
			for ( pakFile = pak->hashTable[hash]; pakFile; pakFile = pakFile->next ) {
				// case and separator insensitive comparisons
				if ( !FilenameCompare( pakFile->name, relativePath ) ) {
					idFile_InZip *file = ReadFileFromZip( pak, pakFile, relativePath );

					if ( foundInPak ) {
						*foundInPak = pak;
					}

					if ( !pak->referenced && !( searchFlags & FSFLAG_PURE_NOREF ) ) {
						// mark this pak referenced
						if ( fs_debug.GetInteger( ) ) {
							common->Printf( "idFileSystem::OpenFileRead: %s -> adding %s to referenced paks\n", relativePath, pak->pakFilename.c_str() );
						}
						pak->referenced = true;
					}

					if ( fs_debug.GetInteger( ) ) {
						common->Printf( "idFileSystem::OpenFileRead: %s (found in '%s')\n", relativePath, pak->pakFilename.c_str() );
					}
					return file;
				}
			}
		}
	}

	if ( searchFlags & FSFLAG_SEARCH_ADDONS ) {
		for ( search = addonPaks; search; search = search->next ) {
			assert( search->pack );
			fileInPack_t	*pakFile;
			pak = search->pack;
			for ( pakFile = pak->hashTable[hash]; pakFile; pakFile = pakFile->next ) {
				if ( !FilenameCompare( pakFile->name, relativePath ) ) {
					idFile_InZip *file = ReadFileFromZip( pak, pakFile, relativePath );
					if ( foundInPak ) {
						*foundInPak = pak;
					}
					// we don't toggle pure on paks found in addons - they can't be used without a reloadEngine anyway
					if ( fs_debug.GetInteger( ) ) {
						common->Printf( "idFileSystem::OpenFileRead: %s (found in addon pk4 '%s')\n", relativePath, search->pack->pakFilename.c_str() );
					}
					return file;
				}
			}
		}
	}

	if ( fs_debug.GetInteger( ) ) {
		common->Printf( "Can't find %s\n", relativePath );
	}

	return NULL;
}

/*
===========
idFileSystemLocal::OpenFileRead
===========
*/
idFile *idFileSystemLocal::OpenFileRead( const char *relativePath, bool allowCopyFiles, const char* gamedir ) {
	return OpenFileReadFlags( relativePath, FSFLAG_SEARCH_DIRS | FSFLAG_SEARCH_PAKS, NULL, allowCopyFiles, gamedir );
}

/*
===========
idFileSystemLocal::OpenFileWrite
===========
*/
idFile *idFileSystemLocal::OpenFileWrite( const char *relativePath, const char *basePath ) {
	const char *path;
	idStr OSpath;
	idFile_Permanent *f;

	if ( !searchPaths ) {
		common->FatalError( "Filesystem call made without initialization\n" );
	}

	path = cvarSystem->GetCVarString( basePath );
	if ( !path[0] ) {
		path = fs_savepath.GetString();
	}

	OSpath = BuildOSPath( path, gameFolder, relativePath );

	if ( fs_debug.GetInteger() ) {
		common->Printf( "idFileSystem::OpenFileWrite: %s\n", OSpath.c_str() );
	}

	// if the dir we are writing to is in our current list, it will be outdated
	// so just flush everything
	ClearDirCache();

	common->DPrintf( "writing to: %s\n", OSpath.c_str() );
	CreateOSPath( OSpath );

	f = new idFile_Permanent();
	f->o = OpenOSFile( OSpath, "wb" );
	if ( !f->o ) {
		delete f;
		return NULL;
	}
	f->name = relativePath;
	f->fullPath = OSpath;
	f->mode = ( 1 << FS_WRITE );
	f->handleSync = false;
	f->fileSize = 0;

	return f;
}

/*
===========
idFileSystemLocal::OpenExplicitFileRead
===========
*/
idFile *idFileSystemLocal::OpenExplicitFileRead( const char *OSPath ) {
	idFile_Permanent *f;

	if ( !searchPaths ) {
		common->FatalError( "Filesystem call made without initialization\n" );
	}

	if ( fs_debug.GetInteger() ) {
		common->Printf( "idFileSystem::OpenExplicitFileRead: %s\n", OSPath );
	}

	common->DPrintf( "idFileSystem::OpenExplicitFileRead - reading from: %s\n", OSPath );

	f = new idFile_Permanent();
	f->o = OpenOSFile( OSPath, "rb" );
	if ( !f->o ) {
		delete f;
		return NULL;
	}
	f->name = OSPath;
	f->fullPath = OSPath;
	f->mode = ( 1 << FS_READ );
	f->handleSync = false;
	f->fileSize = DirectFileLength( f->o );

	return f;
}

/*
===========
idFileSystemLocal::OpenExplicitFileWrite
===========
*/
idFile *idFileSystemLocal::OpenExplicitFileWrite( const char *OSPath ) {
	idFile_Permanent *f;

	if ( !searchPaths ) {
		common->FatalError( "Filesystem call made without initialization\n" );
	}

	if ( fs_debug.GetInteger() ) {
		common->Printf( "idFileSystem::OpenExplicitFileWrite: %s\n", OSPath );
	}

	common->DPrintf( "writing to: %s\n", OSPath );
	CreateOSPath( OSPath );

	f = new idFile_Permanent();
	f->o = OpenOSFile( OSPath, "wb" );
	if ( !f->o ) {
		delete f;
		return NULL;
	}
	f->name = OSPath;
	f->fullPath = OSPath;
	f->mode = ( 1 << FS_WRITE );
	f->handleSync = false;
	f->fileSize = 0;

	return f;
}

/*
===========
idFileSystemLocal::OpenFileAppend
===========
*/
idFile *idFileSystemLocal::OpenFileAppend( const char *relativePath, bool sync, const char *basePath ) {
	const char *path;
	idStr OSpath;
	idFile_Permanent *f;

	if ( !searchPaths ) {
		common->FatalError( "Filesystem call made without initialization\n" );
	}

	path = cvarSystem->GetCVarString( basePath );
	if ( !path[0] ) {
		path = fs_savepath.GetString();
	}

	OSpath = BuildOSPath( path, gameFolder, relativePath );
	CreateOSPath( OSpath );

	if ( fs_debug.GetInteger() ) {
		common->Printf( "idFileSystem::OpenFileAppend: %s\n", OSpath.c_str() );
	}

	f = new idFile_Permanent();
	f->o = OpenOSFile( OSpath, "ab" );
	if ( !f->o ) {
		delete f;
		return NULL;
	}
	f->name = relativePath;
	f->fullPath = OSpath;
	f->mode = ( 1 << FS_WRITE ) + ( 1 << FS_APPEND );
	f->handleSync = sync;
	f->fileSize = DirectFileLength( f->o );

	return f;
}

/*
================
idFileSystemLocal::OpenFileByMode
================
*/
idFile *idFileSystemLocal::OpenFileByMode( const char *relativePath, fsMode_t mode ) {
	if ( mode == FS_READ ) {
		return OpenFileRead( relativePath );
	}
	if ( mode == FS_WRITE ) {
		return OpenFileWrite( relativePath );
	}
	if ( mode == FS_APPEND ) {
		return OpenFileAppend( relativePath, true );
	}
	common->FatalError( "idFileSystemLocal::OpenFileByMode: bad mode" );
	return NULL;
}

/*
==============
idFileSystemLocal::CloseFile
==============
*/
void idFileSystemLocal::CloseFile( idFile *f ) {
	if ( !searchPaths ) {
		common->FatalError( "Filesystem call made without initialization\n" );
	}
	delete f;
}


/*
=================================================================================

back ground loading

=================================================================================
*/

/*
===================
idFileSystemLocal::BackgroundRead

The read itself, on whichever thread does it. Uses the low level read
functions: the idFile ones count bytes on the filesystem and can reach
the engine's heap and console, none of which the reader may touch. See
bgread_read for the chunking that lets a cancel or the reader's exit
take effect mid-file.
===================
*/
void idFileSystemLocal::BackgroundRead( backgroundRead_t &r, retro_atomic_int_t *stop ) {
	if ( r.write ) {
		bgread_write( r.osFile, r.bgl->file.buffer, r.bgl->file.length, &r.bytes, stop );
		return;
	}
	bgread_read( r.osFile, r.zipFile, r.bgl->file.buffer, r.bgl->file.length, &r.bytes, r.cancel, stop );
}

/*
===================
BackgroundDownloadThread

Reads files, pak entries included, from a background thread.

Takes requests off backgroundRequests, reads, and hands each one back on
backgroundResults. The request belongs to this thread between those two
points and to the main thread outside them; retro_spsc publishes each
hand-off, so the buffer this thread filled is visible to the main thread
by the time it sees the request come back.

backgroundResults cannot be full here: both rings hold
MAX_BACKGROUND_READS entries and the main thread never has more than that
in flight.
===================
*/
#ifdef HAVE_THREADS
void BackgroundDownloadThread( void *parm ) {
	idFileSystemLocal *fs = (idFileSystemLocal *)parm;

	for ( ; ; ) {
		idFileSystemLocal::backgroundRead_t r;
		int key;

		if ( retro_atomic_load_acquire_int( &fs->backgroundThread_exit ) ) {
			break;
		}

		if ( retro_spsc_read_avail( &fs->backgroundRequests ) >= sizeof( r ) ) {
			retro_spsc_read( &fs->backgroundRequests, &r, sizeof( r ) );
			idFileSystemLocal::BackgroundRead( r, &fs->backgroundThread_exit );
			retro_spsc_write( &fs->backgroundResults, &r, sizeof( r ) );
			continue;
		}

		// nothing queued: park until the main thread submits or shuts down
		key = retro_eventcount_prepare_wait( &fs->backgroundWake );
		if ( retro_atomic_load_acquire_int( &fs->backgroundThread_exit )
				|| retro_spsc_read_avail( &fs->backgroundRequests ) >= sizeof( r ) ) {
			retro_eventcount_cancel_wait( &fs->backgroundWake );
			continue;
		}
		retro_eventcount_commit_wait( &fs->backgroundWake, key );
	}
}
#endif

/*
=================
idFileSystemLocal::StartBackgroundReadThread
=================
*/
void idFileSystemLocal::StartBackgroundDownloadThread() {
#ifdef HAVE_THREADS
	if ( backgroundThread.threadHandle ) {
		common->Printf( "background thread already running\n" );
		return;
	}
	if ( !backgroundReady ) {
		if ( !retro_spsc_init( &backgroundRequests, MAX_BACKGROUND_READS * sizeof( backgroundRead_t ) ) ) {
			return;
		}
		if ( !retro_spsc_init( &backgroundResults, MAX_BACKGROUND_READS * sizeof( backgroundRead_t ) ) ) {
			retro_spsc_free( &backgroundRequests );
			return;
		}
		if ( !retro_eventcount_init( &backgroundWake ) ) {
			retro_eventcount_free( &backgroundWake );
			retro_spsc_free( &backgroundResults );
			retro_spsc_free( &backgroundRequests );
			return;
		}
		backgroundReady = true;
	}
	// Without the thread (or the rings) BackgroundDownload reads in place.
	Sys_CreateThread( BackgroundDownloadThread, this, backgroundThread, "backgroundDownload" );
#endif
}

/*
=================
idFileSystemLocal::StopBackgroundDownloadThread

Joins the reader, which returns within one chunk of the read it is on,
and then finishes that read and does the ones it had not reached in
place. No request is in flight afterwards. For teardown only.
=================
*/
void idFileSystemLocal::StopBackgroundDownloadThread( void ) {
#ifdef HAVE_THREADS
	backgroundRead_t r;

	if ( backgroundThread.threadHandle ) {
		retro_atomic_store_release_int( &backgroundThread_exit, 1 );
		retro_eventcount_notify( &backgroundWake );
		Sys_DestroyThread( backgroundThread );
		retro_atomic_store_release_int( &backgroundThread_exit, 0 );
	}
	if ( !backgroundReady ) {
		return;
	}
	// the reader is joined, so both ends of both rings are ours: finish
	// the read it stopped in, then the ones it had not reached
	while ( retro_spsc_read_avail( &backgroundResults ) >= sizeof( r ) ) {
		retro_spsc_read( &backgroundResults, &r, sizeof( r ) );
		BackgroundRead( r, NULL );
		BackgroundReadDone( r );
	}
	while ( retro_spsc_read_avail( &backgroundRequests ) >= sizeof( r ) ) {
		retro_spsc_read( &backgroundRequests, &r, sizeof( r ) );
		BackgroundRead( r, NULL );
		BackgroundReadDone( r );
	}
#endif
}

/*
=================
idFileSystemLocal::QueueBackgroundRead

Hands a read to the reader thread. False, with nothing changed but the
file's position, if it cannot take it.
=================
*/
bool idFileSystemLocal::QueueBackgroundRead( backgroundDownload_t *bgl, retro_atomic_int_t *cancel, int *result, bool write ) {
	backgroundRead_t r;

	// a seek of an OS file does no I/O; a pak entry is opened at its
	// start and pays for any other position here
	if ( bgl->f->Tell() != bgl->file.position ) {
		bgl->f->Seek( bgl->file.position, FS_SEEK_SET );
	}

	if ( !backgroundThread.threadHandle || backgroundInFlight >= MAX_BACKGROUND_READS ) {
		return false;
	}
#ifndef HAVE_THREADS
	return false;
#else

	idFile_InZip *zip = dynamic_cast<idFile_InZip *>(bgl->f);
	idFile_Permanent *os = dynamic_cast<idFile_Permanent *>(bgl->f);

	r.bgl = bgl;
	r.osFile = os ? os->GetFilePtr() : NULL;
	r.zipFile = zip ? (rzip_file_t *)zip->z : NULL;
	r.cancel = cancel;
	r.result = result;
	r.bytes = 0;
	r.write = write ? 1 : 0;
	if ( !r.osFile && !r.zipFile ) {
		return false;
	}
	if ( write && !r.osFile ) {
		return false;
	}
	if ( r.zipFile ) {
		// the reader must not reach the warning sink
		rzip_file_set_quiet( r.zipFile, 1 );
	}
	retro_spsc_write( &backgroundRequests, &r, sizeof( r ) );
	backgroundInFlight++;
	retro_eventcount_notify( &backgroundWake );
	return true;
#endif
}

/*
=================
idFileSystemLocal::BackgroundDownload

Never blocks. A read the thread cannot take - no thread, or
MAX_BACKGROUND_READS already in flight - is done here instead.
=================
*/
bool idFileSystemLocal::BackgroundDownloadAvailable( void ) {
#ifdef HAVE_THREADS
	return backgroundThread.threadHandle != 0 && backgroundInFlight < MAX_BACKGROUND_READS;
#else
	return false;
#endif
}

void idFileSystemLocal::BackgroundDownload( backgroundDownload_t *bgl ) {
	if ( bgl->opcode != DLTYPE_FILE ) {
		// DLTYPE_URL: HTTP downloads are not supported by this core
		// (the libcurl multiplayer pk4 download path was removed).
		bgl->url.status = DL_FAILED;
		bgl->completed = true;
		return;
	}

	if ( QueueBackgroundRead( bgl, NULL, NULL ) ) {
		return;
	}

	bgl->f->Read( bgl->file.buffer, bgl->file.length );
	bgl->completed = true;
}

/*
=================
idFileSystemLocal::BackgroundReadDone

Takes a finished read back on the main thread: says what the reader
could not, counts the bytes as idFile::Read would have, and marks the
request completed.
=================
*/
void idFileSystemLocal::BackgroundReadDone( const backgroundRead_t &r ) {
	if ( r.zipFile ) {
		int err = rzip_file_error( r.zipFile );
		rzip_file_set_quiet( r.zipFile, 0 );
		if ( err != RZIP_ERR_NONE ) {
			common->Warning( "%s in '%s'", ( err == RZIP_ERR_CRC ) ? "CRC mismatch" : "inflate error", r.bgl->f->GetFullPath() );
		}
	}
	if ( r.result ) {
		*r.result = r.bytes;
	}
	r.bgl->completed = true;
	backgroundInFlight--;
	if ( r.write ) {
		int i;
		for ( i = 0; i < MAX_BACKGROUND_WRITES; i++ ) {
			if ( &backgroundWrites[i].bgl == r.bgl ) {
				if ( r.bytes != r.bgl->file.length ) {
					common->Warning( "background write of '%s' fell short", r.bgl->f->GetFullPath() );
				}
				CloseFile( r.bgl->f );
				Mem_Free( backgroundWrites[i].buffer );
				backgroundWrites[i].buffer = NULL;
				r.bgl->f = NULL;
				break;
			}
		}
	}
}

/*
=================
idFileSystemLocal::WriteFileInBackground

The file is opened here and the bytes go out on the reader's thread; the
main thread closes it and frees the buffer when they are back
(BackgroundReadDone). Without a thread, or with every write slot in
flight, the write happens here.
=================
*/
bool idFileSystemLocal::WriteFileInBackground( const char *relativePath, void *buffer, int size, const char *basePath ) {
	idFile *f;
	int i;

	if ( !relativePath || !buffer || size <= 0 ) {
		return false;
	}
	f = OpenFileWrite( relativePath, basePath );
	if ( !f ) {
		return false;
	}
	for ( i = 0; i < MAX_BACKGROUND_WRITES; i++ ) {
		if ( !backgroundWrites[i].buffer ) {
			break;
		}
	}
	if ( i < MAX_BACKGROUND_WRITES ) {
		backgroundWrite_t &w = backgroundWrites[i];
		w.bgl.opcode = DLTYPE_FILE;
		w.bgl.completed = false;
		w.bgl.f = f;
		w.bgl.file.position = 0;
		w.bgl.file.length = size;
		w.bgl.file.buffer = buffer;
		w.buffer = buffer;
		if ( QueueBackgroundRead( &w.bgl, NULL, NULL, true ) ) {
			return true;
		}
		w.buffer = NULL;
	}
	f->Write( buffer, size );
	CloseFile( f );
	Mem_Free( buffer );
	return true;
}

/*
=================
idFileSystemLocal::CompleteBackgroundDownloads

Marks the reads the thread has finished as completed, and frees the
prefetch slots given up on whose read is back. The completed flag is
only ever written and read on the main thread; call this before looking
at it. Runs every frame from the image loader's pump.
=================
*/
void idFileSystemLocal::CompleteBackgroundDownloads( void ) {
#ifdef HAVE_THREADS
	backgroundRead_t r;

	if ( backgroundInFlight ) {
		while ( retro_spsc_read_avail( &backgroundResults ) >= sizeof( r ) ) {
			retro_spsc_read( &backgroundResults, &r, sizeof( r ) );
			BackgroundReadDone( r );
		}
	}
	if ( prefetchAbandoned ) {
		for ( int i = 0; i < MAX_PREFETCH; i++ ) {
			prefetch_t &p = prefetches[ i ];
			if ( p.f && !p.name[ 0 ] && p.bgl.completed ) {
				FreePrefetch( p );
				prefetchAbandoned--;
			}
		}
	}
	if ( orphanCount ) {
		ReapOrphans( false );
	}
#endif
}

/*
=================
idFileSystemLocal::OrphanBackgroundDownload

A read in flight holds its record, its file and its buffer until the
reader is done with them; the owner that gives up on it leaves all three
here. A read already back is freed on the spot. The table has a slot
for every read that can be in flight, so it never overflows.
=================
*/
void idFileSystemLocal::OrphanBackgroundDownload( backgroundDownload_t *bgl ) {
	CompleteBackgroundDownloads();
	if ( !bgl->completed && orphanCount < MAX_BACKGROUND_READS ) {
		orphans[ orphanCount++ ] = bgl;
		return;
	}
	if ( !bgl->completed ) {
		// cannot happen: a table of in-flight reads; read it here then
		bgl->f->Seek( bgl->file.position, FS_SEEK_SET );
		bgl->f->Read( bgl->file.buffer, bgl->file.length );
	}
	if ( bgl->f ) {
		CloseFile( bgl->f );
	}
	Mem_Free( bgl->file.buffer );
	delete bgl;
}

void idFileSystemLocal::ReapOrphans( bool all ) {
	int i = 0;
	while ( i < orphanCount ) {
		backgroundDownload_t *bgl = orphans[ i ];
		if ( bgl->completed || all ) {
			if ( bgl->f ) {
				CloseFile( bgl->f );
			}
			Mem_Free( bgl->file.buffer );
			delete bgl;
			orphans[ i ] = orphans[ --orphanCount ];
		} else {
			i++;
		}
	}
}


/*
=================
idFileSystemLocal::FindPrefetch
=================
*/
idFileSystemLocal::prefetch_t *idFileSystemLocal::FindPrefetch( const char *relativePath ) {
	int hash = idStr::IHash( relativePath );

	for ( int i = 0; i < MAX_PREFETCH; i++ ) {
		prefetch_t &p = prefetches[ i ];
		if ( p.f && p.name[ 0 ] && p.hash == hash && !idStr::Icmp( p.name, relativePath ) ) {
			return &p;
		}
	}
	return NULL;
}

/*
=================
idFileSystemLocal::FreePrefetch

Only for a slot whose read is back.
=================
*/
void idFileSystemLocal::FreePrefetch( prefetch_t &p ) {
	CloseFile( p.f );
	if ( p.bgl.file.buffer ) {
		Mem_Free( p.bgl.file.buffer );
	}
	prefetchBytes -= p.bgl.file.length;
	prefetchCount--;
	p.bgl.file.buffer = NULL;
	p.bgl.f = NULL;
	p.f = NULL;
	p.name[ 0 ] = 0;
}

/*
=================
idFileSystemLocal::ReclaimPrefetches

Frees the slots ReadFile gave up on whose read has since come back.
=================
*/
void idFileSystemLocal::ReclaimPrefetches( void ) {
	if ( !prefetchCount ) {
		return;
	}
	CompleteBackgroundDownloads();
}

/*
=================
idFileSystemLocal::PrefetchFile
=================
*/
bool idFileSystemLocal::PrefetchFile( const char *relativePath ) {
	if ( !backgroundThread.threadHandle || !searchPaths || !relativePath || !relativePath[0] ) {
		return false;
	}
	ReclaimPrefetches();
	if ( prefetchCount >= MAX_PREFETCH || backgroundInFlight >= MAX_BACKGROUND_READS ) {
		return false;
	}
	int nameLen = strlen( relativePath );
	if ( nameLen >= (int)sizeof( prefetches[ 0 ].name ) || ( nameLen > 4 && !idStr::Icmp( relativePath + nameLen - 4, ".cfg" ) ) ) {
		// ReadFile journals config files
		return false;
	}
	if ( FindPrefetch( relativePath ) ) {
		return true;
	}

	// the open ReadFile would have done, done early
	idFile *f = OpenFileRead( relativePath, true );
	if ( !f ) {
		return false;
	}
	int len = f->Length();
	int viewLen = 0;
	if ( len <= 0 || f->MapView( &viewLen ) != NULL
			|| ( prefetchCount && prefetchBytes + len > MAX_PREFETCH_BYTES ) ) {
		// nothing to read, borrowable in place, or over the byte bound
		CloseFile( f );
		return true;
	}

	for ( int i = 0; i < MAX_PREFETCH; i++ ) {
		prefetch_t &p = prefetches[ i ];
		if ( p.f ) {
			continue;
		}
		idStr::Copynz( p.name, relativePath, sizeof( p.name ) );
		p.hash = idStr::IHash( relativePath );
		p.f = f;
		p.timestamp = f->Timestamp();
		p.bytes = 0;
		retro_atomic_store_release_int( &p.cancel, 0 );
		p.bgl.opcode = DLTYPE_FILE;
		p.bgl.f = f;
		p.bgl.file.position = 0;
		p.bgl.file.length = len;
		p.bgl.file.buffer = Mem_Alloc( len + 1 );	// + ReadFile's trailing 0
		p.bgl.completed = false;
		prefetchCount++;
		prefetchBytes += len;
		if ( !QueueBackgroundRead( &p.bgl, &p.cancel, &p.bytes ) ) {
			p.bgl.completed = true;
			FreePrefetch( p );
		}
		return true;
	}
	CloseFile( f );
	return true;
}

/*
=================
idFileSystemLocal::TakePrefetch
=================
*/
void *idFileSystemLocal::TakePrefetch( const char *relativePath, int *len, ID_TIME_T *timestamp ) {
	prefetch_t *p = prefetchCount ? FindPrefetch( relativePath ) : NULL;

	if ( !p ) {
		return NULL;
	}
	CompleteBackgroundDownloads();
	if ( p->bgl.completed && p->bytes == p->bgl.file.length ) {
		byte *buf = (byte *)p->bgl.file.buffer;
		*len = p->bgl.file.length;
		p->bgl.file.buffer = NULL;		// the caller's now
		if ( timestamp ) {
			*timestamp = p->timestamp;
		}
		FreePrefetch( *p );
		prefetchHits++;
		readCount += *len;	// counted as taken, not as the reader finishes
		loadCount++;
		loadStack++;
		buf[ *len ] = 0;
		return buf;
	}
	// Not back yet, or short: the caller reads it, the normal way, and
	// the reader is to skip it. The slot is reclaimed when it comes back.
	retro_atomic_store_release_int( &p->cancel, 1 );
	p->name[ 0 ] = 0;
	prefetchAbandoned++;
	return NULL;
}

/*
=================
idFileSystemLocal::LocatePakFile
=================
*/
int idFileSystemLocal::LocatePakFile( const char *relativePath, struct rzip_s **pak, int *index ) {
	locateOnly = true;
	locatedPak = NULL;
	idFile *f = OpenFileRead( relativePath, true );
	locateOnly = false;
	if ( f ) {
		CloseFile( f );		// a file of its own, not in a pak
		return 0;
	}
	if ( !locatedPak ) {
		return -1;
	}
	*pak = locatedPak;
	*index = locatedIndex;
	return rzip_shared_reads( locatedPak );
}

/*
=================
idFileSystemLocal::ClearPrefetches

Gives up every prefetch no ReadFile came for. Never waits: a slot still
with the reader is cancelled, which it sees within one chunk, and is
freed by CompleteBackgroundDownloads on a later frame once it is back.
=================
*/
void idFileSystemLocal::ClearPrefetches( void ) {
	if ( !prefetchCount ) {
		return;
	}
	for ( int i = 0; i < MAX_PREFETCH; i++ ) {
		prefetch_t &p = prefetches[ i ];
		if ( p.f && p.name[ 0 ] ) {
			retro_atomic_store_release_int( &p.cancel, 1 );
			p.name[ 0 ] = 0;
			prefetchAbandoned++;
		}
	}
	CompleteBackgroundDownloads();
}

/*
=================
idFileSystemLocal::PerformingCopyFiles
=================
*/
bool idFileSystemLocal::PerformingCopyFiles( void ) const {
	return fs_copyfiles.GetInteger() > 0;
}

/*
=================
idFileSystemLocal::FindPakForFileChecksum
=================
*/
pack_t *idFileSystemLocal::FindPakForFileChecksum( const char *relativePath, int findChecksum, bool bReference ) {
	searchpath_t	*search;
	pack_t			*pak;
	fileInPack_t	*pakFile;
	int				hash;
	assert( !serverPaks.Num() );
	hash = HashFileName( relativePath );
	for ( search = searchPaths; search; search = search->next ) {
		if ( search->pack && search->pack->hashTable[ hash ] ) {
			pak = search->pack;
			for ( pakFile = pak->hashTable[ hash ]; pakFile; pakFile = pakFile->next ) {
				if ( !FilenameCompare( pakFile->name, relativePath ) ) {
					idFile_InZip *file = ReadFileFromZip( pak, pakFile, relativePath );
					if ( findChecksum == GetFileChecksum( file ) ) {
						if ( fs_debug.GetBool() ) {
							common->Printf( "found '%s' with checksum 0x%x in pak '%s'\n", relativePath, findChecksum, pak->pakFilename.c_str() );
						}
						if ( bReference ) {
							pak->referenced = true;
							// FIXME: use dependencies for pak references
						}
						CloseFile( file );
						return pak;
					} else if ( fs_debug.GetBool() ) {
						common->Printf( "'%s' in pak '%s' has != checksum %x\n", relativePath, pak->pakFilename.c_str(), GetFileChecksum( file ) );
					}
					CloseFile( file );
				}
			}
		}
	}
	if ( fs_debug.GetBool() ) {
		common->Printf( "no pak file found for '%s' checksumed %x\n", relativePath, findChecksum );
	}
	return NULL;
}

/*
=================
idFileSystemLocal::GetFileChecksum
=================
*/
int idFileSystemLocal::GetFileChecksum( idFile *file ) {
	int len, ret;
	byte *buf;

	file->Seek( 0, FS_SEEK_END );
	len = file->Tell();
	file->Seek( 0, FS_SEEK_SET );
	buf = (byte *)Mem_Alloc( len );
	if ( file->Read( buf, len ) != len ) {
		common->FatalError( "Short read in idFileSystemLocal::GetFileChecksum()\n" );
	}
	ret = MD4_BlockChecksum( buf, len );
	Mem_Free( buf );
	return ret;
}

/*
=================
idFileSystemLocal::FindDLL
=================
*/
void idFileSystemLocal::FindDLL( const char *name, char _dllPath[ MAX_OSPATH ] ) {
	idFile			*dllFile = NULL;
	char			dllName[MAX_OSPATH];
	idStr			dllPath;

	sys->DLL_GetFileName( name, dllName, MAX_OSPATH );

	if (!serverPaks.Num() && Sys_GetPath(PATH_EXE, dllPath)) {
		// from executable directory first - this is handy for developement
		dllPath.StripFilename( );
		dllPath.AppendPath( dllName );
		dllFile = OpenExplicitFileRead( dllPath );
	}

	if ( !dllFile && !serverPaks.Num() )
		dllFile = OpenFileReadFlags( dllName, FSFLAG_SEARCH_DIRS );

	if ( dllFile ) {
		dllPath = dllFile->GetFullPath( );
		CloseFile( dllFile );
		dllFile = NULL;
	} else {
		dllPath = "";
	}
	idStr::snPrintf( _dllPath, MAX_OSPATH, "%s", dllPath.c_str() );
}

/*
================
idFileSystemLocal::ClearDirCache
================
*/
void idFileSystemLocal::ClearDirCache( void ) {
	int i;

	dir_cache_index = 0;
	dir_cache_count = 0;
	dir_cache_hash.Clear();
	for( i = 0; i < MAX_CACHED_DIRS; i++ ) {
		dir_cache[ i ].Clear();
	}
}

/*
===============
idFileSystemLocal::HasD3XP
===============
*/
bool idFileSystemLocal::HasD3XP( void ) {
	int			i;
	idStrList	dirs, pk4s;
	idStr		gamepath;

	if ( d3xp == -1 ) {
		return false;
	} else if ( d3xp == 1 ) {
		return true;
	}

	// check for d3xp's d3xp/pak000.pk4 in any search path
	// checking wether the pak is loaded by checksum wouldn't be enough:
	// we may have a different fs_game right now but still need to reply that it's installed
	const char	*search[4];
	idFile		*pakfile;
	search[0] = fs_savepath.GetString();
	search[1] = fs_devpath.GetString();
	search[2] = fs_basepath.GetString();
	search[3] = fs_cdpath.GetString();
	for ( i = 0; i < 4; i++ ) {
		pakfile = OpenExplicitFileRead( BuildOSPath( search[ i ], "d3xp", "pak000.pk4" ) );
		if ( pakfile ) {
			CloseFile( pakfile );
			d3xp = 1;
			return true;
		}
	}

	// if we didn't find a pk4 file then the user might have unpacked so look for default.cfg file
	// that's the old way mostly used during developement. don't think it hurts to leave it there
	ListOSFiles( fs_basepath.GetString(), "/", dirs );
	for ( i = 0; i < dirs.Num(); i++ ) {
		if ( dirs[i].Icmp( "d3xp" ) == 0 ) {

			gamepath = BuildOSPath( fs_configpath.GetString(), dirs[ i ], "default.cfg" );
			idFile* cfg = OpenExplicitFileRead(gamepath);
			if(cfg) {
				CloseFile(cfg);
				d3xp = 1;
				return true;
			}
		}
	}

	d3xp = -1;
	return false;
}

/*
===============
idFileSystemLocal::RunningD3XP
===============
*/
bool idFileSystemLocal::RunningD3XP( void ) {
	// TODO: mark the checksum of the gold XP and check for it being referenced ( for double mod support )
	// a simple fs_game check should be enough for now..
	if ( !idStr::Icmp( fs_game.GetString(), "d3xp" ) ||
		 !idStr::Icmp( fs_game_base.GetString(), "d3xp" ) ) {
		return true;
	}
	return false;
}

/*
===============
idFileSystemLocal::MakeTemporaryFile
===============
*/
idFile * idFileSystemLocal::MakeTemporaryFile( void ) {
	// libretro-common has no tmpfile() analog; create a uniquely-named
	// scratch file under the save path and open it read/write.
	static uint32_t tmpCounter = 0;
	idStr tmpPath = fs_savepath.GetString();
	tmpPath += PATHSEPERATOR_STR;
	tmpPath += va( "d3tmp_%u_%u.tmp", (unsigned)(uint32_t)Core_Milliseconds(), (unsigned)tmpCounter++ );
	RFILE *f = filestream_open( tmpPath.c_str(),
		RETRO_VFS_FILE_ACCESS_READ_WRITE,
		RETRO_VFS_FILE_ACCESS_HINT_NONE );
	if ( !f ) {
		common->Warning( "idFileSystem::MakeTemporaryFile failed: %s", strerror( errno ) );
		return NULL;
	}
	idFile_Permanent *file = new idFile_Permanent();
	file->o = f;
	file->name = "<tempfile>";
	file->fullPath = tmpPath;
	file->mode = ( 1 << FS_READ ) + ( 1 << FS_WRITE );
	file->fileSize = 0;
	return file;
}

/*
===============
idFileSystemLocal::FindFile
===============
*/
 findFile_t idFileSystemLocal::FindFile( const char *path, bool scheduleAddons ) {
	pack_t *pak;
	idFile *f = OpenFileReadFlags( path, FSFLAG_SEARCH_DIRS | FSFLAG_SEARCH_PAKS | FSFLAG_SEARCH_ADDONS, &pak );
	if ( !f ) {
		return FIND_NO;
	}
	if ( !pak ) {
		// found in FS, not even in paks
		return FIND_YES;
	}
	// marking addons for inclusion on reload - may need to do that even when already in the search path
	if ( scheduleAddons && pak->addon && addonChecksums.FindIndex( pak->checksum ) < 0 ) {
		addonChecksums.Append( pak->checksum );
	}
	// an addon that's not on search list yet? that will require a restart
	if ( pak->addon && !pak->addon_search ) {
		delete f;
		return FIND_ADDON;
	}
	delete f;
	return FIND_YES;
}

/*
===============
idFileSystemLocal::GetNumMaps
account for actual decls and for addon maps
===============
*/
int idFileSystemLocal::GetNumMaps() {
	int				i;
	searchpath_t	*search = NULL;
	int				ret = declManager->GetNumDecls( DECL_MAPDEF );

	// add to this all addon decls - coming from all addon packs ( searched or not )
	for ( i = 0; i < 2; i++ ) {
		if ( i == 0 ) {
			search = searchPaths;
		} else if ( i == 1 ) {
			search = addonPaks;
		}
		for ( ; search ; search = search->next ) {
			if ( !search->pack || !search->pack->addon || !search->pack->addon_info ) {
				continue;
			}
			ret += search->pack->addon_info->mapDecls.Num();
		}
	}
	return ret;
}

/*
===============
idFileSystemLocal::GetMapDecl
retrieve the decl dictionary, add a 'path' value
===============
*/
const idDict * idFileSystemLocal::GetMapDecl( int idecl ) {
	int						i;
	const idDecl			*mapDecl;
	const idDeclEntityDef	*mapDef;
	int						numdecls = declManager->GetNumDecls( DECL_MAPDEF );
	searchpath_t			*search = NULL;

	if ( idecl < numdecls ) {
		mapDecl = declManager->DeclByIndex( DECL_MAPDEF, idecl );
		mapDef = static_cast<const idDeclEntityDef *>( mapDecl );
		if ( !mapDef ) {
			common->Error( "idFileSystemLocal::GetMapDecl %d: not found\n", idecl );
		}
		mapDict = mapDef->dict;
		mapDict.Set( "path", mapDef->GetName() );
		return &mapDict;
	}
	idecl -= numdecls;
	for ( i = 0; i < 2; i++ ) {
		if ( i == 0 ) {
			search = searchPaths;
		} else if ( i == 1 ) {
			search = addonPaks;
		}
		for ( ; search ; search = search->next ) {
			if ( !search->pack || !search->pack->addon || !search->pack->addon_info ) {
				continue;
			}
			// each addon may have a bunch of map decls
			if ( idecl < search->pack->addon_info->mapDecls.Num() ) {
				mapDict = *search->pack->addon_info->mapDecls[ idecl ];
				return &mapDict;
			}
			idecl -= search->pack->addon_info->mapDecls.Num();
			assert( idecl >= 0 );
		}
	}
	return NULL;
}

/*
===============
idFileSystemLocal::FindMapScreenshot
===============
*/
void idFileSystemLocal::FindMapScreenshot( const char *path, char *buf, int len ) {
	idFile	*file;
	idStr	mapname = path;

	mapname.StripPath();
	mapname.StripFileExtension();

	idStr::snPrintf( buf, len, "guis/assets/splash/%s.tga", mapname.c_str() );
	if ( ReadFile( buf, NULL, NULL ) == -1 ) {
		// try to extract from an addon
		file = OpenFileReadFlags( buf, FSFLAG_SEARCH_ADDONS );
		if ( file )
		{
			// save it out to an addon splash directory
			int dlen = file->Length();
			char *data = new char[ dlen ];
			file->Read( data, dlen );
			CloseFile( file );
			idStr::snPrintf( buf, len, "guis/assets/splash/addon/%s.tga", mapname.c_str() );
			WriteFile( buf, data, dlen );
			delete[] data;
		}
		else
			idStr::Copynz( buf, "guis/assets/splash/pdtempa", len );
	}
}
