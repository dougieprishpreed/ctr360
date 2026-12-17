#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "platform/native_disc_cook.h"

#ifndef O_BINARY
#define O_BINARY 0
#endif

/* The player's .bin holds raw 2352-byte sectors, each with 2048 data bytes
 * after a 24-byte header; the recipe counts in those data bytes, the disc's
 * sectors end to end (tools/xsdk/make_cook_recipe.py has its format). The
 * copy keeps every byte but the fields the recipe reverses, and the CRC-32 of
 * the whole copy must be the one the recipe carries: the PC converter's image
 * of the USA disc. */
enum
{
    DISC_COOK_SECTOR = 2352,
    DISC_COOK_DATA_OFFSET = 24,
    DISC_COOK_DATA_BYTES = 2048,
    DISC_COOK_CHUNK_SECTORS = 448, /* about 1 MB a read and a write */
    DISC_COOK_HEADER_BYTES = 20,
    DISC_COOK_VERSION = 1,
};

struct DiscCookCursor
{
    const unsigned char *at, *end;
    uint32_t dataEnd;
    /* A repeat being expanded: its pattern, and where in it. */
    const unsigned char *repeat, *patternAt;
    uint32_t firstGap, patternRuns, times, time, index;
    /* The run being applied: its next element, the element's bytes, how many are left. */
    uint32_t next, element, left;
    uint32_t runs;
};

