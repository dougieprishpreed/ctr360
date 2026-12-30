/* First start without assets\ctr-u.bin: the player's own .bin beside
 * default.xex becomes it on the console, through the cook recipe built into
 * the XEX (platform/xsdk/cook_recipe.bin, from tools/xsdk/make_cook_recipe.py),
 * behind a screen of the SDK's text with a progress bar. The screen has the
 * GPU before the game's renderer takes it. Once the image is in place the
 * .bin and its .cue are deleted and the game starts again, finding the image
 * as any later start does. CTR Unlimited's xdelta patch beside the USA .bin
 * is applied as it converts (and deleted with it), so the player needn't patch
 * the .bin on a PC first; the .bin already patched converts as well. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <sys/stat.h>
#include <xsdk/gpu.h>
#include <xsdk/present.h>
#include <xsdk/text.h>
#include <xsdk/xam.h>
#include "platform/native_disc_cook.h"

#ifndef CTR360_COOK_RECIPE
#error "build.sh passes CTR360_COOK_RECIPE, the path of platform/xsdk/cook_recipe.bin"
#endif
__asm__(".section .rodata.ctr360_cook_recipe,\"a\"\n"
        "\t.balign 4\n"
        "\t.globl ctr360CookRecipe\n"
        "ctr360CookRecipe:\n"
        "\t.incbin \"" CTR360_COOK_RECIPE "\"\n"
        "\t.globl ctr360CookRecipeEnd\n"
        "ctr360CookRecipeEnd:\n"
        "\t.previous\n");
extern const unsigned char ctr360CookRecipe[], ctr360CookRecipeEnd[];

/* The same for CTR Unlimited's patched image (the retail .bin with the mod's
 * xdelta applied): its own size, so the image beside default.xex picks the recipe. */
#ifndef CTR360_COOK_RECIPE_CTRU
#error "build.sh passes CTR360_COOK_RECIPE_CTRU, the path of platform/xsdk/cook_recipe_ctru.bin"
#endif
__asm__(".section .rodata.ctr360_cook_recipe_ctru,\"a\"\n"
        "\t.balign 4\n"
        "\t.globl ctr360CookRecipeCtru\n"
        "ctr360CookRecipeCtru:\n"
        "\t.incbin \"" CTR360_COOK_RECIPE_CTRU "\"\n"
        "\t.globl ctr360CookRecipeCtruEnd\n"
        "ctr360CookRecipeCtruEnd:\n"
        "\t.previous\n");
extern const unsigned char ctr360CookRecipeCtru[], ctr360CookRecipeCtruEnd[];

/* Pinstripe's boss heads, which images converted before 1.0.4.0 kept as on
 * the disc (platform/xsdk/entry_patches.bin, from make_cook_recipe.py
 * --entry-patches): fixed in memory as the game reads them. */
#ifndef CTR360_ENTRY_PATCHES
#error "build.sh passes CTR360_ENTRY_PATCHES, the path of platform/xsdk/entry_patches.bin"
#endif
__asm__(".section .rodata.ctr360_entry_patches,\"a\"\n"
        "\t.balign 4\n"
        "\t.globl ctr360EntryPatches\n"
        "ctr360EntryPatches:\n"
        "\t.incbin \"" CTR360_ENTRY_PATCHES "\"\n"
        "\t.globl ctr360EntryPatchesEnd\n"
        "ctr360EntryPatchesEnd:\n"
        "\t.previous\n");
extern const unsigned char ctr360EntryPatches[], ctr360EntryPatchesEnd[];

void Platform_FixLoadedFile(int entry, void *bytes, int length)
{
    int result;
    if (entry < 0 || bytes == NULL || length <= 0) return;
    result = NativeDiscCook_PatchEntry(ctr360EntryPatches, (size_t)(ctr360EntryPatchesEnd - ctr360EntryPatches),
                                       (uint32_t)entry, bytes, (size_t)length);
    if (result > 0)
        Platform_Log("[disc] entry %d fixed as read: an image converted before 1.0.4.0 kept it as on the disc\n", entry);
    else if (result < 0)
        Platform_LogError("[disc] entry %d: the fix for older images doesn't apply; the XEX may be damaged\n", entry);
}

#define COOK_FOLDER "game:/"
#define COOK_IMAGE "game:/assets/ctr-u.bin"
#define COOK_PART "game:/assets/ctr-u.bin.part"
/* Launch data of the start after a conversion, which logs the rest of it. */
#define COOK_NOTE "ctr360-disc: "
#define COOK_FULL_BLOCK "\xe2\x96\x88"
#define COOK_LIGHT_SHADE "\xe2\x96\x91"
enum
{
    COOK_MARGIN = 80,
    COOK_BAR_CELLS = 40,
    COOK_LINE_GAP = 8,
    COOK_FRAME_MS = 100,
    COOK_BEGIN_TIMEOUT_MS = 5000,
    COOK_TEXT = 0xFFFFFFFF,
    COOK_DIM = 0xFFA0A0A0,
    COOK_BAR = 0xFFF0A020,
};

