/* dgs.h: a translation unit's static near data, as port/game/dgroup_port.c (written by
 * port/tools/gen_dgroup.py) finds it: the statics of a game source (port/game/tu_*.c, which
 * compile it), each with its size on the host. Ultima VI's port/include/dgs.h. */
#ifndef SEPORT_DGS_H
#define SEPORT_DGS_H
#include <stdint.h>
/* The game's sources pack every struct (compat.h), the port's files do not, and these tables
 * cross from one to the other: they keep the host's own alignment wherever they are read (and
 * Apple's arm64 linker refuses a pointer at an unaligned address in initialised data) */
#pragma pack(push)
#pragma pack()
/* 16 bytes however it is packed */
struct se_dgs {
	const void *p;
	uint32_t n;
	uint32_t pad;
};

/* port/game/dgroup_port.c's entries: a DOS byte range of DGROUP and where the port keeps it.
 * len is the DOS bytes; for a static (K_S*, through ref), the most DOS has room for. */
enum { K_BYTES, K_FAR, K_NEAR, K_CODE, K_RAND, K_SBYTES, K_SFAR, K_SNEAR, K_HGR };
struct dg_ent {
	uint16_t off, len;
	uint8_t kind;
	const void *p;
	const struct se_dgs *ref;
};
/* a string literal the game writes into (WRITABLE_STR): its text and DOS offset */
struct dg_wstr {
	const char *init;
	uint16_t off;
};
/* a function a far code pointer may name: its offset in RGAME.MAP, and its segment counted
 * from DGROUP's paragraph */
struct dg_fn {
	const void *f;
	uint16_t seg, off;
};
#pragma pack(pop)
#endif
