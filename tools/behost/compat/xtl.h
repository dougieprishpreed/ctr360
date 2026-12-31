/* tools/behost stand-in for platform/xsdk/compat/xtl.h: no controller is ever
 * connected (the pad script drives player 1), clocks are the host's. */
#ifndef CTR_BEHOST_XTL_H
#define CTR_BEHOST_XTL_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdio.h>
#include <errno.h>
#include <unistd.h>
#define _snprintf snprintf
static inline unsigned int GetLastError(void) { return (unsigned int)errno; }
typedef uint32_t DWORD;
typedef uint16_t WORD;
typedef void *HANDLE;
typedef struct { int64_t QuadPart; } LARGE_INTEGER;
typedef struct { WORD wButtons; uint8_t bLeftTrigger,bRightTrigger; int16_t sThumbLX,sThumbLY,sThumbRX,sThumbRY; } XINPUT_GAMEPAD;
typedef struct { DWORD dwPacketNumber; XINPUT_GAMEPAD Gamepad; } XINPUT_STATE;
typedef struct { WORD wLeftMotorSpeed,wRightMotorSpeed; } XINPUT_VIBRATION;
#define ERROR_SUCCESS 0
#define ERROR_DEVICE_NOT_CONNECTED 1167
#define XINPUT_GAMEPAD_DPAD_UP 0x0001
#define XINPUT_GAMEPAD_DPAD_DOWN 0x0002
#define XINPUT_GAMEPAD_DPAD_LEFT 0x0004
#define XINPUT_GAMEPAD_DPAD_RIGHT 0x0008
#define XINPUT_GAMEPAD_START 0x0010
#define XINPUT_GAMEPAD_BACK 0x0020
#define XINPUT_GAMEPAD_LEFT_THUMB 0x0040
#define XINPUT_GAMEPAD_RIGHT_THUMB 0x0080
#define XINPUT_GAMEPAD_LEFT_SHOULDER 0x0100
#define XINPUT_GAMEPAD_RIGHT_SHOULDER 0x0200
#define XINPUT_GAMEPAD_A 0x1000
#define XINPUT_GAMEPAD_B 0x2000
#define XINPUT_GAMEPAD_X 0x4000
#define XINPUT_GAMEPAD_Y 0x8000
/* No pads, or CTR_TEST_DRIVE's drivers (behost_platform.c). */
int Behost_TestPad(unsigned user, unsigned short *buttons, short *lx);
static inline DWORD XInputGetState(DWORD user, XINPUT_STATE *out)
{
	unsigned short buttons = 0;
	short lx = 0;
	memset(out, 0, sizeof(*out));
	if (!Behost_TestPad((unsigned)user, &buttons, &lx)) return ERROR_DEVICE_NOT_CONNECTED;
	out->Gamepad.wButtons = buttons;
	out->Gamepad.sThumbLX = lx;
	return ERROR_SUCCESS;
}
static inline DWORD XInputSetState(DWORD user, const XINPUT_VIBRATION *in) { (void)user; (void)in; return ERROR_DEVICE_NOT_CONNECTED; }
static inline void QueryPerformanceCounter(LARGE_INTEGER *out)
{
    struct timespec now; clock_gettime(CLOCK_MONOTONIC,&now);
    out->QuadPart=(int64_t)now.tv_sec*1000000000+now.tv_nsec;
}
static inline void QueryPerformanceFrequency(LARGE_INTEGER *out) { out->QuadPart=1000000000; }
static inline DWORD GetTickCount(void) { LARGE_INTEGER now; QueryPerformanceCounter(&now); return (DWORD)(now.QuadPart/1000000); }
static inline void Sleep(DWORD ms) { usleep(ms * 1000u); }
static inline void XLaunchNewImage(const char *image, void *data) { (void)image; (void)data; exit(0); }
#endif
