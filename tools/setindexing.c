#define __USE_SYSBASE
#include <exec/types.h>
#include <exec/execbase.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/rdargs.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <stdio.h>
#include <stdlib.h>
#include "versions.h"

#define TEMPLATE "VOLUME/A,ON/S,OFF/S,REINDEX/S"
#define ACTION_SET_INDEXING 2224

long __stack = 16*1024;	/* WalkTree goes a level deeper with each drawer */
extern void __stkinit(void);
void (*const __stkinit_ref)(void) = __stkinit;	/* without it libnix ignores __stack */
#define ID_PFS2_DISK	(0x50465302L)	/*	'PFS\2' */

UBYTE *version = "$VER: SetIndexing " SETINDEXING_REVISION " (" SETINDEXING_DATE ")";
LONG args[4];
LONG done, skipped;

#define STATUS_ON "Indexed directories: ON (PFS\\3)"
#define STATUS_OFF "Indexed directories: OFF"
#define USAGE \
	"Usage: setindexing VOLUME [ON|OFF|REINDEX]\n" \
	"  VOLUME    shows whether indexed directories are on\n" \
	"  ON        switches them on (PFS\\3) and reindexes every directory\n" \
	"  REINDEX   reindexes the directories that have no index yet\n" \
	"  OFF       removes every index and switches back to PFS\\1 or PFS\\2\n"

/* rewrites the status line in place, padded over a longer earlier one; end
 * closes it */
static void Status(const char *fmt, LONG a, BOOL end)
{
	static int width;
	char line[100];
	int n, i;

	sprintf(line, fmt, a);
	for (n = 0; line[n]; n++)
		;
	printf("\r%s", line);
	for (i = n; i < width; i++)
		putchar(' ');
	if (end)
		putchar('\n');
	fflush(stdout);
	width = end ? 0 : n;
}

/* libnix stdio would exit on Ctrl-C inside printf, with the locks of the
 * walk still held: Break() checks it between directories instead */
void __stdargs __chkabort(void)
{
}

