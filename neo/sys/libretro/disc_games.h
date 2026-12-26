/* disc_games.h -- what disc.c looks for: a directory of the name that a game
 * has where it is installed, with packs in it. The first that is there is
 * played, where none is asked for. */

#ifndef DISC_GAMES_H
#define DISC_GAMES_H

#define DISC_CORE	"boom3"
#define DISC_PACK	".pk4"
/* It is the frontend of vfs_hybrid.c's then, which has the disk's own files
 * read as they are */
#define DISC_APART	1

static const struct
{
	const char *dir;
	const char *need[2];	/* one of these has to be there */
	const char *with;	/* the game that it adds to */
	const char *mark;	/* what one of its packs has in it, and no other game's */
} disc_games[] =
{
	{ "base", { "pak000.pk4", "demo00.pk4" }, NULL, "maps/game/mars_city1." },
	{ "q4base", { "pak001.pk4", NULL }, NULL, "maps/game/airdefense1." },
	{ "demo", { "demo00.pk4", NULL }, NULL, "maps/game/demo_mars_city1." },
	{ "d3xp", { "pak000.pk4", NULL }, "base", "maps/game/erebus1." }
};

#endif
