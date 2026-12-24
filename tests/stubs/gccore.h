#ifndef GCCORE_H
#define GCCORE_H
#include <stdint.h>
typedef uint32_t u32;
typedef uint64_t u64;
enum {PAD_BUTTON_LEFT=1,PAD_BUTTON_RIGHT=2,PAD_BUTTON_UP=4,PAD_BUTTON_DOWN=8,PAD_BUTTON_A=16,PAD_BUTTON_B=32,PAD_BUTTON_X=64,PAD_BUTTON_START=128,PAD_BUTTON_Y=256};
void PAD_ScanPads(void);
u32 PAD_ButtonsDown(int);
u32 PAD_ButtonsHeld(int);
void VIDEO_WaitVSync(void);
#endif
