/* LIVE @src pfsdoctor/standardscan.c @func __chkabort @func RequestMountFile @src pfsdoctor/stats.c @func adderror @func fixederror @src pfsdoctor/console.c @func guiProgress @func Verdict
 *
 * CTRL-C in pfsdoctor only sets a flag, so the volume is closed and no longer
 * inhibited. It counts until something was fixed: a repair that has begun is
 * finished, CHECK can always be stopped. With NONINTERACTIVE the file requester
 * for the mountlist stays closed: a script would wait at it for ever. The return code and the last line tell errors that are left from
 * repaired ones and from none. A search reports each block it reads and gives a
 * dot for 1024 of them, anything else one each time.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "live.h"

#define SIGBREAKF_CTRL_C (1 << 12)
enum mode { check = 0, info, build, repair };	/* doctor.h */
static enum mode mode;
static bool aborting;
static struct { ULONG blocknr; int numerrors, errorsfixed, passerrors, passfixed; } stats;
static void showmsg(const char *t, ...) { (void)t; }
static void updatestats(void) { }
static struct { void (*showmsg)(const char *, ...); void (*updatestats)(void); } volume = { showmsg, updatestats };
static char msgbuffer[512];
static BOOL error, fixed, noninteractive;
typedef enum { e_none, e_out_of_memory, e_fatal_error } error_t;
#define RETURN_OK 0
#define RETURN_WARN 5
#define RETURN_FAIL 20
static const char *line;
static void guiMsg(const char *t, ...) { line = t; }
static ULONG signals;
static ULONG SetSignal(ULONG new, ULONG mask) { ULONG old = signals; signals = (old & ~mask) | (new & mask); return old; }
static void clearProgress(void) { }
static int prints;
typedef uint32_t uint32;
static BOOL progressmark;

#include "gen/__chkabort.c"
#include "gen/adderror.c"
#include "gen/fixederror.c"
#define printf(...) prints++
#include "gen/guiProgress.c"
#undef printf
#include "gen/Verdict.c"

/* the file requester: the user cancels it */
struct FileRequester { char *fr_Drawer, *fr_File; };
static void *AslBase;
static int requesters;
#define PATHSIZE 256
#define OpenLibrary(name, version) (&requesters)
#define CloseLibrary(base)
#define AllocAslRequestTags(...) (requesters++, &(struct FileRequester){ "df0:", "mountme" })
#define AslRequestTags(...) 0
#define FreeAslRequest(req)
#define AddPart(name, file, size) 1
#define MakeMountFile(name) 1
#include "gen/RequestMountFile.c"

/* the return code of a scan in mode m that ended with 'result'; line is its last line, "" for none */
static LONG verdict(enum mode m, BOOL opened, error_t result)
{
	mode = m;
	line = "";
	return Verdict(opened, result);
}

static void clean(void) { memset(&stats, 0, sizeof(stats)); aborting = error = fixed = 0; }
/* what clearstats() does at the start of a pass */
static void newpass(void) { stats.passerrors = stats.passfixed = 0; }

static void verdicts(void)
{
	clean();
	CHECK(verdict(check, TRUE, 0) == 0 && line[0] == 'N', "CHECK, nothing found: 0");
	CHECK(verdict(info, TRUE, 0) == 0 && !line[0], "INFO: 0 and no line");
	CHECK(verdict(check, FALSE, 0) == 20 && !line[0], "the volume did not open: 20");
	aborting = true;
	CHECK(verdict(check, TRUE, 0) == 20 && !line[0], "CTRL-C: 20");
	clean();
	mode = check;
	fixederror("damage");
	CHECK(verdict(check, TRUE, 0) == 5 && line[0] == 'E', "CHECK with an error: 5");
	clean();
	mode = repair;
	fixederror("damage");
	CHECK(verdict(repair, TRUE, 0) == 5 && line[0] == 'E', "REPAIR out of passes, the last one still fixed something: 5");
	CHECK(verdict(repair, TRUE, e_out_of_memory) == 20 && !line[0], "no memory: 20");
	newpass();
	CHECK(verdict(repair, TRUE, e_fatal_error) == 5 && line[0] == 'E', "REPAIR ended by an error: 5");
	CHECK(verdict(repair, TRUE, 0) == 0 && line[0] == 'A', "REPAIR, the last pass found nothing: 0");
	adderror("damage");
	CHECK(verdict(repair, TRUE, 0) == 5 && line[0] == 'E', "REPAIR, the last pass still found an error: 5");
	clean();
}

static bool ctrlc(void)
{
	signals = SIGBREAKF_CTRL_C;
	__chkabort();
	return aborting;
}

int main(void)
{
	verdicts();

	mode = repair;
	__chkabort();
	CHECK(!aborting, "no CTRL-C, no abort");
	CHECK(ctrlc() && !signals, "CTRL-C before the first repair: abort, signal taken");
	adderror("damage");
	CHECK(aborting, "an error found does not take the CTRL-C back");
	fixederror("damage");
	CHECK(!aborting && stats.errorsfixed == 1, "the first repair takes the CTRL-C back");
	CHECK(!ctrlc() && !signals, "CTRL-C after a repair: too late");

	stats.errorsfixed = 0;
	mode = check;
	ctrlc();
	fixederror("damage");
	CHECK(aborting && !stats.errorsfixed, "CHECK repairs nothing and stops");
	aborting = false;

	RequestMountFile();
	CHECK(requesters == 1, "mountlist: the file requester (%d)", requesters);
	noninteractive = TRUE;
	RequestMountFile();
	CHECK(requesters == 1, "NONINTERACTIVE: no file requester (%d)", requesters);

	{
		int i;

		prints = 0;
		for (i = 0; i < 1023; i++)
			guiProgress(1, 1);
		CHECK(!prints && !progressmark, "1023 blocks searched: no dot yet (%d)", prints);
		for (i = 0; i < 3073; i++)
			guiProgress(1, 1);
		CHECK(prints == 4 && progressmark, "4096 blocks searched: %d dots", prints);
		for (i = 0; i < 5; i++)
			guiProgress(0, 1);
		CHECK(prints == 9, "five files checked: %d dots", prints - 4);
	}

	if (fails) { printf("pfsdoctor_break_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsdoctor takes CTRL-C until the first repair\n");
	return 0;
}
