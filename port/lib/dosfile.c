/* OSIOPEN.ASM, OSIREAD.ASM, OSISEEK.ASM: Savage Empire's library's file routines (pascal in DOS),
 * in C over the runtime's DOS file system (dosfs.h). On a DOS error each puts the code in
 * osiError and calls osiErrorHandler; if the handler clears osiError the call is retried,
 * otherwise it fails. The game never sets the handler: it stays DOS_defaultHandler, a bare RET, so
 * an error is never retried.
 *
 * DOS_read(handle, pos, size, buf): seeks to pos unless pos's high word is FFFFh, then reads size
 * bytes into buf, mapped first if it is an EMS pointer (EMS_map), in chunks of FFF0h bytes, the
 * segment advanced by what each chunk read (a 0-byte read ends it, with success). Returns 1, or 0
 * on an error. A buffer with segment 0 takes the error path with code 0, which the handler leaves
 * at 0, so DOS retries for ever; the port reports it and ends the session instead. */
#include "dosfs.h"
#include "dosmem.h"
#include "plat.h"

#include <stdint.h>
#include <string.h>

void port_exit(int code);
void *EMS_map(void *p);

int16_t osiError;                       /* D_240C in SAVAGE.EXE, the error of the last routine */
static int handler_is_default = 1;      /* osiErrorHandler: DOS_defaultHandler */

/* an exec (port/sys/portmain.c): the next program's data as DOS loads it */
void dosfile_program_reset(void)
{
	osiError = 0;
	handler_is_default = 1;
}

void DOS_defaultHandler(void)
{
}

/* the handler: the default leaves osiError as it is (no retry) */
static void call_handler(void)
{
	if (!handler_is_default)
		DOS_defaultHandler();
}

int DOS_open(char *name)
{
	int16_t h;
	int err;

	osiError = 0;
	for (;;) {
		err = dosfs_open(name, 2, &h);
		if (!err)
			return h;
		osiError = (int16_t)err;
		call_handler();
		if (osiError != 0)
			return -1;
	}
}

void DOS_close(int handle)
{
	int err;

	for (;;) {
		err = dosfs_close((int16_t)handle);
		if (!err)
			return;
		osiError = (int16_t)err;
		call_handler();
		if (osiError != 0)
			return;
	}
}

int32_t DOS_seek(int handle, int32_t pos, int whence)
{
	uint32_t at = 0;
	int err;

	osiError = 0;
	for (;;) {
		err = dosfs_seek((int16_t)handle, (uint8_t)whence, pos, &at);
		if (!err)
			return (int32_t)at;
		osiError = (int16_t)err;
		call_handler();
		if (osiError != 0)
			return -1;
	}
}

int DOS_read(int handle, int32_t pos, int32_t size, void *buf)
{
	for (;;) {
		uint8_t *p;
		uint32_t left = (uint32_t)size, at;
		uint16_t got;
		int err = 0;

		if (dos_fp_seg(buf) == 0) {
			/* DOS: the error path with code 0, retried for ever */
			plat_log("DOS_read: a buffer with segment 0 (DOS retries for ever): the session ends");
			port_exit(1);
		}
		p = (uint8_t *)EMS_map(buf);
		if ((uint16_t)((uint32_t)pos >> 16) != 0xFFFF)
			err = dosfs_seek((int16_t)handle, 0, pos, &at);
		while (!err) {
			uint16_t n = left > 0xFFF0u ? 0xFFF0u : (uint16_t)left;
			err = dosfs_read((int16_t)handle, p, n, &got);
			if (err)
				break;
			if (left <= 0xFFF0u || got == 0)
				return 1;              /* the last chunk, or the end of the file */
			left -= got;
			p += got & 0xFFF0u;    /* the segment advanced by got >> 4 paragraphs */
		}
		osiError = (int16_t)err;
		call_handler();
		if (osiError != 0)
			return 0;
	}
}
