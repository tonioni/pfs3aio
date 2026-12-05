/* LIVE @src directory.c @func NameHash
 *
 * NameHash of indexed directories (PFS\3) against fixed values. The same names
 * and values are checked in tests/pfs3img.py (indexing.py) and in
 * pfsdoctor_indexing_live.c, so the handler, the image checker and the
 * doctor agree.
 * Covers ASCII and Latin-1 case folding (0xe0-0xf6, 0xf8-0xfe) and bytes left
 * as they are (0xf7, 0xff, 0xdf).
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t ULONG; typedef uint16_t UWORD; typedef uint8_t UBYTE;

#include "gen/NameHash.c"              /* the REAL function from ../../directory.c */

static const struct { const char *name; ULONG h; } vec[] = {
	{ "File00000.dat", 0x5dd03f77 }, { "readme", 0xc44c6e6e }, { "MiXeD.CaSe", 0x06c27c61 },
	{ "\xe4rger.txt", 0xdc9e0582 }, { "\xc4RGER.TXT", 0xdc9e0582 }, { "IMG_0001.JPG", 0x9a3070cc },
	{ "a", 0x00000041 }, { "\xf7\xff\xdf\xe0\xfe\xf8", 0x52ae328b },
};

int main(void)
{
	UBYTE d[64];
	unsigned i;
	int failures = 0;

	for (i = 0; i < sizeof(vec) / sizeof(vec[0]); i++)
	{
		d[0] = strlen(vec[i].name);
		memcpy(d + 1, vec[i].name, d[0]);
		if (NameHash(d) != vec[i].h)
		{
			printf("  FAIL: NameHash of name %u is 0x%08lx, want 0x%08lx\n", i, (unsigned long)NameHash(d), (unsigned long)vec[i].h);
			failures++;
		}
	}
	if (failures)
		return 1;
	printf("  PASS: NameHash gives the fixed values, ASCII and Latin-1 case folded\n");
	return 0;
}
