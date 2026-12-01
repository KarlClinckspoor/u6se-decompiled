/* flags: -mm -c -O -G */
/* OSI library: opening one entry of a library file (GAME.EXE 2E94). A
   library starts with its length (a long), then the offset of each entry (a
   long: the high byte is the entry's type, 1: LZW compressed); the first
   offset tells how many there are. */

#include "seport.h"	/* int16, uint16, int32, uint32 (Exhume's portable.h) */

/* an open library entry */
#pragma inline	/*compiled through the assembler: the .EXE has its relocations in ascending order, as an assembler writes them*/
struct libfile {
	int16 handle;	/* +00 */
	int16 last;	/* +02 1: the last entry (it ends at the end of the file) */
	int16 count;	/* +04 entries in the library */
	int16 type;	/* +06 1: LZW compressed (see LZC.C) */
	int32 start;	/* +08 offset of the entry in the file */
	int32 pos;	/* +0C position in the entry */
	int32 length;	/* +10 */
};

extern int16 osiError;	/* error code of the file routines */

extern int pascal DOS_open(char far *name);
extern void pascal DOS_close(int handle);
extern int32 pascal DOS_read(int handle, int32 pos, int32 size, void far *buf);
extern int32 pascal DOS_seek(int handle, int32 pos, int whence);

/* open entry index of the library name into f; 1 if done (0: osiError = 3 if
   there is no such entry) */
/*C_0C27_000A*/int pascal LIB_open(char far *name, int index, struct libfile *f)
{
	int16 count;	/* 16 bits: first / 4 - 1 keeps only its low word (the first entry's offset
			   carries the type in its high byte), as Turbo C's int does */
	int type;
	int32 filesize;
	int32 first;
	int32 pos;
	int32 end;
	int32 start;
	int handle;

	handle = DOS_open(name);
	if (handle == -1)
		goto fail;
	if (!DOS_read(handle, 0L, 4L, (void far *)&filesize))
		goto fail;
	if (!DOS_read(handle, 4L, 4L, (void far *)&first))
		goto fail;
	count = first / 4 - 1;
	if (index >= count) {
		osiError = 3;
		goto fail;
	}
	pos = (index + 1) * 4U;
	if (!DOS_read(handle, pos, 4L, (void far *)&start))
		goto fail;
	/* the type is the offset's high byte (written with the pseudo-registers:
	   xor ah,ah, and AH stored back as the 0) */
#ifdef __TURBOC__
	_AL = ((unsigned char *)&start)[3];
	_AH ^= _AH;
	type = _AX;
	((unsigned char *)&start)[3] = _AH;
#else
	/* the host, which has no pseudo-registers: the same, AH being 0 */
	type = ((unsigned char *)&start)[3];
	((unsigned char *)&start)[3] = 0;
#endif
	f->last = 0;
	if (count - 1 == index) {
		end = filesize;
		f->last = 1;
	} else {
		pos += 4;
		if (!DOS_read(handle, pos, 4L, (void far *)&end))
			goto fail;
		((unsigned char *)&end)[3] = 0;
	}
	filesize = end - start;
	if (!DOS_seek(handle, start, 0))
		goto fail;
	f->handle = handle;
	f->count = count;
	f->type = type;
	f->start = start;
	f->pos = 0;
	f->length = filesize;
	return 1;
fail:
	DOS_close(handle);
	return 0;
}

/* close the library entry */
/*C_0C27_0176*/void pascal LIB_close(struct libfile *f)
{
	DOS_close(f->handle);
}
