/* LIVE @src tools/pfsformat.c @func FindDevice
 *
 * pfsformat takes the name of a device or of a volume. DH1: is the device DH1
 * also when a volume with the label DH1 is on another device and comes first in the
 * dos list: that one must not be formatted.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "live.h"

typedef char *STRPTR;
struct MsgPort { int unused; };
struct DosList { struct DosList *next; int dol_Type; struct MsgPort *dol_Task; const char *dol_Name; };
#define DLT_DEVICE 0
#define DLT_VOLUME 2
#define LDF_READ 1
#define LDF_DEVICES 4
#define LDF_VOLUMES 8
#define BADDR(p) (p)

static struct DosList *list;
static int locks;
static struct DosList *LockDosList(ULONG flags) { (void)flags; locks++; return list; }
static void UnLockDosList(ULONG flags) { (void)flags; locks--; }
static struct DosList *Find(struct DosList *dl, const char *name, ULONG flags)
{
	for (; dl; dl = dl->next)
		if (flags & (dl->dol_Type == DLT_VOLUME ? LDF_VOLUMES : LDF_DEVICES) && (!name || !strcmp(dl->dol_Name + 1, name)))
			break;
	return dl;
}
/* the search of NextDosEntry starts behind the entry, LockDosList gives one in front of the first */
static struct DosList *FindDosEntry(struct DosList *dl, STRPTR name, ULONG flags) { return Find(dl->next, name, flags); }
static struct DosList *NextDosEntry(struct DosList *dl, ULONG flags) { return Find(dl->next, NULL, flags); }

static UBYTE devicename[34];
#include "gen/FindDevice.c"

int main(void)
{
	static struct MsgPort p0, p1;
	static struct DosList
		dh2 = { NULL, DLT_DEVICE, NULL, "\3DH2" },				/* its handler does not run yet */
		gone = { &dh2, DLT_VOLUME, NULL, "\4Gone" },			/* its disk is not in a drive */
		dh1 = { &gone, DLT_DEVICE, &p1, "\3DH1" },
		dh0 = { &dh1, DLT_DEVICE, &p0, "\3DH0" },
		work = { &dh0, DLT_VOLUME, &p1, "\4Work" },
		label = { &work, DLT_VOLUME, &p0, "\3DH1" },			/* the volume on DH0 is called DH1 */
		head = { &label, DLT_DEVICE, NULL, "\0" };
	static const struct { const char *name; struct DosList *dl; const char *device; } t[] = {
		{ "DH1:", &dh1, "DH1:" }, { "DH0:", &dh0, "DH0:" }, { "DH2:", &dh2, "DH2:" }, { "Work:", &dh1, "DH1:" },
		{ "Gone:", NULL, NULL }, { "None:", NULL, NULL }, { "DH1:x", NULL, NULL }, { "DH1", NULL, NULL }, { ":", NULL, NULL } };
	unsigned i;

	list = &head;
	for (i = 0; i < sizeof(t) / sizeof(*t); i++)
	{
		struct DosList *dl = FindDevice((UBYTE *)t[i].name);

		CHECK(dl == t[i].dl && !locks && (!dl || !strcmp((char *)devicename, t[i].device)), "%s: %s", t[i].name, dl ? (char *)devicename : "no device");
	}
	if (fails) { printf("pfsformat_live: %d FAILED\n", fails); return 1; }
	printf("  PASS: pfsformat takes the device of a name, a volume of that name only without one\n");
	return 0;
}
