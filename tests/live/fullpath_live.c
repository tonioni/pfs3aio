/* LIVE @src directory.c @func GetFullPath
 *
 * A path behind its volume: directories by name, "/" is the one above, the last part
 * is the name of the object. What cannot be followed ends with an error, and for a
 * soft link and a missing directory with the part of the path that is left. A colon in
 * it is no name: without an error Rename would rename nothing and tell success.
 */
#include <stdio.h>
#include <string.h>
#include "live.h"

#define ENTER(x)
#define ERROR_IS_SOFT_LINK 233
typedef UBYTE *STRPTR;
typedef LONG COUNT;
struct volumedata { int dummy; };
struct dirblock { struct volumedata *volume; };
/* depth: 0 the root, 1 and more a directory below it, 99 a file */
union objectinfo { struct { int depth; struct volumedata *volume; } volume; struct { int depth; struct dirblock *dirblock; } file; };
typedef struct { char *unparsed; } globaldata;
#define IsVolume(o) (!(o).volume.depth)
#define IsFile(o) ((o).volume.depth == 99)
#define IsDelFile(o) FALSE
#define IsDelDir(o) FALSE

static struct volumedata vol;
static struct dirblock blk = { &vol };
static BOOL present;

static void at(union objectinfo *o, int depth)
{
	o->file.depth = depth;
	if (depth)
		o->file.dirblock = &blk;
	else
		o->volume.volume = &vol;
}
static BOOL GetRoot(union objectinfo *o, globaldata *g) { (void)g; at(o, 0); return TRUE; }
static BOOL CheckVolume(struct volumedata *v, BOOL write, SIPTR *error, globaldata *g)
{
	(void)write; (void)g;
	CHECK(v == &vol, "another volume is asked for");
	*error = present ? *error : ERROR_DEVICE_NOT_MOUNTED;
	return present;
}
/* every directory has a directory "d", a file "f" and a soft link "link" */
static BOOL GetDir(STRPTR name, union objectinfo *o, SIPTR *error, globaldata *g)
{
	const char *n = (const char *)name;

	(void)g;
	if (!strcmp(n, "d")) { at(o, o->file.depth + 1); return TRUE; }
	*error = !strcmp(n, "f") ? ERROR_OBJECT_WRONG_TYPE : !strcmp(n, "link") ? ERROR_IS_SOFT_LINK : ERROR_OBJECT_NOT_FOUND;
	return FALSE;
}
static BOOL GetParentOf(union objectinfo *o, SIPTR *error, globaldata *g) { (void)error; (void)g; at(o, o->file.depth - 1); return TRUE; }

#include "gen/GetFullPath.c"

int main(void)
{
	static const struct { int from; const char *path, *name; int depth; LONG error; const char *left; } t[] = {
		{ 0, "a", "a", 0 }, { 0, "", "", 0 }, { 0, "d/a", "a", 1 }, { 1, "d/d/a", "a", 3 }, { 0, "d/", "", 1 }, { 1, "/a", "a", 0 }, { 0, "d//a", "a", 0 }, { 3, "//d/a", "a", 2 },
		{ 0, "/a", NULL, 0, ERROR_OBJECT_NOT_FOUND, "/a" }, { 0, "d/x/a", NULL, 0, ERROR_OBJECT_NOT_FOUND, "x/a" }, { 0, "d/link/b/c", NULL, 0, ERROR_IS_SOFT_LINK, "/b/c" },
		{ 0, "f/a", NULL, 0, ERROR_OBJECT_WRONG_TYPE }, { 99, "a", NULL, 0, ERROR_OBJECT_WRONG_TYPE },
		{ 0, "b:c", NULL, 0, ERROR_INVALID_COMPONENT_NAME }, { 0, ":", NULL, 0, ERROR_INVALID_COMPONENT_NAME }, { 0, "d/b:", NULL, 0, ERROR_INVALID_COMPONENT_NAME } };

	present = TRUE;
	for (int i = 0; i < (int)(sizeof(t) / sizeof(*t)); i++)
	{
		union objectinfo base, full;
		globaldata g = { "old" };
		SIPTR error = 0;
		char path[20];
		UBYTE *r;

		strcpy(path, t[i].path);
		at(&base, t[i].from);
		r = GetFullPath(t[i].from ? &base : NULL, (STRPTR)path, &full, &error, &g);
		CHECK((r ? t[i].name && !strcmp((char *)r, t[i].name) && full.file.depth == t[i].depth : !t[i].name) && error == t[i].error,
			  "\"%s\" from depth %d: name %s, error %d", t[i].path, t[i].from, r ? (char *)r : "none", (int)error);
		CHECK(t[i].left ? g.unparsed && !strcmp(g.unparsed, t[i].left) : !g.unparsed, "\"%s\": %s is left", t[i].path, g.unparsed ? g.unparsed : "nothing");
		CHECK(!strcmp(path, t[i].path), "the path is as it was: %s", path);
	}
	present = FALSE;
	{
		union objectinfo full;
		globaldata g;
		SIPTR error = 0;
		char path[] = "d/a";

		CHECK(!GetFullPath(NULL, (STRPTR)path, &full, &error, &g) && error == ERROR_DEVICE_NOT_MOUNTED, "no volume: error %d", (int)error);
	}

	if (fails) { printf("fullpath_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: a path ends in a name of a directory, or with an error\n");
	return 0;
}