static uint32_t cookWidth, cookHeight, cookScale;
static int cookScreenOpen;

static int CookScreen_Open(void)
{
    if (!NT_SUCCESS(xsdk_gpu_open())) return 0;
    if (!NT_SUCCESS(xsdk_present_open(XSDK_DISPLAY_720P, 2, 1, &cookWidth, &cookHeight)))
    {
        xsdk_gpu_close();
        return 0;
    }
    if (!NT_SUCCESS(xsdk_text_open()))
    {
        xsdk_present_close();
        xsdk_gpu_close();
        return 0;
    }
    /* 64 columns at 720p, which every output gets where the scaler can be
     * planned; the kernel's own 640x480 gets half the size. */
    cookScale = cookWidth >= 1280 ? 2 : 1;
    cookScreenOpen = 1;
    return 1;
}

static void CookScreen_Close(void)
{
    if (!cookScreenOpen) return;
    xsdk_text_close();
    xsdk_present_close();
    xsdk_gpu_close();
    cookScreenOpen = 0;
}

/* ASCII text wrapped at spaces to the screen's width; returns the y below it. */
static int CookScreen_Paragraph(int y, uint32_t scale, uint32_t argb, const char *text)
{
    const int columns = ((int)cookWidth - 2 * COOK_MARGIN) / (XSDK_TEXT_CELL_WIDTH * (int)scale);
    char line[160];
    while (*text != 0)
    {
        int length = (int)strlen(text), take = length;
        const char *newline = strchr(text, '\n');
        if (newline != NULL && newline - text < take) take = (int)(newline - text);
        if (take > columns)
        {
            take = columns;
            while (take > 0 && text[take] != ' ') take--;
            if (take == 0) take = columns;
        }
        if (take >= (int)sizeof(line)) take = (int)sizeof(line) - 1;
        memcpy(line, text, (size_t)take);
        line[take] = 0;
        xsdk_text_draw(COOK_MARGIN, y, scale, argb, line);
        y += XSDK_TEXT_CELL_HEIGHT * (int)scale + COOK_LINE_GAP;
        text += take;
        while (*text == ' ' || *text == '\n') text++;
    }
    return y;
}

/* One frame: a title, a paragraph, then a bar (percent 0 to 100, or -1 for none) and a line under it. */
static void CookScreen_Frame(const char *title, const char *body, int percent, const char *footer)
{
    static const char cover[] = COOK_FULL_BLOCK COOK_FULL_BLOCK COOK_FULL_BLOCK COOK_FULL_BLOCK COOK_FULL_BLOCK
        COOK_FULL_BLOCK COOK_FULL_BLOCK COOK_FULL_BLOCK COOK_FULL_BLOCK COOK_FULL_BLOCK COOK_FULL_BLOCK
        COOK_FULL_BLOCK COOK_FULL_BLOCK COOK_FULL_BLOCK COOK_FULL_BLOCK COOK_FULL_BLOCK;
    uint32_t address;
    int y;
    if (!cookScreenOpen || !NT_SUCCESS(xsdk_present_begin(&address, COOK_BEGIN_TIMEOUT_MS))) return;
    xsdk_gpu_set_target(cookWidth, cookHeight);
    /* Black under the text: eDRAM holds anything until the first resolve clears it. */
    for (y = 0; y < (int)cookHeight; y += XSDK_TEXT_CELL_HEIGHT * 8) xsdk_text_draw(0, y, 8, 0xFF000000, cover);
    y = (int)cookHeight / 6;
    y = CookScreen_Paragraph(y, cookScale + 1, COOK_TEXT, title) + COOK_LINE_GAP * 2;
    y = CookScreen_Paragraph(y, cookScale, COOK_DIM, body) + COOK_LINE_GAP * 2;
    if (percent >= 0)
    {
        char bar[COOK_BAR_CELLS * 3 + 1], *at = bar;
        int i, filled = percent * COOK_BAR_CELLS / 100;
        for (i = 0; i < COOK_BAR_CELLS; i++)
        {
            memcpy(at, i < filled ? COOK_FULL_BLOCK : COOK_LIGHT_SHADE, 3);
            at += 3;
        }
        *at = 0;
        xsdk_text_draw(COOK_MARGIN, y, cookScale, COOK_BAR, bar);
        y += XSDK_TEXT_CELL_HEIGHT * (int)cookScale + COOK_LINE_GAP * 2;
    }
    if (footer != NULL) CookScreen_Paragraph(y, cookScale, COOK_TEXT, footer);
    xsdk_gpu_resolve(address, cookWidth, cookHeight, 0xFF000000);
    xsdk_present_end();
}