/* TRUE once Ctrl-C was pressed */
static BOOL Break(void)
{
	return (SetSignal(0, SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C) != 0;
}

/* where Ctrl-C stopped the walk, and how to go on */
static void Stopped(const char *state, const char *done_what, const char *go_on, CONST_STRPTR volume)
{
	if (done)
		printf("\n%s, stopped after %s %ld directories. To go on, use: setindexing %s %s\n",
			   state, done_what, done, volume, go_on);
	else
		printf("\n%s, stopped before %s any directory. To go on, use: setindexing %s %s\n",
			   state, done_what, volume, go_on);
}

/* calls fn for the directory at lock and then for every directory below it */
static LONG WalkTree(struct MsgPort *port, BPTR lock, LONG (*fn)(struct MsgPort *, BPTR))
{
	struct FileInfoBlock *fib;
	BPTR sub;
	LONG error;

	if (Break())
		return ERROR_BREAK;
	if ((error = fn(port, lock)))
		return error;
	if (!(fib = AllocDosObject(DOS_FIB, NULL)))
		return ERROR_NO_FREE_STORE;
	if (Examine(lock, fib))
	{
		while (!error && ExNext(lock, fib))
		{
			/* directories only, not links to them */
			if (fib->fib_DirEntryType != ST_USERDIR)
				continue;
			{
				BPTR old = CurrentDir(lock);

				sub = Lock(fib->fib_FileName, SHARED_LOCK);
				CurrentDir(old);
			}
			if (!sub)
				error = IoErr();
			else
			{
				error = WalkTree(port, sub, fn);
				UnLock(sub);
			}
		}
		if (!error && IoErr() != ERROR_NO_MORE_ENTRIES)
			error = IoErr();
	}
	else
		error = IoErr();
	FreeDosObject(DOS_FIB, fib);
	return error;
}

/* drops the index of the directory at lock */
static LONG DropDir(struct MsgPort *port, BPTR lock)
{
	done++;
	if (!DoPkt(port, ACTION_SET_INDEXING, ID_PFS2_DISK, 2, lock, NULL, NULL))
		return IoErr();
	Status(STATUS_OFF ", removing indexes, directory %ld", done, FALSE);
	return 0;
}

/* reindexes the directory at lock step by step; a directory in use or too
 * large for an index is reported and counted as skipped */
static LONG ReindexDir(struct MsgPort *port, BPTR lock)
{
	UBYTE name[256];
	LONG error;

	done++;
	/* a directory is finished before Ctrl-C stops the walk, so no shadow
	 * index is left behind */
	while (DoPkt(port, ACTION_SET_INDEXING, ID_PFS2_DISK, 4, lock, NULL, NULL))
		if (!IoErr())
		{
			Status(STATUS_ON ", reindexing, directory %ld", done, FALSE);
			return 0;
		}
	error = IoErr();
	if (error != ERROR_OBJECT_IN_USE && error != ERROR_OBJECT_TOO_LARGE)
		return error;
	if (!NameFromLock(lock, name, sizeof(name)))
		name[0] = 0;
	printf("\n%s: %s\n", name, error == ERROR_OBJECT_IN_USE ? "in use, not reindexed" : "too large for an index");
	skipped++;
	return 0;
}

static void Quit(struct RDArgs *result, int code)
{
	FreeArgs(result);
	exit(code);
}

void main(void)
{
  struct RDArgs *result;
  struct MsgPort *msgport;
  ULONG error;
  LONG ok;
  BOOL switched = FALSE;

	SysBase = *((struct ExecBase **)4);
	if (SysBase->LibNode.lib_Version < 37)
		exit(RETURN_FAIL);

	/* read arguments */
	if (!(result = ReadArgs(TEMPLATE, args, NULL)))
	{
		PutStr(USAGE);
		exit(RETURN_FAIL);
	}
	if (args[2] && (args[1] || args[3]))
	{
		PutStr(USAGE);
		Quit(result, RETURN_FAIL);
	}

	/* find device */
	if (!(msgport = DeviceProc((char *)args[0])))
	{
		PutStr("Could not find device\n");
		Quit(result, RETURN_FAIL);
	}

	/* the state; ON switches on only a volume that is off */
	ok = DoPkt(msgport, ACTION_SET_INDEXING, ID_PFS2_DISK, 0, NULL, NULL, NULL);
	if (ok && args[1] && !IoErr())
	{
		switched = TRUE;
		ok = DoPkt(msgport, ACTION_SET_INDEXING, ID_PFS2_DISK, 1, NULL, NULL, NULL);
	}
	if (!ok)
	{
		error = IoErr();
		if (error == ERROR_BAD_NUMBER)
			printf("Volume is not PFS\\1 or PFS\\2.\n");
		else if (error == ERROR_ACTION_NOT_KNOWN)
			printf("Command not supported by this device\n");
		else
			PrintFault(error, "SetIndexing");
		Quit(result, RETURN_FAIL);
	}

	if (!IoErr())
	{
		printf(STATUS_OFF "\n");
		Quit(result, RETURN_OK);
	}

	/* the index of each directory is freed first, then the volume type goes
	 * back */
	if (args[2])
	{
		BPTR root = Lock((char *)args[0], SHARED_LOCK);

		printf(STATUS_OFF ", removing indexes");
		fflush(stdout);
		error = root ? WalkTree(msgport, root, DropDir) : IoErr();
		if (root)
			UnLock(root);
		if (!error && !DoPkt(msgport, ACTION_SET_INDEXING, ID_PFS2_DISK, 3, NULL, NULL, NULL))
			error = IoErr();
		if (error == ERROR_BREAK)
		{
			/* still on: the volume type goes back last */
			Stopped(STATUS_ON, "removing the index of", "OFF", (CONST_STRPTR)args[0]);
			Quit(result, RETURN_WARN);
		}
		if (error)
		{
			printf("\n");
			PrintFault(error, "SetIndexing");
			Quit(result, RETURN_FAIL);
		}
		Status(STATUS_OFF ", indexes removed from %ld directories", done, TRUE);
		Quit(result, RETURN_OK);
	}
	if (!args[1] && !args[3])
	{
		printf(STATUS_ON "\n");
		Quit(result, RETURN_OK);
	}
	if (args[1] && !switched)
	{
		printf(STATUS_ON "\nAlready on. To reindex, use: setindexing %s REINDEX\n", (char *)args[0]);
		Quit(result, RETURN_OK);
	}

	/* directories made before get their index */
	{
		BPTR root = Lock((char *)args[0], SHARED_LOCK);

		printf(STATUS_ON ", reindexing");
		fflush(stdout);
		error = root ? WalkTree(msgport, root, ReindexDir) : IoErr();
		if (root)
			UnLock(root);
		if (error == ERROR_BREAK)
		{
			Stopped(STATUS_ON, "reindexing", "REINDEX", (CONST_STRPTR)args[0]);
			Quit(result, RETURN_WARN);
		}
		Status(STATUS_ON ", reindexed %ld directories", done - skipped, TRUE);
		if (error)
		{
			PrintFault(error, "SetIndexing");
			Quit(result, RETURN_FAIL);
		}
		if (skipped)
		{
			printf("Some directories were not reindexed.\n");
			Quit(result, RETURN_WARN);
		}
	}
	Quit(result, RETURN_OK);
}
