/* stand-in for Turbo C's dir.h: what SAVAGE.EXE's C uses (srun.c) */
#ifndef S_DIR_H
#define S_DIR_H
int setdisk(int drive);   /* 0 = A:; the number of drives */
int getdisk(void);        /* the current drive, 0 = A: */
#endif
