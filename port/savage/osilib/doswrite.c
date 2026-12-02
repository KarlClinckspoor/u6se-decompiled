/* OSIWRITE.ASM (SRC_S/LIB, segment 0C12): writing a file (pascal), the twin of OSIREAD.ASM's
 * DOS_read (runtime/wou/dosfile.c, which GAME.EXE links too). GAME.EXE does not link this one.
 *
 * DOS_write(handle, pos, size, buf): buf mapped first (EMS_map: it may be EMS memory); a seek
 * to pos unless its high word is FFFFh; then size bytes written in blocks of FFF0h, the
 * pointer's segment advanced by FFFh after each. A DOS error (or a block written short: error
 * -1, or a segment 0 buffer: error 0) goes to osiError and the error handler; if the handler
 * clears osiError everything is done again from the start (the seek included), else the
 * result is 0. Returns 1 when all was written. SAVAGE.EXE never sets the handler: it stays
 * DOS_defaultHandler, a bare RET, so an error is never retried (an error 0 would retry for
 * ever, in DOS and here alike).
 */
#include "sosi.h"
#include "dosfs.h"
#include "plat.h"

void port_exit(int code);

/* a far pointer's segment advanced by paras paragraphs (ADD [BP-2],AX) */
static uint8_t *seg_add(uint8_t *p, uint16 paras)
{
	long lin = dos_linear(p);

	if (lin >= 0)
		return dos_seg_ptr((uint16)((lin >> 4) + paras), (uint16)(lin & 15));
	return p + (uint32)paras * 16u;
}

int32 DOS_write(int handle, int32 pos, int32 size, void *buf)
{
	for (;;) {
		uint16 ax = 0, done, si, di;
		uint32 at;
		uint8_t *p;
		int err;

		if (dos_fp_seg(buf) == 0) {
			/* DOS: the error path with code 0, which the default handler leaves at 0:
			 * retried for ever (runtime/wou/dosfile.c's DOS_read ends the session too) */
			plat_log("DOS_write: a buffer with segment 0 (DOS retries for ever): the session ends");
			port_exit(1);
		}
		p = (uint8_t *)EMS_map(buf);
		if ((uint16)((uint32)pos >> 16) != 0xFFFF) {
			err = dosfs_seek((int16)handle, 0, pos, &at);
			if (err) {
				ax = (uint16)err;
				goto error;
			}
		}
		di = (uint16)((uint32)size >> 16);
		si = (uint16)size;
		while (di != 0 || si > 0xFFF0) {
			err = dosfs_write((int16)handle, p, 0xFFF0, &done);
			if (err) {
				ax = (uint16)err;
				goto error;
			}
			if (done < 0xFFF0) {
				ax = 0xFFFF;
				goto error;
			}
			if (si < done)
				di--;
			si = (uint16)(si - done);
			p = seg_add(p, (uint16)(done >> 4));
		}
		err = dosfs_write((int16)handle, p, si, &done);
		if (err) {
			ax = (uint16)err;
			goto error;
		}
		if (done >= si)
			return 1;
		ax = 0xFFFF;
error:
		osiError = (int16)ax;
		DOS_defaultHandler();
		if (osiError != 0)
			return 0;
	}
}