static uint32_t DiscCook_Read32(const unsigned char *at)
{
    return (uint32_t)at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

int NativeDiscCook_OpenRecipe(struct NativeDiscCookRecipe *recipe, const void *bytes, size_t length)
{
    const unsigned char *at = bytes;
    if (length < DISC_COOK_HEADER_BYTES || memcmp(at, "CTRC", 4) != 0 || DiscCook_Read32(at + 4) != DISC_COOK_VERSION)
        return 0;
    recipe->bytes = at;
    recipe->end = at + length;
    recipe->imageBytes = DiscCook_Read32(at + 8);
    recipe->crc = DiscCook_Read32(at + 12);
    recipe->runs = DiscCook_Read32(at + 16);
    return recipe->imageBytes != 0 && recipe->imageBytes % DISC_COOK_SECTOR == 0;
}

static int DiscCook_Number(const unsigned char **at, const unsigned char *end, uint32_t *value)
{
    uint32_t result = 0;
    unsigned shift;
    for (shift = 0; shift <= 28 && *at < end; shift += 7)
    {
        unsigned char byte = *(*at)++;
        result |= (uint32_t)(byte & 0x7f) << shift;
        if ((byte & 0x80) == 0)
        {
            *value = result;
            return 1;
        }
    }
    return 0;
}

/* The next run into the cursor: 1, or 0 at the recipe's end, or -1 when it is damaged. */
static int DiscCook_NextRun(struct DiscCookCursor *c)
{
    uint32_t gap, kind, count, skip, i;
    for (;;)
    {
        if (c->repeat != NULL)
        {
            if (c->index == c->patternRuns)
            {
                c->index = 0;
                c->patternAt = c->repeat;
                if (++c->time == c->times)
                {
                    c->repeat = NULL;
                    continue;
                }
            }
            if (!DiscCook_Number(&c->patternAt, c->end, &gap) || c->patternAt == c->end) return -1;
            kind = *c->patternAt++;
            if (!DiscCook_Number(&c->patternAt, c->end, &count)) return -1;
            if (c->time == 0 && c->index == 0) gap = c->firstGap;
            c->index++;
            break;
        }
        if (c->at == c->end) return 0;
        if (!DiscCook_Number(&c->at, c->end, &gap) || c->at == c->end) return -1;
        kind = *c->at++;
        if (kind != 0)
        {
            if (!DiscCook_Number(&c->at, c->end, &count)) return -1;
            break;
        }
        /* A repeat: its pattern of runs follows, then the next instruction. */
        if (!DiscCook_Number(&c->at, c->end, &c->patternRuns) || !DiscCook_Number(&c->at, c->end, &c->times) ||
            c->patternRuns == 0 || c->times == 0)
            return -1;
        c->repeat = c->patternAt = c->at;
        for (i = 0; i < c->patternRuns; i++)
        {
            if (!DiscCook_Number(&c->at, c->end, &skip) || c->at == c->end) return -1;
            c->at++;
            if (!DiscCook_Number(&c->at, c->end, &skip)) return -1;
        }
        c->firstGap = gap;
        c->time = 0;
        c->index = 0;
    }
    if ((kind != 2 && kind != 4) || count == 0 || gap > UINT32_MAX - c->dataEnd ||
        count > (UINT32_MAX - c->dataEnd - gap) / kind)
        return -1;
    c->next = c->dataEnd + gap;
    c->element = kind;
    c->left = count;
    c->dataEnd = c->next + kind * count;
    c->runs++;
    return 1;
}

static unsigned char *DiscCook_Byte(unsigned char *buffer, uint32_t firstSector, uint32_t data)
{
    return buffer + (data / DISC_COOK_DATA_BYTES - firstSector) * DISC_COOK_SECTOR + DISC_COOK_DATA_OFFSET +
           data % DISC_COOK_DATA_BYTES;
}

/* Reverses each element that ends inside the data of the buffer's sectors, which start at firstSector: 1 when
 * the next element runs past them (it starts in the last sector, which the next call holds again), 0 when the
 * recipe is done, -1 when it is damaged. */
static int DiscCook_Apply(struct DiscCookCursor *c, unsigned char *buffer, uint32_t firstSector, uint32_t sectors)
{
    const uint32_t dataStart = firstSector * DISC_COOK_DATA_BYTES;
    const uint32_t dataEnd = (firstSector + sectors) * DISC_COOK_DATA_BYTES;
    for (;;)
    {
        uint32_t within, fit, n, i;
        unsigned char *p, t;
        if (c->left == 0)
        {
            int next = DiscCook_NextRun(c);
            if (next <= 0) return next;
        }
        if (c->next < dataStart) return -1;
        if (c->next + c->element > dataEnd) return 1;
        within = c->next % DISC_COOK_DATA_BYTES;
        p = DiscCook_Byte(buffer, firstSector, c->next);
        if (within + c->element <= DISC_COOK_DATA_BYTES)
        {
            /* As many of the run's elements as this sector holds. */
            fit = (DISC_COOK_DATA_BYTES - within) / c->element;
            n = c->left < fit ? c->left : fit;
            if (c->element == 2)
            {
                for (i = 0; i < n; i++, p += 2)
                {
                    t = p[0]; p[0] = p[1]; p[1] = t;
                }
            }
            else
            {
                for (i = 0; i < n; i++, p += 4)
                {
                    t = p[0]; p[0] = p[3]; p[3] = t;
                    t = p[1]; p[1] = p[2]; p[2] = t;
                }
            }
            c->next += n * c->element;
            c->left -= n;
        }
        else
        {
            /* Across the sector's end: its other bytes start the next sector's data. */
            unsigned char *at[4];
            for (i = 0; i < c->element; i++) at[i] = DiscCook_Byte(buffer, firstSector, c->next + i);
            for (i = 0; i < c->element / 2; i++)
            {
                t = *at[i]; *at[i] = *at[c->element - 1 - i]; *at[c->element - 1 - i] = t;
            }
            c->next += c->element;
            c->left--;
        }
    }
}

static uint32_t DiscCook_Crc32(uint32_t crc, const unsigned char *bytes, size_t length)
{
    static uint32_t table[256];
    size_t i;
    if (table[1] == 0)
    {
        uint32_t n, k, value;
        for (n = 0; n < 256; n++)
        {
            value = n;
            for (k = 0; k < 8; k++) value = (value & 1) ? 0xedb88320u ^ (value >> 1) : value >> 1;
            table[n] = value;
        }
    }
    crc = ~crc;
    for (i = 0; i < length; i++) crc = table[(crc ^ bytes[i]) & 0xff] ^ (crc >> 8);
    return ~crc;
}

/* Reverses each element of the runs in bytes, whose first byte is offset 0;
 * with bytes NULL only checks they stay inside length. 0 if they don't, or
 * the instructions are damaged, or they aren't runs runs. */
static int DiscCook_PatchRuns(const unsigned char *at, const unsigned char *end, uint32_t runs, unsigned char *bytes,
                              uint32_t length)
{
    struct DiscCookCursor c;
    int got;
    memset(&c, 0, sizeof(c));
    c.at = at;
    c.end = end;
    while ((got = DiscCook_NextRun(&c)) == 1)
    {
        if (c.dataEnd > length) return 0;
        if (bytes == NULL) continue;
        for (; c.left; c.left--, c.next += c.element)
        {
            unsigned char *e = bytes + c.next, t = e[0];
            if (c.element == 2)
            {
                e[0] = e[1];
                e[1] = t;
            }
            else
            {
                e[0] = e[3];
                e[3] = t;
                t = e[1];
                e[1] = e[2];
                e[2] = t;
            }
        }
    }
    return got == 0 && c.runs == runs;
}

int NativeDiscCook_PatchEntry(const void *patches, size_t patchBytes, uint32_t entry, unsigned char *bytes,
                              size_t length)
{
    const unsigned char *at = patches, *end = at + patchBytes;
    uint32_t records, r, i;
    if (patchBytes < 12 || memcmp(at, "CTRP", 4) != 0 || DiscCook_Read32(at + 4) != DISC_COOK_VERSION) return -1;
    records = DiscCook_Read32(at + 8);
    at += 12;
    for (r = 0; r < records; r++)
    {
        uint32_t count, size, before, after, runs, body;
        int mine = 0;
        if (end - at < 4) return -1;
        count = DiscCook_Read32(at);
        at += 4;
        if (count > (size_t)(end - at) / 4) return -1;
        for (i = 0; i < count; i++) mine |= DiscCook_Read32(at + 4 * i) == entry;
        at += 4 * count;
        if (end - at < 20) return -1;
        size = DiscCook_Read32(at);
        before = DiscCook_Read32(at + 4);
        after = DiscCook_Read32(at + 8);
        runs = DiscCook_Read32(at + 12);
        body = DiscCook_Read32(at + 16);
        at += 20;
        if (body > (size_t)(end - at)) return -1;
        if (mine)
        {
            if (length < size || DiscCook_Crc32(0, bytes, size) != before) return 0;
            if (!DiscCook_PatchRuns(at, at + body, runs, NULL, size)) return -1;
            DiscCook_PatchRuns(at, at + body, runs, bytes, size);
            if (DiscCook_Crc32(0, bytes, size) == after) return 1;
            /* Each reversal is its own inverse: put the bytes back. */
            DiscCook_PatchRuns(at, at + body, runs, bytes, size);
            return -1;
        }
        at += body;
    }
    return 0;
}

static int DiscCook_ReadAll(int file, unsigned char *at, size_t length)
{
    while (length > 0)
    {
        ssize_t got = read(file, at, length);
        if (got <= 0) return 0;
        at += got;
        length -= (size_t)got;
    }
    return 1;
}

static int DiscCook_WriteAll(int file, const unsigned char *at, size_t length)
{
    while (length > 0)
    {
        ssize_t put = write(file, at, length);
        if (put <= 0) return 0;
        at += put;
        length -= (size_t)put;
    }
    return 1;
}

/* --- xdelta3 patches: RFC 3284 VCDIFF --- */

enum
{
    DISC_PATCH_NOOP = 0,
    DISC_PATCH_ADD,
    DISC_PATCH_RUN,
    DISC_PATCH_COPY,
    DISC_PATCH_WINDOW_MAX = 64 << 20,  /* xdelta3 makes 8 MB windows */
    DISC_PATCH_BLOCK = 256 << 10,      /* source reads */
    DISC_PATCH_BLOCKS = 256,           /* 64 MB of them held: CTR Unlimited's patch then reads each block of the USA image it uses once (577 MB; 32 MB: 1124) */
    DISC_PATCH_NEAR = 4,
    DISC_PATCH_SAME = 3 * 256,
};

/* RFC 3284 section 5.6: the default code table (type, size, mode for two instructions). */
static unsigned char s_discPatchCode[256][6];

static void DiscPatch_BuildCodeTable(void)
{
    int n = 0;
    if (s_discPatchCode[0][0] == DISC_PATCH_RUN) return;
    memset(s_discPatchCode, 0, sizeof(s_discPatchCode));
#define DISC_PATCH_CODE(t1, s1, m1, t2, s2, m2)                                                                        \
    do                                                                                                               \
    {                                                                                                                \
        unsigned char *entry_ = s_discPatchCode[n++];                                                                \
        entry_[0] = (t1), entry_[1] = (s1), entry_[2] = (m1), entry_[3] = (t2), entry_[4] = (s2), entry_[5] = (m2);  \
    } while (0)
    DISC_PATCH_CODE(DISC_PATCH_RUN, 0, 0, DISC_PATCH_NOOP, 0, 0);
    for (int s = 0; s < 18; s++) DISC_PATCH_CODE(DISC_PATCH_ADD, s, 0, DISC_PATCH_NOOP, 0, 0);
    for (int m = 0; m < 9; m++)
    {
        DISC_PATCH_CODE(DISC_PATCH_COPY, 0, m, DISC_PATCH_NOOP, 0, 0);
        for (int s = 4; s < 19; s++) DISC_PATCH_CODE(DISC_PATCH_COPY, s, m, DISC_PATCH_NOOP, 0, 0);
    }
    for (int m = 0; m < 6; m++)
        for (int a = 1; a < 5; a++)
            for (int c = 4; c < 7; c++) DISC_PATCH_CODE(DISC_PATCH_ADD, a, 0, DISC_PATCH_COPY, c, m);
    for (int m = 6; m < 9; m++)
        for (int a = 1; a < 5; a++) DISC_PATCH_CODE(DISC_PATCH_ADD, a, 0, DISC_PATCH_COPY, 4, m);
    for (int m = 0; m < 9; m++) DISC_PATCH_CODE(DISC_PATCH_COPY, 4, m, DISC_PATCH_ADD, 1, 0);
#undef DISC_PATCH_CODE
}

static int DiscPatch_Number(const unsigned char **at, const unsigned char *end, uint64_t *value)
{
    uint64_t v = 0;
    unsigned char c;
    int digits = 0;
    do
    {
        if (*at >= end || ++digits > 9) return 0;
        c = *(*at)++;
        v = (v << 7) | (c & 0x7f);
    } while (c & 0x80);
    *value = v;
    return 1;
}

struct DiscPatchWindow
{
    uint64_t segmentBytes, segmentAt;
    uint32_t targetBytes, adler;
    int fromSource, hasAdler;
    const unsigned char *data, *dataEnd, *inst, *instEnd, *addr, *addrEnd, *next;
};

/* A window's header and its sections' bounds; 0 when it isn't one this reads. */
static int DiscPatch_Window(const unsigned char *at, const unsigned char *end, struct DiscPatchWindow *w)
{
    uint64_t deltaBytes, targetBytes, dataBytes, instBytes, addrBytes;
    unsigned char indicator;
    if (at >= end) return 0;
    indicator = *at++;
    /* VCD_SOURCE 1, VCD_TARGET 2 (a segment of the output before: not made by xdelta3's defaults), VCD_ADLER32 4 */
    if ((indicator & ~5u) != 0) return 0;
    memset(w, 0, sizeof(*w));
    w->fromSource = indicator & 1;
    w->hasAdler = (indicator & 4) != 0;
    if (w->fromSource &&
        (!DiscPatch_Number(&at, end, &w->segmentBytes) || !DiscPatch_Number(&at, end, &w->segmentAt))) return 0;
    if (!DiscPatch_Number(&at, end, &deltaBytes) || deltaBytes > (uint64_t)(end - at)) return 0;
    end = at + deltaBytes;
    if (!DiscPatch_Number(&at, end, &targetBytes) || targetBytes == 0 || targetBytes > DISC_PATCH_WINDOW_MAX) return 0;
    w->targetBytes = (uint32_t)targetBytes;
    /* no section compressed (xdelta3 -S none: its default for these) */
    if (at >= end || *at++ != 0) return 0;
    if (!DiscPatch_Number(&at, end, &dataBytes) || !DiscPatch_Number(&at, end, &instBytes) ||
        !DiscPatch_Number(&at, end, &addrBytes)) return 0;
    if (w->hasAdler)
    {
        if (end - at < 4) return 0;
        w->adler = ((uint32_t)at[0] << 24) | ((uint32_t)at[1] << 16) | ((uint32_t)at[2] << 8) | at[3];
        at += 4;
    }
    if (dataBytes > (uint64_t)(end - at)) return 0;
    w->data = at;
    w->dataEnd = at += dataBytes;
    if (instBytes > (uint64_t)(end - at)) return 0;
    w->inst = at;
    w->instEnd = at += instBytes;
    if (addrBytes != (uint64_t)(end - at)) return 0;
    w->addr = at;
    w->addrEnd = w->next = at + addrBytes;
    return 1;
}

int NativeDiscCook_OpenPatch(struct NativeDiscCookPatch *patch, const void *bytes, size_t length)
{
    const unsigned char *at = (const unsigned char *)bytes, *end = at + length;
    struct DiscPatchWindow w;
    uint64_t appBytes;
    memset(patch, 0, sizeof(*patch));
    if (length < 5 || at[0] != 0xd6 || at[1] != 0xc3 || at[2] != 0xc4 || at[3] != 0) return 0;
    /* VCD_DECOMPRESS 1 and VCD_CODETABLE 2 aren't read; VCD_APPHEADER 4 is skipped */
    if ((at[4] & ~4u) != 0) return 0;
    at += 5;
    if (at[-1] & 4)
    {
        if (!DiscPatch_Number(&at, end, &appBytes) || appBytes > (uint64_t)(end - at)) return 0;
        at += appBytes;
    }
    patch->bytes = (const unsigned char *)bytes;
    patch->end = end;
    patch->firstWindow = at;
    while (at < end)
    {
        if (!DiscPatch_Window(at, end, &w)) return 0;
        if (w.fromSource && w.segmentAt + w.segmentBytes > patch->sourceBytes) patch->sourceBytes = w.segmentAt + w.segmentBytes;
        if (w.targetBytes > patch->largestWindow) patch->largestWindow = w.targetBytes;
        patch->targetBytes += w.targetBytes;
        patch->windows++;
        at = w.next;
    }
    return patch->windows > 0;
}

static uint32_t DiscPatch_Adler32(const unsigned char *at, size_t length)
{
    uint32_t a = 1, b = 0;
    while (length > 0)
    {
        size_t n = length < 5552 ? length : 5552;
        length -= n;
        while (n--)
        {
            a += *at++;
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return (b << 16) | a;
}

/* What the conversion reads: the image itself, or the patch's output over it. */
struct DiscCookInput
{
    int file;
    const struct NativeDiscCookPatch *patch;
    const unsigned char *next; /* the window after the one held */
    unsigned char *window;     /* the window made */
    uint32_t windowBytes, windowAt;
    uint64_t sourceBytes;
    unsigned char *blocks; /* source blocks held, by block number modulo DISC_PATCH_BLOCKS */
    uint32_t blockTag[DISC_PATCH_BLOCKS];
    uint32_t blocksRead;
    int failure;
};

static int DiscCook_ReadAll(int file, unsigned char *at, size_t length);

/* length bytes of the source from at, through the block cache */
static int DiscPatch_Source(struct DiscCookInput *in, uint64_t at, unsigned char *out, uint64_t length)
{
    while (length > 0)
    {
        uint64_t block = at / DISC_PATCH_BLOCK;
        uint32_t slot = (uint32_t)(block % DISC_PATCH_BLOCKS), offset = (uint32_t)(at % DISC_PATCH_BLOCK);
        uint64_t start = block * DISC_PATCH_BLOCK;
        uint32_t valid = in->sourceBytes - start < DISC_PATCH_BLOCK ? (uint32_t)(in->sourceBytes - start) : DISC_PATCH_BLOCK;
        uint32_t n = length < DISC_PATCH_BLOCK - offset ? (uint32_t)length : DISC_PATCH_BLOCK - offset;
        unsigned char *held = in->blocks + (size_t)slot * DISC_PATCH_BLOCK;
        if (at >= in->sourceBytes || offset + n > valid)
        {
            in->failure = NATIVE_DISC_COOK_BAD_PATCH;
            return 0;
        }
        if (in->blockTag[slot] != (uint32_t)block + 1)
        {
            if (lseek(in->file, (off_t)start, SEEK_SET) != (off_t)start || !DiscCook_ReadAll(in->file, held, valid))
            {
                in->failure = NATIVE_DISC_COOK_READ_FAILED;
                return 0;
            }
            in->blockTag[slot] = (uint32_t)block + 1;
            in->blocksRead++;
        }
        memcpy(out, held + offset, n);
        out += n;
        at += n;
        length -= n;
    }
    return 1;
}

/* Makes the next window of the patch's output. */
static int DiscPatch_Decode(struct DiscCookInput *in)
{
    struct DiscPatchWindow w;
    uint64_t near[DISC_PATCH_NEAR] = {0}, same[DISC_PATCH_SAME];
    const unsigned char *data, *inst, *addr;
    unsigned char *t = in->window;
    uint32_t made = 0;
    int nearNext = 0;

    if (!DiscPatch_Window(in->next, in->patch->end, &w) || w.targetBytes > in->patch->largestWindow)
    {
        in->failure = NATIVE_DISC_COOK_BAD_PATCH;
        return 0;
    }
    memset(same, 0, sizeof(same));
    data = w.data;
    inst = w.inst;
    addr = w.addr;
    while (inst < w.instEnd)
    {
        const unsigned char *code = s_discPatchCode[*inst++];
        for (int half = 0; half < 2; half++)
        {
            int type = code[half * 3], mode = code[half * 3 + 2];
            uint64_t size = code[half * 3 + 1], a, here;
            if (type == DISC_PATCH_NOOP) continue;
            if (size == 0 && !DiscPatch_Number(&inst, w.instEnd, &size)) goto bad;
            if (size > w.targetBytes - made) goto bad;
            if (type == DISC_PATCH_ADD)
            {
                if (size > (uint64_t)(w.dataEnd - data)) goto bad;
                memcpy(t + made, data, (size_t)size);
                data += size;
            }
            else if (type == DISC_PATCH_RUN)
            {
                if (data >= w.dataEnd) goto bad;
                memset(t + made, *data++, (size_t)size);
            }
            else
            {
                uint64_t v, fromSource;
                here = w.segmentBytes + made;
                if (mode >= 2 + DISC_PATCH_NEAR)
                {
                    if (addr >= w.addrEnd) goto bad;
                    a = same[(mode - 2 - DISC_PATCH_NEAR) * 256 + *addr++];
                }
                else
                {
                    if (!DiscPatch_Number(&addr, w.addrEnd, &v)) goto bad;
                    if (mode == 0) a = v;
                    else if (mode == 1)
                    {
                        if (v > here) goto bad;
                        a = here - v;
                    }
                    else a = near[mode - 2] + v;
                }
                if (a >= here) goto bad;
                near[nearNext] = a;
                nearNext = (nearNext + 1) % DISC_PATCH_NEAR;
                same[a % DISC_PATCH_SAME] = a;
                /* from the source segment, then from this window's output (which may run on into itself) */
                fromSource = a < w.segmentBytes ? (w.segmentBytes - a < size ? w.segmentBytes - a : size) : 0;
                if (fromSource > 0 && !DiscPatch_Source(in, w.segmentAt + a, t + made, fromSource)) return 0;
                if (fromSource < size)
                {
                    uint32_t from = (uint32_t)(a + fromSource - w.segmentBytes), to = made + (uint32_t)fromSource;
                    uint32_t n = (uint32_t)(size - fromSource);
                    if (from + n <= to) memcpy(t + to, t + from, n);
                    else
                        for (uint32_t k = 0; k < n; k++) t[to + k] = t[from + k];
                }
            }
            made += (uint32_t)size;
        }
    }
    if (made != w.targetBytes) goto bad;
    if (w.hasAdler && DiscPatch_Adler32(t, made) != w.adler)
    {
        in->failure = NATIVE_DISC_COOK_PATCH_SOURCE;
        return 0;
    }
    in->windowBytes = made;
    in->windowAt = 0;
    in->next = w.next;
    return 1;
bad:
    in->failure = NATIVE_DISC_COOK_BAD_PATCH;
    return 0;
}

static int DiscCook_Input(struct DiscCookInput *in, unsigned char *at, size_t length)
{
    if (in->patch == NULL)
    {
        if (DiscCook_ReadAll(in->file, at, length)) return 1;
        in->failure = NATIVE_DISC_COOK_READ_FAILED;
        return 0;
    }
    while (length > 0)
    {
        uint32_t n;
        if (in->windowAt == in->windowBytes)
        {
            if (in->next >= in->patch->end)
            {
                in->failure = NATIVE_DISC_COOK_BAD_PATCH;
                return 0;
            }
            if (!DiscPatch_Decode(in)) return 0;
        }
        n = in->windowBytes - in->windowAt < length ? in->windowBytes - in->windowAt : (uint32_t)length;
        memcpy(at, in->window + in->windowAt, n);
        in->windowAt += n;
        at += n;
        length -= n;
    }
    return 1;
}

static int DiscCook_Run(const struct NativeDiscCookRecipe *recipe, struct DiscCookInput *input, const char *destination,
                        NativeDiscCookProgress progress, void *context)
{
    struct DiscCookCursor cursor;
    const uint32_t sectors = recipe->imageBytes / DISC_COOK_SECTOR;
    uint32_t done = 0, readSectors = 0, carried = 0, crc = 0;
    unsigned char *buffer;
    int out, result = NATIVE_DISC_COOK_OK;

    out = open(destination, O_WRONLY | O_CREAT | O_TRUNC | O_BINARY, 0644);
    if (out < 0) return NATIVE_DISC_COOK_WRITE_FAILED;
    buffer = malloc((size_t)(DISC_COOK_CHUNK_SECTORS + 1) * DISC_COOK_SECTOR);
    memset(&cursor, 0, sizeof(cursor));
    cursor.at = recipe->bytes + DISC_COOK_HEADER_BYTES;
    cursor.end = recipe->end;
    if (buffer == NULL) result = NATIVE_DISC_COOK_READ_FAILED;
    while (result == NATIVE_DISC_COOK_OK && done < sectors)
    {
        uint32_t want = sectors - readSectors < DISC_COOK_CHUNK_SECTORS ? sectors - readSectors : DISC_COOK_CHUNK_SECTORS;
        uint32_t held, writeSectors;
        int state, last;
        if (!DiscCook_Input(input, buffer + (size_t)carried * DISC_COOK_SECTOR, (size_t)want * DISC_COOK_SECTOR))
        {
            result = input->failure;
            break;
        }
        readSectors += want;
        held = carried + want;
        last = readSectors == sectors;
        state = DiscCook_Apply(&cursor, buffer, readSectors - held, held);
        if (state < 0 || (last && state != 0))
        {
            result = NATIVE_DISC_COOK_BAD_RECIPE;
            break;
        }
        /* Hold the last sector back: an element may run on into the next. */
        writeSectors = last ? held : held - 1;
        crc = DiscCook_Crc32(crc, buffer, (size_t)writeSectors * DISC_COOK_SECTOR);
        if (!DiscCook_WriteAll(out, buffer, (size_t)writeSectors * DISC_COOK_SECTOR))
        {
            result = NATIVE_DISC_COOK_WRITE_FAILED;
            break;
        }
        done += writeSectors;
        if (!last)
        {
            memmove(buffer, buffer + (size_t)writeSectors * DISC_COOK_SECTOR, DISC_COOK_SECTOR);
            carried = 1;
        }
        if (progress != NULL) progress(context, done, sectors);
    }
    free(buffer);
    if (result == NATIVE_DISC_COOK_OK && fsync(out) != 0) result = NATIVE_DISC_COOK_WRITE_FAILED;
    if (close(out) != 0 && result == NATIVE_DISC_COOK_OK) result = NATIVE_DISC_COOK_WRITE_FAILED;
    if (result == NATIVE_DISC_COOK_OK && cursor.runs != recipe->runs) result = NATIVE_DISC_COOK_BAD_RECIPE;
    if (result == NATIVE_DISC_COOK_OK && crc != recipe->crc) result = NATIVE_DISC_COOK_MISMATCH;
    if (result != NATIVE_DISC_COOK_OK) unlink(destination);
    return result;
}

int NativeDiscCook_Convert(const struct NativeDiscCookRecipe *recipe, const char *source, const char *destination,
                           NativeDiscCookProgress progress, void *context)
{
    struct DiscCookInput input;
    struct stat info;
    int result;
    if (stat(source, &info) != 0) return NATIVE_DISC_COOK_READ_FAILED;
    if ((uint64_t)info.st_size != recipe->imageBytes) return NATIVE_DISC_COOK_WRONG_SIZE;
    memset(&input, 0, sizeof(input));
    input.file = open(source, O_RDONLY | O_BINARY);
    if (input.file < 0) return NATIVE_DISC_COOK_READ_FAILED;
    result = DiscCook_Run(recipe, &input, destination, progress, context);
    close(input.file);
    return result;
}

int NativeDiscCook_ConvertPatched(const struct NativeDiscCookRecipe *recipe, struct NativeDiscCookPatch *patch,
                                  const char *source, const char *destination, NativeDiscCookProgress progress,
                                  void *context)
{
    struct DiscCookInput *input;
    struct stat info;
    int result;
    if (patch->targetBytes != recipe->imageBytes) return NATIVE_DISC_COOK_WRONG_SIZE;
    if (stat(source, &info) != 0) return NATIVE_DISC_COOK_READ_FAILED;
    if ((uint64_t)info.st_size < patch->sourceBytes) return NATIVE_DISC_COOK_WRONG_SIZE;
    DiscPatch_BuildCodeTable();
    input = (struct DiscCookInput *)calloc(1, sizeof(*input));
    if (input == NULL) return NATIVE_DISC_COOK_READ_FAILED;
    input->patch = patch;
    input->next = patch->firstWindow;
    input->sourceBytes = (uint64_t)info.st_size;
    input->window = (unsigned char *)malloc(patch->largestWindow);
    input->blocks = (unsigned char *)malloc((size_t)DISC_PATCH_BLOCKS * DISC_PATCH_BLOCK);
    input->file = open(source, O_RDONLY | O_BINARY);
    if (input->window == NULL || input->blocks == NULL || input->file < 0) result = NATIVE_DISC_COOK_READ_FAILED;
    else result = DiscCook_Run(recipe, input, destination, progress, context);
    /* every window used */
    if (result == NATIVE_DISC_COOK_OK && (input->next != patch->end || input->windowAt != input->windowBytes))
    {
        unlink(destination);
        result = NATIVE_DISC_COOK_BAD_PATCH;
    }
    patch->sourceBlocksRead = input->blocksRead;
    if (input->file >= 0) close(input->file);
    free(input->window);
    free(input->blocks);
    free(input);
    return result;
}

int NativeDiscCook_FindPatch(const char *folder, int index, char *out, size_t outBytes, uint64_t *bytes)
{
    DIR *dir;
    struct dirent *entry;
    struct stat info;
    char path[512];
    int found = 0;
    dir = opendir(folder);
    if (dir == NULL) return 0;
    while ((entry = readdir(dir)) != NULL)
    {
        size_t length = strlen(entry->d_name);
        if (length < 8 || strcasecmp(entry->d_name + length - 7, ".xdelta") != 0) continue;
        if ((size_t)snprintf(path, sizeof(path), "%s%s", folder, entry->d_name) >= sizeof(path)) continue;
        if (stat(path, &info) != 0 || !S_ISREG(info.st_mode) || strlen(path) >= outBytes) continue;
        if (index-- > 0) continue;
        strcpy(out, path);
        *bytes = (uint64_t)info.st_size;
        found = 1;
        break;
    }
    closedir(dir);
    return found;
}

int NativeDiscCook_FindImage(const char *folder, uint64_t imageBytes, char *out, size_t outBytes, uint64_t *bytes)
{
    DIR *dir;
    struct dirent *entry;
    struct stat info;
    char path[512];
    int found = 0;
    dir = opendir(folder);
    if (dir == NULL) return 0;
    while ((entry = readdir(dir)) != NULL)
    {
        size_t length = strlen(entry->d_name);
        if (length < 5 || strcasecmp(entry->d_name + length - 4, ".bin") != 0) continue;
        if ((size_t)snprintf(path, sizeof(path), "%s%s", folder, entry->d_name) >= sizeof(path)) continue;
        if (stat(path, &info) != 0 || !S_ISREG(info.st_mode)) continue;
        /* The USA image's size wins; otherwise the first .bin, so the player hears why it can't be used. */
        if (found && (uint64_t)info.st_size != imageBytes) continue;
        if (strlen(path) >= outBytes) continue;
        strcpy(out, path);
        *bytes = (uint64_t)info.st_size;
        found = 1;
        if (*bytes == imageBytes) break;
    }
    closedir(dir);
    return found;
}
