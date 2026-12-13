/* CPU faults. xSDK catches none: without a handler a fault either returns to
 * the dashboard within about two seconds (a store through a null pointer) or
 * freezes the console, and default.log just stops (issue #2's Papu's Pyramid
 * crash). As forever360 does (hardware-verified) and crab360/isaac360 after
 * it: RtlSetVectoredExceptionHandler (xboxkrnl ordinal 0x36D), given the
 * handler as both arguments, has the kernel call it on the faulting thread with
 * its first argument pointing to { record, context }. The record is Windows'
 * EXCEPTION_RECORD; the context holds IAR at 0x08, LR at 0x0C and r0-r31 as
 * doublewords from 0x18. Only a fault in the title's own code is taken (the
 * kernel and XAM raise and take exceptions of their own, and ending the title
 * inside a kernel call can stop the console): one report to default.log, the
 * log closed so its lines reach the drive, and back to the dashboard. The
 * addresses are the XEX's: the build's ctr360.map names them. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <xsdk/kernel.h>
#include <xsdk/log.h>
#include <xsdk/thread.h>

const char *Platform_WatchStageName(void);
const void *Platform_WatchTickAddress(void);
unsigned Platform_WatchBeatCount(void);

static volatile uint32_t s_inFault;

static uint32_t FaultRead32(uint32_t address) { return *(volatile const uint32_t *)(uintptr_t)address; }
/* A GPR's low word: the context keeps each as a doubleword. */
static uint32_t FaultGpr(uint32_t context, unsigned r) { return FaultRead32(context + 0x18 + 8 * r + 4); }

static int FaultIsCpuFault(uint32_t code)
{
	switch (code)
	{
	case 0xC0000005u: case 0xC000001Du: case 0xC0000096u: case 0x80000002u: case 0x80000001u:
	case 0xC0000094u: case 0xC0000095u: case 0xC00000FDu: case 0xC0000025u: case 0xC0000026u:
		return 1;
	default:
		return code >= 0xC000008Cu && code <= 0xC0000093u; /* floating point */
	}
}

/* The title's image starts at 0x82000000; below 0x80000000 is its heap and
 * stacks (a jump through a bad pointer). The kernel and XAM sit in between. */
static int FaultInTitle(uint32_t iar) { return iar < 0x80000000u || iar >= 0x82000000u; }

static int32_t FaultHandler(uint32_t first, uint32_t unused1, uint32_t unused2, uint32_t unused3)
{
	uint32_t record = FaultRead32(first), context = FaultRead32(first + 4);
	uint32_t code = FaultRead32(record), params = FaultRead32(record + 16);
	uint32_t p0 = params > 0 ? FaultRead32(record + 20) : 0, p1 = params > 1 ? FaultRead32(record + 24) : 0;
	uint32_t iar = FaultRead32(context + 0x08), lr = FaultRead32(context + 0x0C);
	const char *stage;
	uint32_t frame;
	int i;

	(void)unused1; (void)unused2; (void)unused3;
	if (!FaultIsCpuFault(code) || !FaultInTitle(iar)) return 0;          /* theirs: searched on */
	if (__atomic_exchange_n(&s_inFault, 1u, __ATOMIC_ACQUIRE)) return 0; /* one report */

	stage = Platform_WatchStageName();
	xsdk_log_write("[fault] code %08X at %08X, lr %08X; %s %08X; hardware thread %u, stage '%s', tick %08X, frame %u",
	               (unsigned)code, (unsigned)iar, (unsigned)lr,
	               code == 0xC0000005u ? (p0 ? "a write to" : "a read of") : "parameter", (unsigned)(params > 1 ? p1 : p0),
	               (unsigned)xsdk_thread_hardware_thread(), stage ? stage : "", (unsigned)(uintptr_t)Platform_WatchTickAddress(),
	               Platform_WatchBeatCount());
	xsdk_log_write("[fault] r1 %08X r3 %08X r4 %08X r5 %08X r6 %08X r7 %08X r8 %08X r9 %08X r10 %08X r11 %08X r31 %08X",
	               (unsigned)FaultGpr(context, 1), (unsigned)FaultGpr(context, 3), (unsigned)FaultGpr(context, 4),
	               (unsigned)FaultGpr(context, 5), (unsigned)FaultGpr(context, 6), (unsigned)FaultGpr(context, 7),
	               (unsigned)FaultGpr(context, 8), (unsigned)FaultGpr(context, 9), (unsigned)FaultGpr(context, 10),
	               (unsigned)FaultGpr(context, 11), (unsigned)FaultGpr(context, 31));
	/* The back chain: each stwu keeps the caller's frame at 0, and a frame's
	 * LR save word is 4 into its caller's. */
	frame = FaultGpr(context, 1);
	for (i = 0; i < 12 && frame >= 0x00070000u && frame < 0x7FFF0000u && !(frame & 3); i++)
	{
		uint32_t next = FaultRead32(frame);
		if (next <= frame || next - frame > 0x40000u || next >= 0x7FFF0000u) break;
		xsdk_log_write("[fault] frame %08X returns to %08X", (unsigned)next, (unsigned)FaultRead32(next + 4));
		frame = next;
	}
	xsdk_log_write("[fault] ending the title");
	xsdk_log_close(); /* default.log's lines reach the drive before the title ends */
	XamLoaderTerminateTitle();
	return 0;
}

void Platform_InstallFaultHandler(void)
{
	HANDLE kernel = 0;
	void *set = 0;
	uint32_t err = XexGetModuleHandle("xboxkrnl.exe", &kernel);
	typedef uint32_t (*SetHandler)(uint32_t first, uint32_t handler);

	if (err != 0 || XexGetProcedureAddress(kernel, 0x36D, &set) < 0 || !set)
	{
		xsdk_log_write("[fault] no RtlSetVectoredExceptionHandler (%08X): faults stay silent", (unsigned)err);
		return;
	}
	((SetHandler)set)((uint32_t)(uintptr_t)FaultHandler, (uint32_t)(uintptr_t)FaultHandler);
	xsdk_log_write("[fault] handler installed");
}