/* Shows the message until a button is pressed, then leaves for the dashboard. */
static void CookScreen_Fail(const char *title, const char *body)
{
    int released = 0;
    Platform_LogWarn("[disc] %s %s\n", title, body);
    for (;;)
    {
        XINPUT_STATE state;
        WORD buttons = 0;
        if (XInputGetState(0, &state) == ERROR_SUCCESS) buttons = state.Gamepad.wButtons;
        if (buttons == 0) released = 1;
        else if (released) break;
        Platform_WatchBeat();
        CookScreen_Frame(title, body, -1, "Press any button to exit.");
    }
    CookScreen_Close();
    Platform_Exit(1);
}

struct CookProgress
{
    char body[512];
    DWORD startMs, lastMs;
};

static void CookScreen_Progress(void *context, uint32_t done, uint32_t sectors)
{
    struct CookProgress *progress = context;
    const DWORD now = GetTickCount();
    char footer[96];
    Platform_WatchBeat();
    if (done != sectors && now - progress->lastMs < COOK_FRAME_MS) return;
    progress->lastMs = now;
    if (done > sectors / 20 && done < sectors)
    {
        const unsigned seconds = (unsigned)((uint64_t)(now - progress->startMs) * (sectors - done) / done / 1000);
        snprintf(footer, sizeof(footer), "%u%%, about %u minute%s left", (unsigned)((uint64_t)done * 100 / sectors),
                 seconds / 60 + 1, seconds / 60 ? "s" : "");
    }
    else snprintf(footer, sizeof(footer), "%u%%", (unsigned)((uint64_t)done * 100 / sectors));
    CookScreen_Frame("Converting your disc image", progress->body, (int)((uint64_t)done * 100 / sectors), footer);
}

/* A patch file whole (CTR Unlimited's is 6 MB); NULL when it can't be read. */
static unsigned char *Cook_ReadPatch(const char *path, uint64_t bytes)
{
    unsigned char *data;
    size_t got = 0;
    int file;
    if (bytes == 0 || bytes > (64u << 20)) return NULL;
    data = (unsigned char *)malloc((size_t)bytes);
    if (data == NULL) return NULL;
    file = open(path, O_RDONLY);
    if (file >= 0)
    {
        while (got < bytes)
        {
            size_t want = bytes - got < (1u << 20) ? (size_t)(bytes - got) : (1u << 20);
            ssize_t n = read(file, data + got, want);
            if (n <= 0) break;
            got += (size_t)n;
        }
        close(file);
    }
    if (got != bytes)
    {
        free(data);
        return NULL;
    }
    return data;
}

/* 1 when it made the image and the game couldn't start again, so this start
 * has to look for the image anew; 0 when nothing changed. */
