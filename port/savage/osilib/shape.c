/* SHPCOUNT.ASM, SHPRECT.ASM, SHPSIZE.ASM, SHPMAXSZ.ASM: shape files (pascal in DOS).
 *
 * A shape file: 32-bit offsets (from the start of the file), one per shape, from +4; the
 * first offset is also the table's size. Each shape starts with its extents around its hot
 * spot: right, left, up, down (words). The file pointer goes through EMS_map first (it may be
 * EMS memory); then SHP_count reads the word at +4 of what EMS_map returned, and SHP_rect
 * adds the shape's 32-bit offset to the file's linear address (segment * 16 + offset) and
 * reads the header there, normalised.
 */
#include "sosi.h"

/* SHP_count (0750:0006): the word at +4, / 4, - 1 */
int SHP_count(char *shapes)
{
	uint8_t *p = (uint8_t *)EMS_map(shapes);

	return (int16)(uint16)((s_far16(p, 4) >> 2) - 1);
}

/* SHP_rect (0746:000A): the rectangle {left, top, right, bottom} shape index covers with its
 * hot spot at (x, y); -1, or 0 (rect untouched) when index * 4 is not below (signed) the
 * file's word at +4 */
int SHP_rect(int16 *rect, int x, int y, char *shapes, int index)
{
	uint8_t *p = (uint8_t *)EMS_map(shapes);
	uint16 bx = (uint16)((uint16)index << 2);
	uint8_t *h;
	long lin = dos_linear(p);

	if (!((int16)bx < (int16)s_far16(p, 4)))
		return 0;
	bx = (uint16)(bx + 4);
	if (lin >= 0) {
		/* DX:AX = DS * 16 + SI + the dword at DS:[BX+SI]; DS = (DX:AX) >> 4 (its low 16
		 * bits), SI = AX & 15 */
		uint32 l = (uint32)lin + ((uint32)s_far16(p, bx) | ((uint32)s_far16(p, (uint16)(bx + 2)) << 16));
		h = dos_seg_ptr((uint16)(l >> 4), (uint16)(l & 15));
	} else {
		h = p + ((uint32)s_far16(p, bx) | ((uint32)s_far16(p, (uint16)(bx + 2)) << 16));
	}
	rect[2] = (int16)(uint16)(s_far16(h, 0) + (uint16)x);        /* right */
	rect[0] = (int16)(uint16)((uint16)x - s_far16(h, 2));        /* left */
	rect[1] = (int16)(uint16)((uint16)y - s_far16(h, 4));        /* top */
	rect[3] = (int16)(uint16)(s_far16(h, 6) + (uint16)y);        /* bottom */
	return -1;
}

/* SHP_size (0742:0006): the bytes that save what is under shape index: its width (+3 when
 * below 12, unsigned) times its height, a 16-bit MUL. The rectangle is a local SHP_rect
 * leaves as it was for a shape the file does not have (in DOS: what the stack held; here 0) */
int32 SHP_size(char *shapes, int index)
{
	int16 rect[4] = {0, 0, 0, 0};
	uint16 w, h;

	SHP_rect(rect, 0, 0, shapes, index);
	w = (uint16)((uint16)rect[2] - (uint16)rect[0] + 1);
	if (w < 12)
		w = (uint16)(w + 3);
	h = (uint16)((uint16)rect[3] - (uint16)rect[1] + 1);
	return (int32)((uint32)h * w);
}

/* SHP_maxSize (073C:000C): the largest SHP_size of the file's shapes (unsigned), from the
 * last shape down to shape 0 */
int32 SHP_maxSize(char *shapes)
{
	int16 i = (int16)SHP_count(shapes);
	uint32 best = 0, s;

	for (;;) {
		i = (int16)(i - 1);
		if (i < 0)
			break;
		s = (uint32)SHP_size(shapes, i);
		if (s > best)
			best = s;
	}
	return (int32)best;
}
