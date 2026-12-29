/* LIVE @src pfsdoctor/console.c @func ReadKey @func guiAskUser
 *
 * The question pfsdoctor asks before it rebuilds something, with the real
 * guiAskUser and a real standard input:
 *  - an input at its end, at once or behind another key: the question ends as
 *    a cancel, it is not asked forever;
 *  - 1 is ok, 0 is cancel, another key asks again;
 *  - a question with ok only returns, also at the end of the input;
 *  - after Ctrl-C the question is a cancel, whatever is read, and on a console
 *    also when no line comes;
 *  - NONINTERACTIVE answers ok without reading.
 */
#include <setjmp.h>
#include <stdbool.h>
#include <string.h>
#include "live.h"

#define MAXPRINTS 100

static BOOL noninteractive;
static bool aborting;
static int prints;
static jmp_buf endless;

static void clearProgress(void) { }
/* a console where the third key to wait for is Ctrl-C */
static BOOL interactive;
static int waits;
typedef LONG BPTR;
#define Input() 1
#define IsInteractive(fh) interactive
#define WaitForChar(fh, us) (++waits > MAXPRINTS ? (longjmp(endless, 1), FALSE) : waits == 3)
#define __chkabort() (aborting = waits >= 3)

/* counts the output of the question and leaves one that does not end */
static int ask_printf(const char *fmt, ...)
{
	(void)fmt;
	if (++prints > MAXPRINTS)
		longjmp(endless, 1);
	return 0;
}

#define printf ask_printf
#include "gen/ReadKey.c"
#include "gen/guiAskUser.c"
#undef printf

static int failures;

/* asks with input on the standard input; -1 if the question does not end */
static int ask(const char *input, char *cancel)
{
	FILE *f = tmpfile();

	if (!f)
		return -2;
	fputs(input, f);
	rewind(f);
	stdin = f;
	prints = waits = 0;
	if (setjmp(endless))
		return -1;
	return guiAskUser("Question", "ok", cancel);
}

static void expect(const char *what, int got, int want)
{
	if (got == want)
		return;
	failures++;
	if (got == -1)
		printf("  FAIL: %s: asked forever, want %d\n", what, want);
	else
		printf("  FAIL: %s: %d, want %d\n", what, got, want);
}

int main(void)
{
	expect("1", ask("1\n", "cancel"), 1);
	expect("0", ask("0\n", "cancel"), 0);
	expect("another key, then 1", ask("x\n1\n", "cancel"), 1);
	expect("input at its end", ask("", "cancel"), 0);
	expect("another key, then the end", ask("x\n", "cancel"), 0);
	expect("ok only, RETURN", ask("\n", NULL), 1);
	expect("ok only, input at its end", ask("", NULL), 1);
	aborting = true;
	expect("Ctrl-C, then 1", ask("1\n", "cancel"), 0);
	aborting = false;
	interactive = TRUE;
	expect("Ctrl-C on a console", ask("1\n", "cancel"), 0);
	aborting = false;
	interactive = FALSE;
	noninteractive = TRUE;
	expect("NONINTERACTIVE", ask("", "cancel"), 1);

	if (failures)
		return 1;
	printf("  PASS: a question ends as a cancel at the end of the input and after Ctrl-C\n");
	return 0;
}
