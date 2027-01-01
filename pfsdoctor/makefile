
CC=/opt/amiga/bin/m68k-amigaos-gcc

LIBS=-lamiga -lgcc -lnix13 -s

# the day of the build, for $VER, and -fno-strict-aliasing: as in the makefile of the handler
NOWDATE := "\"$(shell date "+%-d.%-m.%Y")\""
CFLAGS=-Os -m68000 -noixemul -fomit-frame-pointer -fno-strict-aliasing -DREVDATE=$(NOWDATE)

OBJS = console.o access.o device.o fullscan.o standardscan.o stats.o

.PHONY: all clean

all: $(OBJS)
	$(CC) -o pfsdoctor $^ $(CFLAGS) $(LIBS)

$(OBJS): doctor.h pfs3.h ../pfs3disk.h makefile
console.o: ../versionhistory.doc

clean:
	$(RM) $(OBJS) pfsdoctor

console.o: console.c
	$(CC) $(CFLAGS) -I. -c -o $@ console.c

access.o: access.c
	$(CC) $(CFLAGS) -I. -c -o $@ access.c

device.o: device.c
	$(CC) $(CFLAGS) -I. -c -o $@ device.c

fullscan.o: fullscan.c
	$(CC) $(CFLAGS) -I. -c -o $@ fullscan.c

standardscan.o: standardscan.c
	$(CC) $(CFLAGS) -I. -c -o $@ standardscan.c

stats.o: stats.c
	$(CC) $(CFLAGS) -I. -c -o $@ stats.c
