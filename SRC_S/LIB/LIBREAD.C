/* flags: -mm -c -O -G */
/* OSI library: reading from a library entry (GAME.EXE 2EAC) */

#include "seport.h"	/* int16, uint16, int32, uint32 (Exhume's portable.h) */

/* an open library entry (LIBOPEN.C) */
struct libfile {
	int16 handle;	/* +00 */
	int16 last;	/* +02 1: the last entry (it ends at the end of the file) */
	int16 count;	/* +04 entries in the library */
	int16 type;	/* +06 1: LZW compressed (see LZC.C) */
	int32 start;	/* +08 offset of the entry in the file */
	int32 pos;	/* +0C position in the entry */
	int32 length;	/* +10 */
};

extern int32 pascal DOS_read(int handle, int32 pos, int32 size, void far *buf);

/* read n bytes (-1: all the rest) of the entry f to buf, no further than
   its end; 1 if done */
/*C_0C3F_0007*/int pascal LIB_read(struct libfile *f, void far *buf, int32 n)
{
	int32 cur;
	int32 end;

	cur = f->start + f->pos;
	end = f->start + f->length;
	if (buf == 0)
		return 0;
	if (cur + n > end || n == -1L)
		n = end - cur;
	if (!DOS_read(f->handle, cur, n, buf))
		return 0;
	f->pos += n;
	return 1;
}
