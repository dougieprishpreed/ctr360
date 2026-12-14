/* Byte-order test host (tools/behost/README.md): the console's game and
 * shared platform code, as platform/xsdk/main_xsdk.c builds it, with the
 * xSDK/Xbox back ends replaced by tools/behost/behost_platform.c. */
#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/native_assets.h"
#include "platform/native_log.h"
#include "platform/native_memory.h"
#include "platform/native_perf.h"
#include "platform/native_replay_scheduler.h"
#include "platform/native_savestate.h"

#include <platform.h>

#include "game/game_unity.h"

#include "game/zGlobal_RDATA.c"
#include "game/zGlobal_DATA.c"
#include "game/zGlobal_SDATA.c"

#undef RECT

#include "platform/native_disc_image.c"
#include "platform/native_assets.c"
#include "platform/native_audio.c"
#include "platform/native_memory.c"
#include "platform/native_checkpoint.c"
#include "platform/native_checkpoint_file.c"
#include "platform/native_cd.c"
#include "platform/native_gpu_links.c"
#include "platform/native_gpu.c"
#include "platform/native_gte_core.c"
#include "platform/native_inline_c.c"
#include "platform/native_libapi.c"
#include "platform/native_libetc.c"
#include "platform/native_libgte.c"
#include "platform/native_libgpu.c"
#include "platform/native_libpad.c"
#include "platform/native_libspu.c"
#include "behost_file.c"
#include "platform/native_memcard.c"
#include "platform/native_memcard_adapter.c"
#include "platform/native_perf.c"
#include "platform/native_trace.c"
#include "platform/native_replay_scheduler.c"
#include "platform/native_savestate.c"
#include "platform/native_state.c"
#include "platform/native_str.c"
#include "platform/native_config.c"
#include "behost_platform.c"
#include "platform/xbox360/native_xbox360_input.c"

int main(void)
{
	const char *basePath = "game:\\";
	int result;

	Platform_LogInit("ctr360-behost");
	Platform_InstallFaultHandler();
	Platform_Log("[CTR Native] Starting (byte-order test host, %s)\n", CTR_GTE_BIG_ENDIAN ? "big-endian" : "little-endian");
	if (!NativeAssets_Init(basePath) || !NativeAssets_Validate())
	{
		Platform_LogError("[CTR Native] assets missing under BEHOST_ROOT\n");
		Platform_Exit(1);
	}
	if (NativeMemcard_SetRoot("game:\\memcards") != NATIVE_MEMCARD_OK)
	{
		Platform_LogError("[memcard] Failed to configure game:\\memcards\n");
		Platform_Exit(1);
	}
	Platform_Init("Crash Team Racing", 1280, 720);
	if (!s_platformInitialized)
		Platform_Exit(1);
	Platform_InitScratchpad();
	Platform_RepairResidentPointers(0);
	result = CTR_Main();
	Platform_Exit(result);
	return result;
}