int NativeXsdk_PrepareDisc(void)
{
    struct NativeDiscCookRecipe recipe, unlimited;
    struct NativeDiscCookPatch patch;
    struct CookProgress progress;
    struct stat info;
    char source[400], cue[400], body[512], note[XSDK_LAUNCH_DATA_MAX_BYTES + 1], self[300];
    char patchPath[400], otherPatch[400] = "";
    const char *name, *patchName = NULL;
    unsigned char *patchData = NULL;
    uint64_t bytes = 0, patchBytes = 0;
    uint32_t retailBytes;
    size_t noteBytes;
    int found, result;

    noteBytes = xsdk_launch_data(note, sizeof(note) - 1);
    note[noteBytes] = '\0';
    if (strncmp(note, COOK_NOTE, strlen(COOK_NOTE)) == 0) Platform_LogWarn("[disc] %s\n", note + strlen(COOK_NOTE));
    if (stat(COOK_IMAGE, &info) == 0 || stat("game:/assets/BIGFILE.BIG", &info) == 0) return 0;
    Platform_WatchStage("disc-convert");
    if (!NativeDiscCook_OpenRecipe(&recipe, ctr360CookRecipe, (size_t)(ctr360CookRecipeEnd - ctr360CookRecipe)) ||
        !NativeDiscCook_OpenRecipe(&unlimited, ctr360CookRecipeCtru, (size_t)(ctr360CookRecipeCtruEnd - ctr360CookRecipeCtru)))
    {
        Platform_LogError("[disc] the cook recipe in this XEX is damaged\n");
        return 0;
    }
    retailBytes = recipe.imageBytes;
    found = NativeDiscCook_FindImage(COOK_FOLDER, recipe.imageBytes, source, sizeof(source), &bytes);
    if (found && bytes == unlimited.imageBytes)
    {
        /* The retail image's size wins when both are here; this one is CTR Unlimited. */
        recipe = unlimited;
        Platform_LogWarn("[disc] %s has the size of the CTR Unlimited image\n", source);
    }
    else if (found && bytes == retailBytes)
    {
        /* CTR Unlimited's patch beside the USA image: the one that makes the image of its size */
        memset(&patch, 0, sizeof(patch));
        for (int i = 0; NativeDiscCook_FindPatch(COOK_FOLDER, i, patchPath, sizeof(patchPath), &patchBytes); i++)
        {
            unsigned char *data = Cook_ReadPatch(patchPath, patchBytes);
            if (data != NULL && NativeDiscCook_OpenPatch(&patch, data, (size_t)patchBytes) &&
                patch.targetBytes == unlimited.imageBytes && patch.sourceBytes <= retailBytes)
            {
                patchData = data;
                patchName = patchPath + strlen(COOK_FOLDER);
                break;
            }
            Platform_LogWarn("[disc] %s isn't CTR Unlimited 1.0.0's patch (%s, makes %lu bytes)\n", patchPath,
                             data == NULL ? "unreadable" : "read", (unsigned long)patch.targetBytes);
            free(data);
            memset(&patch, 0, sizeof(patch));
            if (otherPatch[0] == 0) snprintf(otherPatch, sizeof(otherPatch), "%s", patchPath + strlen(COOK_FOLDER));
        }
        if (patchData != NULL)
        {
            recipe = unlimited;
            Platform_LogWarn("[disc] %s patches %s to CTR Unlimited: %u windows, %lu bytes of the image read at most\n",
                             patchPath, source, (unsigned)patch.windows, (unsigned long)patch.sourceBytes);
        }
    }
    name = source + strlen(COOK_FOLDER);
    if (!CookScreen_Open())
    {
        Platform_LogError("[disc] no screen for the disc conversion\n");
        return 0;
    }
    if (!found)
    {
        CookScreen_Fail("CTR360 needs your disc image",
                        "Copy the .bin of your own Crash Team Racing disc (USA, SCUS-94426) into this folder, beside "
                        "default.xex, and start CTR360 again. It is converted here, on the console, once. For CTR "
                        "Unlimited 1.0.0, put its patch (CTR_UNLIMITED_V1.0.0.xdelta) beside the .bin as well: it is "
                        "applied as the .bin converts. A .bin already patched converts too.\n"
                        "A PC can convert it instead, with the converter in the CTR360-Xbox360 zip.");
    }
    if (bytes != retailBytes && bytes != unlimited.imageBytes)
    {
        snprintf(body, sizeof(body),
                 "%s is %lu bytes, so it isn't an image of the USA disc (SCUS-94426): that is a .bin of %lu bytes, "
                 "dumped with 2352-byte sectors (%lu once patched to CTR Unlimited 1.0.0). It was left as it is.",
                 name, (unsigned long)bytes, (unsigned long)retailBytes, (unsigned long)unlimited.imageBytes);
        CookScreen_Fail("This disc image can't be used", body);
    }
    if (patchData == NULL && otherPatch[0] != 0)
    {
        snprintf(body, sizeof(body),
                 "%s isn't CTR Unlimited 1.0.0's patch (CTR_UNLIMITED_V1.0.0.xdelta), the one CTR360 applies to the "
                 "USA disc's .bin. Take it out of this folder to convert the game as it is, or put that patch in its "
                 "place. Nothing was changed.",
                 otherPatch);
        CookScreen_Fail("This patch can't be used", body);
    }
    mkdir("game:/assets", 0777);
    if (patchData != NULL)
        snprintf(progress.body, sizeof(progress.body),
                 "%s, with %s applied, becomes assets\\ctr-u.bin: CTR Unlimited. This happens once and takes a few "
                 "minutes: keep the console on. Then both files are deleted and the game starts.",
                 name, patchName);
    else
        snprintf(progress.body, sizeof(progress.body),
                 "%s becomes assets\\ctr-u.bin. This happens once and takes a few minutes: keep the console on. "
                 "Then %s is deleted and the game starts.",
                 name, name);
    progress.startMs = progress.lastMs = GetTickCount();
    CookScreen_Progress(&progress, 0, recipe.imageBytes / 2352);
    Platform_LogWarn("[disc] converting %s\n", source);
    if (patchData != NULL)
        result = NativeDiscCook_ConvertPatched(&recipe, &patch, source, COOK_PART, CookScreen_Progress, &progress);
    else result = NativeDiscCook_Convert(&recipe, source, COOK_PART, CookScreen_Progress, &progress);
    free(patchData);
    if (result == NATIVE_DISC_COOK_OK && rename(COOK_PART, COOK_IMAGE) != 0)
    {
        unlink(COOK_PART);
        result = NATIVE_DISC_COOK_WRITE_FAILED;
    }
    Platform_LogWarn("[disc] conversion of %s: result %d in %lu ms\n", source, result,
                     (unsigned long)(GetTickCount() - progress.startMs));
    if (patchName != NULL)
        Platform_LogWarn("[disc] %s applied: %u reads of 256 KB from the image\n", patchName, (unsigned)patch.sourceBlocksRead);
    switch (result)
    {
    case NATIVE_DISC_COOK_OK:
        break;
    case NATIVE_DISC_COOK_MISMATCH:
        if (patchName != NULL)
        {
            snprintf(body, sizeof(body),
                     "%s with %s applied didn't come out as CTR Unlimited 1.0.0's image. Both were left as they are. "
                     "A clean dump of the USA disc (SCUS-94426) with that patch converts.",
                     name, patchName);
            CookScreen_Fail("This disc image can't be used", body);
        }
        snprintf(body, sizeof(body),
                 "%s has the size of the USA disc%s but not its data, so the copy didn't come out as the game "
                 "needs it. %s was left as it is. A clean dump of the disc converts, here or on a PC.",
                 name, recipe.imageBytes == unlimited.imageBytes ? " patched to CTR Unlimited 1.0.0" : "", name);
        CookScreen_Fail("This disc image can't be used", body);
        break;
    case NATIVE_DISC_COOK_PATCH_SOURCE:
        snprintf(body, sizeof(body),
                 "%s isn't the image %s was made for: that is a clean dump of the USA disc (SCUS-94426), dumped with "
                 "2352-byte sectors. Both were left as they are.",
                 name, patchName != NULL ? patchName : "the patch");
        CookScreen_Fail("This disc image can't be used", body);
        break;
    case NATIVE_DISC_COOK_BAD_PATCH:
        snprintf(body, sizeof(body), "%s is damaged: part of it doesn't read as a patch. It and %s were left as they are.",
                 patchName != NULL ? patchName : "The patch", name);
        CookScreen_Fail("The patch couldn't be applied", body);
        break;
    case NATIVE_DISC_COOK_READ_FAILED:
        snprintf(body, sizeof(body), "%s couldn't be read to the end. It was left as it is.", name);
        CookScreen_Fail("The disc image couldn't be read", body);
        break;
    case NATIVE_DISC_COOK_WRITE_FAILED:
        snprintf(body, sizeof(body),
                 "assets\\ctr-u.bin couldn't be written. It needs %u MB free on this drive. %s was left as it is.",
                 (unsigned)(recipe.imageBytes / 1000000 + 1), name);
        CookScreen_Fail("The converted image couldn't be saved", body);
        break;
    default:
        CookScreen_Fail("This copy of CTR360 is damaged", "Its disc conversion data is damaged. Install CTR360 again.");
        break;
    }
    /* The image is in place: the .bin, a .cue of the same name and the patch go. */
    unlink(source);
    if (patchName != NULL) unlink(patchPath);
    snprintf(cue, sizeof(cue), "%.*s.cue", (int)(strlen(source) - 4), source);
    unlink(cue);
    snprintf(cue, sizeof(cue), "%.*s.CUE", (int)(strlen(source) - 4), source);
    unlink(cue);
    Platform_LogWarn("[disc] %s converted into %s and deleted\n", source, COOK_IMAGE);
    CookScreen_Frame("Converting your disc image", progress.body, 100, "Done. Starting the game.");
    CookScreen_Close();
    /* A new start, as the player's own would be: the image is found from the
     * outset, and the renderer takes the GPU without the screen before it. */
    snprintf(note, sizeof(note), COOK_NOTE "the previous start converted %s in %lu ms", name,
             (unsigned long)(GetTickCount() - progress.startMs));
    name = ExLoadedImageName != NULL ? strrchr(ExLoadedImageName, '\\') : NULL;
    snprintf(self, sizeof(self), "game:/%s", name != NULL ? name + 1 : "default.xex");
    Platform_LogFlush();
    xsdk_launch(self, note, strlen(note) + 1);
    Platform_LogError("[disc] %s couldn't start again (errno %d); starting without that\n", self, errno);
    return 1;
}
