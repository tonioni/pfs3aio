/* LIVE @src pfsdoctor/console.c @func ReadConsoleKey @func ReadKey @func guiAskUser
 *
 * The question pfsdoctor asks before it rebuilds something, with the real
 * guiAskUser and a real standard input:
 *  - an input at its end, at once or behind another key: the question ends as
 *    a cancel, it is not asked forever;
 *  - 1 is ok, 0 is cancel, another key asks again;
 *  - a question with ok only returns, also at the end of the input;
 *  - after Ctrl-C the question is a cancel, whatever is read, and on a console
 *    also when no line comes, or a key came before it;
 *  - on a console the first key of the line counts, a deleted one does not, and
 *    the console is raw only while it is read;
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
/* a console with keys, then Ctrl-C at the third wait without one */
static BOOL interactive, raw;
static const char *keys = "";
static int waits;
typedef LONG BPTR;
#define Input() 1
#define IsInteractive(fh) interactive
#define WaitForChar(fh, us) (*keys || (++waits > MAXPRINTS ? (longjmp(endless, 1), FALSE) : FALSE))
#define SetMode(fh, mode) (raw = (mode))
#define Read(fh, buf, len) (raw ? *(buf) = *keys++, 1 : -1)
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
#define putchar(c) ((void)(c))
#include "gen/ReadConsoleKey.c"
#include "gen/ReadKey.c"
#include "gen/guiAskUser.c"
#undef printf
#undef putchar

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
	expect("RETURN", ask("x\n1\n", NULL), 1);
	expect("the next question gets a line of its own", guiAskUser("Question", "ok", "cancel"), 1);
	aborting = true;
	expect("Ctrl-C, then 1", ask("1\n", "cancel"), 0);
	aborting = false;
	interactive = TRUE;
	expect("Ctrl-C on a console", ask("1\n", "cancel"), 0);
	aborting = false;
	keys = "1";
	expect("a key, then Ctrl-C on a console", ask("", "cancel"), 0);
	aborting = false;
	keys = "1\003";
	expect("a key, then Ctrl-C read as a key", ask("", "cancel"), 0);
	aborting = false;
	keys = "1\r";
	expect("1 on a console", ask("", "cancel"), 1);
	keys = "1\b0\r";
	expect("1 deleted, then 0", ask("", "cancel"), 0);
	keys = "\r1\r";
	expect("RETURN, then 1", ask("", "cancel"), 1);
	expect("console left raw", raw, FALSE);
	interactive = FALSE;
	noninteractive = TRUE;
	expect("NONINTERACTIVE", ask("", "cancel"), 1);

	if (failures)
		return 1;
	printf("  PASS: a question ends as a cancel at the end of the input and after Ctrl-C\n");
	return 0;
}
