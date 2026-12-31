/* LIVE @src dd_funcs.c @func dd_ReadLink
 *
 * Lifts the checkout's real dd_ReadLink. The target of a soft link is relative
 * to the directory the link is in, so the part of the path in front of the
 * link's own name has to reach ReadSoftLink, whether the link is the last part
 * of the path or not, and the path has to be as before afterwards.
 */
#include <stdio.h>
#include <string.h>
#include "live.h"

#define PFS_ERROR_INCONSISTENT 213
#define ERROR_IS_SOFT_LINK 233
#define SkipColon(f, p) ((f) = strchr((p), ':') ? strchr((p), ':') + 1 : (p))
#define rindex strrchr

struct DosPacket { SIPTR dp_Arg1, dp_Arg2, dp_Arg3, dp_Arg4, dp_Res2; };
union objectinfo { int softlink; };
#define IsSoftLink(oi) ((oi).softlink)
typedef struct listentry { void *volume; ULONG dirblocknr; union objectinfo info; } listentry_t;
typedef struct { listentry_t le; } lockentry_t;
typedef struct globaldata { void *currentvolume; char *unparsed; } globaldata;

static char got[64];
static int calls;

static lockentry_t *LockEntryFromLock(SIPTR lock) { (void)lock; return NULL; }
static BOOL CheckVolume(void *v, BOOL w, SIPTR *e, globaldata *g) { (void)v; (void)w; (void)e; (void)g; return TRUE; }
static void UpdateLE(listentry_t *le, globaldata *g) { (void)le; (void)g; }
/* the object named "link" is a soft link, like GetFullPath and GetObject */
static BOOL FindObject(union objectinfo *dir, char *name, union objectinfo *oi, SIPTR *error, globaldata *g)
{
	char *l = strstr(name, "link");

	(void)dir;
	g->unparsed = NULL;
	oi->softlink = l != NULL;
	if (!l || !l[4])
		return TRUE;
	g->unparsed = l + 4;
	*error = ERROR_IS_SOFT_LINK;
	return FALSE;
}
static LONG ReadSoftLink(union objectinfo *l, const char *prefix, char *buf, ULONG size, SIPTR *error, globaldata *g)
{
	(void)l; (void)buf; (void)size; (void)error; (void)g;
	calls++;
	strcpy(got, prefix);
	return 7;
}

#include "gen/dd_ReadLink.c"

int main(void)
{
	static const struct { const char *path, *prefix; } t[] = {
		{ "link", "" }, { "/link", "/" }, { "//link", "//" }, { "a/b/link", "a/b/" },
		{ "DH0:link", "DH0:" }, { "DH0:a/link", "DH0:a/" }, { ":link", ":" },
		{ "link/f", "" }, { "/link/f", "/" }, { "//link/f", "//" }, { "a/b/link/c/f", "a/b/" },
		{ "DH0:link/f", "DH0:" }, { "DH0:a/link/f", "DH0:a/" }, { ":link/f", ":" }, { "DH0:/link/f", "DH0:/" },
	};
	struct DosPacket pkt = { 0 };
	globaldata g = { &g };
	char path[64];
	unsigned i;
	LONG r;

	for (i = 0; i < sizeof(t) / sizeof(t[0]); i++)
	{
		strcpy(path, t[i].path);
		strcpy(got, "not called"); calls = 0;
		pkt.dp_Arg2 = (SIPTR)path; pkt.dp_Res2 = 0;
		r = dd_ReadLink(&pkt, &g);
		CHECK(r == 7 && calls == 1 && !strcmp(got, t[i].prefix), "%s: prefix \"%s\" (\"%s\")", t[i].path, t[i].prefix, got);
		CHECK(!strcmp(path, t[i].path), "%s: the path is as before (%s)", t[i].path, path);
	}

	strcpy(path, "a/file"); calls = 0; pkt.dp_Res2 = 0;
	CHECK(dd_ReadLink(&pkt, &g) == -1 && pkt.dp_Res2 == ERROR_OBJECT_WRONG_TYPE && !calls, "no soft link: ERROR_OBJECT_WRONG_TYPE");

	if (fails) { printf("dd_readlink_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: ReadLink keeps the part of the path in front of the link\n");
	return 0;
}
