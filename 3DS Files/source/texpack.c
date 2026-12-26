// Texture packs and texture caches, see texpack.h. In order: the pack parser, the pixel
// decoders, the GPU upload, the two cross-screen stores and the per-screen cache.
#include "heapcfg.h"
#include "texpack.h"
#include "linarena.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Chunk ids.
#define CONTAINER_TAG   0xB3300000u
#define INFO_TAG        0xB3310000u
#define PIXEL_TAG       0xB3320000u
#define NAME_TAG        0x33310001u
#define INFO_RECORD_TAG 0x33310004u
#define FORMAT_RECORD_TAG 0x33310005u
#define PIXEL_LEAF_TAG  0x33320002u

// The filler at the start of a pixel leaf aligns the pixels to this. Same value as in
// tools/extract_global_textures.py.
#define PIXEL_LEAF_ALIGN 16u

#define INFO_RECORD_SIZE 0x7C
#define FORMAT_RECORD_SIZE 0x20

// Most textures indexed per pack; any more are ignored.
#define TEXPACK_MAX_ENTRIES 512

TexPackFail g_texpackFail;

static void fail(int stage, u32 size, int count) {
	g_texpackFail.stage = stage;
	g_texpackFail.size = size;
	g_texpackFail.count = count;
}

static u32 ru32(const u8* b, size_t off) {
	u32 v;
	memcpy(&v, b + off, 4);
	return v;
}

static u16 ru16(const u8* b, size_t off) {
	u16 v;
	memcpy(&v, b + off, 2);
	return v;
}

// For sorting a container's textures by where their pixels are.
typedef struct {
	u32 poffInLeaf; // offset within the pixel leaf
	int entryIdx;   // index into the s_tmp* arrays
} ActiveTexSort;

static int cmp_active(const void* a, const void* b) {
	const ActiveTexSort* ea = (const ActiveTexSort*)a;
	const ActiveTexSort* eb = (const ActiveTexSort*)b;
	if (ea->poffInLeaf < eb->poffInLeaf) return -1;
	if (ea->poffInLeaf > eb->poffInLeaf) return 1;
	return 0;
}

// Scratch for build_entries(). Static because as locals they made a stack frame of over
// 8KB, on top of callers that already run deep. That is safe while build_entries() isn't
// nested and packs are only loaded on the main thread.
static ActiveTexSort s_active[TEXPACK_MAX_ENTRIES];
static u32           s_tmpHash[TEXPACK_MAX_ENTRIES];
static u16           s_tmpW[TEXPACK_MAX_ENTRIES], s_tmpH[TEXPACK_MAX_ENTRIES];
static TexPixFormat  s_tmpFmt[TEXPACK_MAX_ENTRIES];
static u32           s_tmpPalOff[TEXPACK_MAX_ENTRIES], s_tmpPalSize[TEXPACK_MAX_ENTRIES];

// The info chunk's two record tables, as offsets into whatever bytes were
// searched for them.
typedef struct {
	size_t infoOff, fmtOff;
	u32 nRecords;
	bool haveInfo, haveFmt;
} InfoTables;

// Finds the two tables among the info chunk's sub-chunks, in b[start..end).
static void find_info_tables(const u8* b, size_t start, size_t end, InfoTables* t) {
	size_t ip = start;
	while (ip + 8 <= end) {
		u32 itag = ru32(b, ip);
		u32 isize = ru32(b, ip + 4);
		size_t ipayload = ip + 8;
		if (ipayload + isize > end)
			break;
		if (itag == INFO_RECORD_TAG) {
			t->infoOff = ipayload;
			t->nRecords = isize / INFO_RECORD_SIZE;
			t->haveInfo = true;
		} else if (itag == FORMAT_RECORD_TAG) {
			t->fmtOff = ipayload;
			t->haveFmt = true;
		}
		ip = ipayload + isize;
	}
}

// Length of the 0x11 filler in front of a leaf's pixels. The packer puts it there to
// align them, and the records' pixel offsets count from after it. Getting it wrong shifts
// the DXT block grid, and the textures come out wrapped or as noise.
//
// A first pixel byte can be 0x11 too (Global\InGameTextures.tpk in InGameCommon.bun), so
// the run is cut back to the last aligned position in it.
//
// `lead` is the first `n` bytes of the leaf, which sits at offset `at` of the buffer or
// file.
static size_t leaf_filler(const u8* lead, size_t n, size_t at) {
	size_t pad = 0;
	while (pad < n && lead[pad] == 0x11)
		pad++;
	size_t back = (at + pad) % PIXEL_LEAF_ALIGN;
	if (back <= pad)
		pad -= back;
	return pad;
}

// Where one container's records and pixels are. For a pack in memory `data` is the whole
// buffer and all offsets index it. For one on the card `data` is NULL, `rec` is a copy of
// the info chunk, which the table offsets index, and leafOff is a file offset.
typedef struct {
	const u8* rec;
	InfoTables t;
	size_t leafOff; // first pixel byte, after the filler
	u32 leafSize;
	size_t limit;   // bytes in the buffer or the file
	const u8* data;
	FILE* fp;
} ContainerView;

// Appends one container's textures to entries[] at *outCount. The format stores no pixel
// lengths, so they are worked out from the offsets and sizes.
static void build_entries(const ContainerView* v, TexPackEntry* entries, int* outCount) {
	const u8* rec = v->rec;
	const InfoTables* t = &v->t;

	// First pass: collect every record that has pixels.
	int nActive = 0;

	u32 palCursor = 0;

	for (u32 i = 0; i < t->nRecords && nActive < TEXPACK_MAX_ENTRIES; i++) {
		size_t roff = t->infoOff + (size_t)i * INFO_RECORD_SIZE;

		// Palettes are found by record order (see TEXFMT_P8), so the cursor has to pass
		// every palettized record, including those skipped below.
		u32 paletteSize = ru32(rec, roff + 0x3C);
		u32 palOff = 0;
		if (t->haveFmt && paletteSize &&
		    ru32(rec, t->fmtOff + (size_t)i * FORMAT_RECORD_SIZE + 0x14) == 0x29) {
			palOff = palCursor;
			palCursor += paletteSize;
		}

		bool hasPrimary = ru32(rec, roff + 0x38) != 0;
		if (!hasPrimary)
			continue;
		u32 poffInLeaf = ru32(rec, roff + 0x30);
		u32 hash = ru32(rec, roff + 0x24);
		u16 width = ru16(rec, roff + 0x44);
		u16 height = ru16(rec, roff + 0x46);
		if (width == 0 || height == 0)
			continue;

		TexPixFormat fmt = TEXFMT_DXT1; // also when there is no format table
		if (t->haveFmt) {
			size_t foff = t->fmtOff + (size_t)i * FORMAT_RECORD_SIZE;
			u32 code = ru32(rec, foff + 0x14);
			if (memcmp(rec + foff + 0x14, "DXT1", 4) == 0)
				fmt = TEXFMT_DXT1;
			else if (memcmp(rec + foff + 0x14, "DXT3", 4) == 0)
				fmt = TEXFMT_DXT3;
			else if (code == 0x15)
				fmt = TEXFMT_RAW_BGRA8888;
			else if (code == 0x29 && paletteSize)
				fmt = TEXFMT_P8;
			else
				// Unknown format: leave the texture out rather than guess.
				continue;
		}

		s_active[nActive].poffInLeaf = poffInLeaf;
		s_active[nActive].entryIdx = nActive;
		s_tmpHash[nActive] = hash;
		s_tmpW[nActive] = width;
		s_tmpH[nActive] = height;
		s_tmpFmt[nActive] = fmt;
		s_tmpPalOff[nActive] = palOff;
		s_tmpPalSize[nActive] = paletteSize;
		nActive++;
	}

	qsort(s_active, nActive, sizeof(ActiveTexSort), cmp_active);

	// The palettes must end before the first texture's pixels. One that doesn't is
	// dropped below, which drops its texture instead of drawing it in wrong colours.
	u32 firstPixel = nActive ? s_active[0].poffInLeaf : 0;

	// Second pass: work out each texture's length and fill in its entry.
	for (int i = 0; i < nActive && *outCount < TEXPACK_MAX_ENTRIES; i++) {
		int idx = s_active[i].entryIdx;
		u32 poff = s_active[i].poffInLeaf;
		u32 length = (i + 1 < nActive) ? (s_active[i + 1].poffInLeaf - poff) : (v->leafSize - poff);

		u32 expected;
		if (s_tmpFmt[idx] == TEXFMT_RAW_BGRA8888) {
			expected = (u32)s_tmpW[idx] * s_tmpH[idx] * 4u;
		} else if (s_tmpFmt[idx] == TEXFMT_P8) {
			expected = (u32)s_tmpW[idx] * s_tmpH[idx]; // 1 byte/px index
		} else {
			u32 blocksW = (s_tmpW[idx] + 3) / 4;
			u32 blocksH = (s_tmpH[idx] + 3) / 4;
			expected = blocksW * blocksH * (s_tmpFmt[idx] == TEXFMT_DXT3 ? 16u : 8u);
		}
		if (expected > 0 && length > expected)
			length = expected; // the gap can hold more than the texture, mip levels for one

		if (v->leafOff + poff + length > v->limit)
			continue;

		const bool hasPal = s_tmpFmt[idx] == TEXFMT_P8 && s_tmpPalSize[idx] &&
			s_tmpPalOff[idx] + s_tmpPalSize[idx] <= firstPixel &&
			v->leafOff + s_tmpPalOff[idx] + s_tmpPalSize[idx] <= v->limit;
		TexPackEntry* e = &entries[*outCount];
		memset(e, 0, sizeof(*e));
		e->hash = s_tmpHash[idx];
		e->width = s_tmpW[idx];
		e->height = s_tmpH[idx];
		e->format = s_tmpFmt[idx];
		e->pixelLen = length;
		if (v->data) {
			e->pixelData = v->data + v->leafOff + poff;
			e->palette = hasPal ? v->data + v->leafOff + s_tmpPalOff[idx] : NULL;
		} else {
			e->src = v->fp;
			e->srcOff = (u32)(v->leafOff + poff);
			e->srcPalOff = hasPal ? (u32)(v->leafOff + s_tmpPalOff[idx]) : 0;
		}
		(*outCount)++;
	}
}

// Parses one container in memory.
static void parse_container(const u8* data, size_t fileSize, size_t containerOff, u32 containerSize,
                             TexPackEntry* entries, int* outCount) {
	size_t end = containerOff + 8 + containerSize;
	if (end > fileSize)
		end = fileSize;

	ContainerView v;
	memset(&v, 0, sizeof(v));
	v.rec = data;
	v.data = data;
	v.limit = fileSize;
	bool haveLeaf = false;

	size_t p = containerOff + 8;
	while (p + 8 <= end) {
		u32 tag = ru32(data, p);
		u32 size = ru32(data, p + 4);
		size_t payloadStart = p + 8;
		if (payloadStart + size > end)
			break;

		if (tag == INFO_TAG) {
			find_info_tables(data, payloadStart, payloadStart + size, &v.t);
		} else if (tag == PIXEL_TAG) {
			size_t ip = payloadStart, iend = payloadStart + size;
			while (ip + 8 <= iend) {
				u32 itag = ru32(data, ip);
				u32 isize = ru32(data, ip + 4);
				size_t ipayload = ip + 8;
				if (ipayload + isize > iend)
					break;
				if (itag == PIXEL_LEAF_TAG) {
					size_t pad = leaf_filler(data + ipayload, isize, ipayload);
					v.leafOff = ipayload + pad;
					v.leafSize = isize - (u32)pad;
					haveLeaf = true;
				}
				ip = ipayload + isize;
			}
		}
		p = payloadStart + size;
	}

	if (v.t.haveInfo && haveLeaf)
		build_entries(&v, entries, outCount);
}

// Reads exactly `n` bytes at file offset `off`.
static bool read_at(FILE* fp, size_t off, void* dst, size_t n) {
	return fseek(fp, (long)off, SEEK_SET) == 0 && fread(dst, 1, n, fp) == n;
}

// Sanity limit. The game's info chunks are a few tens of KB.
#define INFO_CHUNK_MAX (1u << 20)
// How much of a leaf's start to read to find its filler, which is 120 bytes in the
// shipped files.
#define LEAF_LEAD 512u

// parse_container() for a file: reads the chunk headers with seeks and keeps only the
// info chunk in memory.
static void parse_container_file(FILE* fp, size_t fileSize, size_t containerOff, u32 containerSize,
                                  TexPackEntry* entries, int* outCount) {
	size_t end = containerOff + 8 + containerSize;
	if (end > fileSize)
		end = fileSize;

	ContainerView v;
	memset(&v, 0, sizeof(v));
	v.limit = fileSize;
	v.fp = fp;
	u8* info = NULL;
	bool haveLeaf = false;
	u8 h[8];

	size_t p = containerOff + 8;
	while (p + 8 <= end && read_at(fp, p, h, 8)) {
		u32 tag = ru32(h, 0);
		u32 size = ru32(h, 4);
		size_t payloadStart = p + 8;
		if (payloadStart + size > end)
			break;

		if (tag == INFO_TAG && size <= INFO_CHUNK_MAX) {
			free(info);
			memset(&v.t, 0, sizeof(v.t));
			info = (u8*)malloc(size);
			if (info && read_at(fp, payloadStart, info, size)) {
				v.rec = info;
				find_info_tables(info, 0, size, &v.t);
			}
		} else if (tag == PIXEL_TAG) {
			size_t ip = payloadStart, iend = payloadStart + size;
			while (ip + 8 <= iend && read_at(fp, ip, h, 8)) {
				u32 itag = ru32(h, 0);
				u32 isize = ru32(h, 4);
				size_t ipayload = ip + 8;
				if (ipayload + isize > iend)
					break;
				if (itag == PIXEL_LEAF_TAG) {
					u8 lead[LEAF_LEAD];
					size_t n = isize < LEAF_LEAD ? isize : LEAF_LEAD;
					if (read_at(fp, ipayload, lead, n)) {
						size_t pad = leaf_filler(lead, n, ipayload);
						v.leafOff = ipayload + pad;
						v.leafSize = isize - (u32)pad;
						haveLeaf = true;
					}
				}
				ip = ipayload + isize;
			}
		}
		p = payloadStart + size;
	}

	if (v.rec && v.t.haveInfo && haveLeaf)
		build_entries(&v, entries, outCount);
	free(info);
}

// Follows the file's chunk headers from `start` to `end` and parses every texture
// container on the way, going up to three levels into nested chunks.
static void walk_file(FILE* fp, size_t start, size_t end, int depth,
                      TexPackEntry* entries, int* count) {
	u8 h[8];
	size_t p = start;
	while (p + 8 <= end && *count < TEXPACK_MAX_ENTRIES && read_at(fp, p, h, 8)) {
		u32 id = ru32(h, 0);
		u32 size = ru32(h, 4);
		if (p + 8 + (size_t)size > end)
			break;
		if (id == CONTAINER_TAG)
			parse_container_file(fp, end, p, size, entries, count);
		else if ((id & 0x80000000u) && depth < 3)
			walk_file(fp, p + 8, p + 8 + size, depth + 1, entries, count);
		p += 8 + (size_t)size;
	}
}

// Searches a whole buffer for container tags, which can be at any offset, and parses what
// it finds. Returns the number of textures.
static int scan_containers(const u8* buf, size_t size, TexPackEntry* entries) {
	int count = 0;
	static const u8 tagBytes[4] = {0x00, 0x00, 0x30, 0xB3}; // 0xB3300000, little-endian
	for (size_t pos = 0; pos + 8 <= size && count < TEXPACK_MAX_ENTRIES;) {
		const u8* found = (const u8*)memchr(buf + pos, tagBytes[0], size - pos - 7);
		if (!found)
			break;
		size_t cand = (size_t)(found - buf);
		if (cand + 8 <= size && memcmp(buf + cand, tagBytes, 4) == 0) {
			u32 csize = ru32(buf, cand + 4);
			if (cand + 8 + csize <= size)
				parse_container(buf, size, cand, csize, entries, &count);
			pos = cand + 4;
		} else {
			pos = cand + 1;
		}
	}
	return count;
}

bool texpack_load(const char* path, TexPack* out) {
	memset(out, 0, sizeof(*out));
	fail(TEXPACK_FAIL_NONE, 0, 0);

	FILE* f = fopen(path, "rb");
	if (!f) {
		fail(TEXPACK_FAIL_OPEN, 0, 0);
		return false;
	}
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (size <= 0) {
		fclose(f);
		fail(TEXPACK_FAIL_SIZE, 0, 0);
		return false;
	}

	TexPackEntry* entries = (TexPackEntry*)calloc(TEXPACK_MAX_ENTRIES, sizeof(TexPackEntry));
	if (!entries) {
		fclose(f);
		fail(TEXPACK_FAIL_CALLOC_ENTRIES,
		     (u32)(TEXPACK_MAX_ENTRIES * sizeof(TexPackEntry)), 0);
		return false;
	}

	int count = 0;
	walk_file(f, 0, (size_t)size, 0, entries, &count);
	if (count > 0) {
		out->fileSize = (size_t)size;
		out->entries = entries;
		out->count = count;
		out->fp = f;
		return true;
	}

	// No container on the chunk tree: read the whole file and search it.
	memset(entries, 0, TEXPACK_MAX_ENTRIES * sizeof(TexPackEntry));
	u8* buf = (u8*)malloc((size_t)size);
	if (!buf) {
		free(entries);
		fclose(f);
		fail(TEXPACK_FAIL_MALLOC_FILE, (u32)size, 0);
		return false;
	}
	if (!read_at(f, 0, buf, (size_t)size)) {
		free(buf);
		free(entries);
		fclose(f);
		fail(TEXPACK_FAIL_READ, (u32)size, 0);
		return false;
	}
	fclose(f);

	count = scan_containers(buf, (size_t)size, entries);
	if (count <= 0) {
		// The caller won't call texpack_free() after a false, so nothing may be left
		// allocated.
		free(buf);
		free(entries);
		fail(TEXPACK_FAIL_NO_CONTAINERS, (u32)size, count);
		return false;
	}

	out->fileBuf = buf;
	out->fileSize = (size_t)size;
	out->entries = entries;
	out->count = count;
	return true;
}

bool texpack_load_mem(const u8* buf, size_t len, TexPack* out) {
	memset(out, 0, sizeof(*out));
	fail(TEXPACK_FAIL_NONE, 0, 0);
	if (!buf || len < 8) {
		fail(TEXPACK_FAIL_SIZE, (u32)len, 0);
		return false;
	}

	TexPackEntry* entries = (TexPackEntry*)calloc(TEXPACK_MAX_ENTRIES, sizeof(TexPackEntry));
	if (!entries) {
		fail(TEXPACK_FAIL_CALLOC_ENTRIES,
		     (u32)(TEXPACK_MAX_ENTRIES * sizeof(TexPackEntry)), 0);
		return false;
	}

	int count = scan_containers(buf, len, entries);
	if (count <= 0) {
		// The caller owns nothing after a false. `buf` stays theirs.
		free(entries);
		fail(TEXPACK_FAIL_NO_CONTAINERS, (u32)len, count);
		return false;
	}

	// NULL so that texpack_free() leaves the caller's buffer alone.
	out->fileBuf = NULL;
	out->fileSize = len;
	out->entries = entries;
	out->count = count;
	return true;
}

void texpack_free(TexPack* t) {
	free(t->fileBuf);
	free(t->entries);
	if (t->fp)
		fclose(t->fp);
	memset(t, 0, sizeof(*t));
}

// Packs kept by texpack_load_shared(). Enough for all the packs a screen is built from
// (GLOBALB, InGameCommon, InGameFreeRoam) plus one. When full the last slot is reused,
// which is safe because a screen only borrows its packs while it loads.
#define TEXPACK_SHARED_MAX 4
static struct {
	char*   path;
	TexPack pack;
} s_shared[TEXPACK_SHARED_MAX];
static int s_sharedCount;

bool texpack_load_shared(const char* path, TexPack* out) {
	for (int i = 0; i < s_sharedCount; i++)
		if (strcmp(s_shared[i].path, path) == 0) {
			*out = s_shared[i].pack;
			return true;
		}
	if (!texpack_load(path, out))
		return false;
	if (out->fileBuf)
		return true;   // read whole, not kept: texpack_release() frees it
	char* key = strdup(path);
	if (!key)
		return true;
	if (s_sharedCount == TEXPACK_SHARED_MAX) {
		s_sharedCount--;
		free(s_shared[s_sharedCount].path);
		texpack_free(&s_shared[s_sharedCount].pack);
	}
	s_shared[s_sharedCount].path = key;
	s_shared[s_sharedCount].pack = *out;
	s_sharedCount++;
	return true;
}

void texpack_release(TexPack* t) {
	// A kept pack stays loaded; only the caller's copy is cleared.
	for (int i = 0; i < s_sharedCount; i++)
		if (s_shared[i].pack.entries == t->entries) {
			memset(t, 0, sizeof(*t));
			return;
		}
	texpack_free(t);
}

const TexPackEntry* texpack_find(const TexPack* t, u32 hash) {
	for (int i = 0; i < t->count; i++) {
		if (t->entries[i].hash == hash)
			return &t->entries[i];
	}
	return NULL;
}

// ---- DXT1/DXT3 to RGBA8888 (C version of tools/dxt_transcode.py) ----

// RGB565 to 8 bits per channel.
static void unpack565(u16 c, u8* r, u8* g, u8* b) {
	u8 r5 = (c >> 11) & 0x1F, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
	*r = (u8)((r5 << 3) | (r5 >> 2));
	*g = (u8)((g6 << 2) | (g6 >> 4));
	*b = (u8)((b5 << 3) | (b5 >> 2));
}

// 8 bytes to 4x4 RGBA texels: two end colours, then 2 bits per texel.
static void decode_dxt1_block(const u8* data, u8 out[16][4]) {
	u16 c0, c1;
	memcpy(&c0, data, 2);
	memcpy(&c1, data + 2, 2);
	u32 bits;
	memcpy(&bits, data + 4, 4);

	u8 r0, g0, b0, r1, g1, b1;
	unpack565(c0, &r0, &g0, &b0);
	unpack565(c1, &r1, &g1, &b1);

	u8 colors[4][4] = {
		{r0, g0, b0, 255},
		{r1, g1, b1, 255},
		{0, 0, 0, 255},
		{0, 0, 0, 0},
	};
	// The order of the end colours picks the mode: four colours, or three plus
	// transparent.
	if (c0 > c1) {
		colors[2][0] = (u8)((2 * r0 + r1) / 3);
		colors[2][1] = (u8)((2 * g0 + g1) / 3);
		colors[2][2] = (u8)((2 * b0 + b1) / 3);
		colors[3][0] = (u8)((r0 + 2 * r1) / 3);
		colors[3][1] = (u8)((g0 + 2 * g1) / 3);
		colors[3][2] = (u8)((b0 + 2 * b1) / 3);
		colors[3][3] = 255;
	} else {
		colors[2][0] = (u8)((r0 + r1) / 2);
		colors[2][1] = (u8)((g0 + g1) / 2);
		colors[2][2] = (u8)((b0 + b1) / 2);
	}

	for (int i = 0; i < 16; i++) {
		int idx = (bits >> (2 * i)) & 3;
		memcpy(out[i], colors[idx], 4);
	}
}

// 16 bytes: 8 of explicit 4-bit alpha, then a DXT1 colour block. If textures come out
// wrapped sideways, suspect the base offset (leaf_filler()), not this layout: being half
// a block off makes the two halves look swapped.
static void decode_dxt3_block(const u8* data, u8 out[16][4]) {
	u64 alphaBits;
	memcpy(&alphaBits, data, 8);
	decode_dxt1_block(data + 8, out);
	for (int i = 0; i < 16; i++) {
		u8 a4 = (u8)((alphaBits >> (4 * i)) & 0xF);
		out[i][3] = (u8)((a4 << 4) | a4);
	}
}

// Raw BGRA8888 to a malloc'd RGBA buffer, NULL if the data is too short.
static u8* decode_raw_bgra8888(const u8* data, u32 dataLen, u16 width, u16 height) {
	size_t need = (size_t)width * height * 4;
	if (dataLen < need)
		return NULL;

	u8* out = (u8*)malloc(need);
	if (!out)
		return NULL;

	for (size_t i = 0; i < need; i += 4) {
		out[i + 0] = data[i + 2]; // R
		out[i + 1] = data[i + 1]; // G
		out[i + 2] = data[i + 0]; // B
		out[i + 3] = data[i + 3]; // A
	}
	return out;
}

// DXT1 or DXT3 to a malloc'd RGBA8888 buffer, which the caller frees. NULL if the data is
// too short.
static u8* decode_dxt(const u8* data, u32 dataLen, u16 width, u16 height, bool isDxt3) {
	u32 blocksW = (width + 3) / 4, blocksH = (height + 3) / 4;
	u32 blockSize = isDxt3 ? 16u : 8u;
	if ((u64)blocksW * blocksH * blockSize > dataLen)
		return NULL;

	u8* out = (u8*)malloc((size_t)width * height * 4);
	if (!out)
		return NULL;

	u32 off = 0;
	for (u32 by = 0; by < blocksH; by++) {
		for (u32 bx = 0; bx < blocksW; bx++) {
			u8 pixels[16][4];
			if (isDxt3)
				decode_dxt3_block(data + off, pixels);
			else
				decode_dxt1_block(data + off, pixels);
			off += blockSize;

			for (int py = 0; py < 4; py++) {
				u32 y = by * 4 + py;
				if (y >= height)
					continue;
				for (int px = 0; px < 4; px++) {
					u32 x = bx * 4 + px;
					if (x >= width)
						continue;
					memcpy(out + ((size_t)y * width + x) * 4, pixels[py * 4 + px], 4);
				}
			}
		}
	}
	return out;
}

// ---- GPU upload: the PICA200 wants 8x8 tiles in Morton order and [A,B,G,R] bytes, the
// same as vp6_display.c's video textures ----

// Next power of two, at least the PICA's minimum of 8.
static int next_pow2(int v) {
	int p = 1;
	while (p < v) p <<= 1;
	return p < 8 ? 8 : p;
}

// Upload counters, see texpack.h.
static u32 s_arenaUploads, s_uploadFails;
static u32 s_rgb8Uploads, s_rgb8SavedKB;

u32 texpack_arena_uploads(void) { return s_arenaUploads; }
u32 texpack_upload_fails(void) { return s_uploadFails; }
void texpack_rgb8_stats(u32* uploads, u32* savedKB) {
	if (uploads) *uploads = s_rgb8Uploads;
	if (savedKB) *savedKB = s_rgb8SavedKB;
}

// Allocates a texture from the ordinary linear heap or, if that is full and a world is
// open, from the low end of the world's arena (linarena.h). A race can use up nearly all
// of the ordinary heap, and the screens after it would then have no art. The arena block
// is untagged because it must never be moved.
static bool tex_init_anywhere(C3D_Tex* tex, int w, int h, GPU_TEXCOLOR fmt) {
	if (C3D_TexInit(tex, (u16)w, (u16)h, fmt))
		return true;
	if (!arena_active()) {
		s_uploadFails++;
		return false;
	}
	const ArenaSide side = arena_route(ARENA_LOW);
	const u32 tag = arena_tag(0);
	const bool ok = C3D_TexInit(tex, (u16)w, (u16)h, fmt);
	arena_tag(tag);
	arena_route(side);
	if (ok)
		s_arenaUploads++;
	else
		s_uploadFails++;
	return ok;
}

// Writes `rgba` to `tiled` in the PICA's 8x8-tile order. `bpp` is 3 for RGB8, 4 for
// RGBA8. The caller zeroes `tiled`, which leaves any padding transparent.
static void swizzle_rgba(const u8* rgba, u16 srcW, u16 srcH, int texW, int bpp, u8* tiled) {
	const bool rgb8 = bpp == 3;
	int blocksX = texW >> 3;
	for (int y = 0; y < srcH; y++) {
		int tyBlock = y >> 3, ly = y & 7;
		for (int x = 0; x < srcW; x++) {
			// Morton index within the tile: the bits of x and y interleaved.
			int txBlock = x >> 3, lx = x & 7;
			int local = (lx & 1) | ((ly & 1) << 1) | (((lx >> 1) & 1) << 2) |
			            (((ly >> 1) & 1) << 3) | (((lx >> 2) & 1) << 4) | (((ly >> 2) & 1) << 5);
			const u8* src = rgba + ((size_t)y * srcW + x) * 4;
			u8* dst = tiled + ((size_t)(tyBlock * blocksX + txBlock) * 64 + local) * bpp;
			if (rgb8) {
				// The PICA's RGB8 texel is [B,G,R]: RGBA8's [A,B,G,R] without the A.
				dst[0] = src[2]; // B
				dst[1] = src[1]; // G
				dst[2] = src[0]; // R
				continue;
			}
			dst[0] = src[3]; // A
			dst[1] = src[2]; // B
			dst[2] = src[1]; // G
			dst[3] = src[0]; // R
		}
	}
}

// Can this go up as RGB8: fully opaque, and filling its texture exactly?
static bool rgba_is_rgb8(const u8* rgba, u16 srcW, u16 srcH, int texW, int texH) {
	bool rgb8 = texW == srcW && texH == srcH;
	for (size_t i = 0, n = (size_t)srcW * srcH; rgb8 && i < n; i++)
		rgb8 = rgba[i * 4 + 3] == 255;
	return rgb8;
}

// The subtexture covering the used corner of a padded texture.
static void subtex_for(Tex3DS_SubTexture* subtex, u16 srcW, u16 srcH, int texW, int texH) {
	subtex->width = srcW;
	subtex->height = srcH;
	subtex->left = 0.0f;
	subtex->top = 1.0f;
	subtex->right = (float)srcW / (float)texW;
	subtex->bottom = 1.0f - (float)srcH / (float)texH;
}

// Creates a GPU texture from RGBA pixels, padding it to powers of two.
static bool upload_rgba_tiled(const u8* rgba, u16 srcW, u16 srcH, C3D_Tex* tex, Tex3DS_SubTexture* subtex) {
	int texW = next_pow2(srcW);
	int texH = next_pow2(srcH);

	// Opaque art goes up as RGB8, a quarter smaller and the same picture, since the GPU
	// samples its alpha as 1. Not for padded textures: their padding must be transparent,
	// because the filter reads it at the art's edge.
	const bool rgb8 = rgba_is_rgb8(rgba, srcW, srcH, texW, texH);
	const int bpp = rgb8 ? 3 : 4;
	size_t bufBytes = (size_t)texW * texH * bpp;

	// Swizzle straight into the texture's own memory; there may be no room for a staging
	// copy as well.
	if (!tex_init_anywhere(tex, texW, texH, rgb8 ? GPU_RGB8 : GPU_RGBA8))
		return false;
	if (rgb8) {
		s_rgb8Uploads++;
		s_rgb8SavedKB += (u32)((size_t)texW * texH) >> 10;
	}
	u8* tiled = (u8*)tex->data;
	memset(tiled, 0, bufBytes);

	swizzle_rgba(rgba, srcW, srcH, texW, bpp, tiled);

	// No mipmaps, unlike model3d.c and world.c. Halving a padded texture would blend the
	// padding into the art's edge, and these are menu quads drawn at about 1:1 anyway.
	C3D_TexSetFilter(tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

	C3D_TexFlush(tex);

	subtex_for(subtex, srcW, srcH, texW, texH);
	return true;
}

void texcache_init(TexCache* c) {
	memset(c, 0, sizeof(*c));
}

// ---- The cross-screen pool ----
// Textures of closed screens are parked here so the next screen can take them back
// instead of decoding the same menu art again. When it is full, the texture parked longest
// ago goes first. It has to be off and empty while a world is open, because world.c sizes
// its section pager from the free linear heap in world_open(); main.c sees to that.
#define TEX_POOL_MAX   192
#define TEX_POOL_BYTES (8u << 20)
// Linear heap a texture must leave free to be parked rather than deleted.
#define TEX_POOL_MARGIN (24u << 20)

// A parked texture. w, h, fmt and len are the pack entry's (TexCacheSlot::key).
typedef struct {
	TexCacheSlot s;
	u16 w, h;
	u32 fmt, len;
	u32 stamp;   // s_poolClock when parked
} TexPoolSlot;

static TexPoolSlot s_pool[TEX_POOL_MAX];
static int s_poolCount;
static u32 s_poolBytes, s_poolClock;
static bool s_poolOn = true;
static u32 s_poolHits, s_poolMisses;

// Deletes one parked texture. The last slot moves into its place.
static void poolDrop(int i) {
	C3D_TexDelete(&s_pool[i].s.tex);
	s_poolBytes -= s_pool[i].s.tex.size;
	s_pool[i] = s_pool[--s_poolCount];
}

void texcache_pool_flush(void) {
	while (s_poolCount > 0)
		poolDrop(s_poolCount - 1);
	s_poolBytes = 0;
}

void texcache_pool_enable(bool on) {
	s_poolOn = on;
	if (!on)
		texcache_pool_flush();
}

void texcache_pool_stats(u32* hits, u32* misses, int* parked, u32* bytes) {
	if (hits) *hits = s_poolHits;
	if (misses) *misses = s_poolMisses;
	if (parked) *parked = s_poolCount;
	if (bytes) *bytes = s_poolBytes;
}

// Parks one slot of a cache being freed; false = the caller deletes it.
static bool poolPark(const TexCacheSlot* sl) {
	if (!s_poolOn || !sl->key.len)
		return false;
	const u32 sz = sl->tex.size;
	if (sz > TEX_POOL_BYTES)
		return false;
	for (int i = 0; i < s_poolCount; i++)
		if (s_pool[i].s.hash == sl->hash && s_pool[i].len == sl->key.len &&
				s_pool[i].w == sl->key.w && s_pool[i].h == sl->key.h &&
				s_pool[i].fmt == sl->key.fmt)
			return false; // already parked: this copy goes
	while (s_poolCount > 0 && (s_poolCount >= TEX_POOL_MAX || s_poolBytes + sz > TEX_POOL_BYTES)) {
		int old = 0;
		for (int i = 1; i < s_poolCount; i++)
			if (s_pool[i].stamp < s_pool[old].stamp)
				old = i;
		poolDrop(old);
	}
	if (linearSpaceFree() < TEX_POOL_MARGIN)
		return false;
	TexPoolSlot* p = &s_pool[s_poolCount++];
	p->s = *sl;
	p->w = sl->key.w;
	p->h = sl->key.h;
	p->fmt = sl->key.fmt;
	p->len = sl->key.len;
	p->stamp = ++s_poolClock;
	s_poolBytes += sz;
	return true;
}

static u8* decode_entry_rgba(const TexPackEntry* e);

// ---- The RAM store ----
// The same idea for the in-world screens. The world has no linear memory to spare, so
// this keeps the swizzled bytes in the ordinary heap. Getting a texture back is one copy
// into a new linear block, with no card read and no decoding.
#define TEX_RAM_MAX    160
#define TEX_RAM_BYTES  (2u << 20)
#define TEX_RAM_FLOOR  (6u << 20)   // ordinary heap that must stay free

// One stored texture.
typedef struct {
	u32 hash, fmt, len;   // the pack entry's; with w and h, the key
	u16 w, h, texW, texH; // the art's size and the padded texture's
	GPU_TEXCOLOR tex;     // GPU_RGB8 or GPU_RGBA8
	u32 bytes, stamp;     // size of px, s_ramClock when last used
	u8* px;               // swizzled pixels, malloc'd
} TexRamSlot;

static TexRamSlot s_ram[TEX_RAM_MAX];
static int  s_ramN;
static u32  s_ramBytes, s_ramClock, s_ramHits, s_ramMisses;
static bool s_ramOn;

// Frees one stored texture. The last slot moves into its place.
static void ramDrop(int i) {
	free(s_ram[i].px);
	s_ramBytes -= s_ram[i].bytes;
	s_ram[i] = s_ram[--s_ramN];
}

void texcache_ram_enable(bool on) {
	s_ramOn = on;
}

void texcache_ram_drop(void) {
	while (s_ramN > 0)
		ramDrop(s_ramN - 1);
}

void texcache_ram_stats(int* count, u32* bytes, u32* hits, u32* misses) {
	if (count) *count = s_ramN;
	if (bytes) *bytes = s_ramBytes;
	if (hits) *hits = s_ramHits;
	if (misses) *misses = s_ramMisses;
}

static TexRamSlot* ramFind(const TexPackEntry* e) {
	for (int i = 0; i < s_ramN; i++) {
		TexRamSlot* r = &s_ram[i];
		if (r->hash == e->hash && r->w == e->width && r->h == e->height &&
				r->fmt == (u32)e->format && r->len == e->pixelLen)
			return r;
	}
	return NULL;
}

// A new slot with `bytes` of pixel room, dropping the least recently used ones to fit.
// NULL if it is too big or the heap is too full. The caller sets texW, texH, tex and px's
// contents.
static TexRamSlot* ramNew(const TexPackEntry* e, u32 bytes) {
	if (bytes > TEX_RAM_BYTES / 2)
		return NULL;
	while (s_ramN > 0 && (s_ramN >= TEX_RAM_MAX || s_ramBytes + bytes > TEX_RAM_BYTES)) {
		int old = 0;
		for (int i = 1; i < s_ramN; i++)
			if (s_ram[i].stamp < s_ram[old].stamp)
				old = i;
		ramDrop(old);
	}
	if (heap_malloc_free() < TEX_RAM_FLOOR + bytes)
		return NULL;
	u8* px = (u8*)malloc(bytes);
	if (!px)
		return NULL;
	TexRamSlot* r = &s_ram[s_ramN++];
	r->hash = e->hash;
	r->fmt = (u32)e->format;
	r->len = e->pixelLen;
	r->w = e->width;
	r->h = e->height;
	r->bytes = bytes;
	r->px = px;
	r->stamp = ++s_ramClock;
	s_ramBytes += bytes;
	return r;
}

// Stores a copy of a texture that was just uploaded, if the store is on.
static void ramKeep(const TexPackEntry* e, const C3D_Tex* tex) {
	if (!s_ramOn || ramFind(e))
		return;
	TexRamSlot* r = ramNew(e, tex->size);
	if (!r)
		return;
	r->texW = tex->width;
	r->texH = tex->height;
	r->tex = tex->fmt;
	memcpy(r->px, tex->data, tex->size);
}

// Creates a GPU texture from the store. False if it isn't stored or there is no memory.
static bool ramUpload(const TexPackEntry* e, C3D_Tex* tex, Tex3DS_SubTexture* subtex) {
	TexRamSlot* r = s_ramOn ? ramFind(e) : NULL;
	if (!r || !tex_init_anywhere(tex, r->texW, r->texH, r->tex))
		return false;
	memcpy(tex->data, r->px, r->bytes);
	C3D_TexSetFilter(tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
	C3D_TexFlush(tex);
	subtex_for(subtex, r->w, r->h, r->texW, r->texH);
	r->stamp = ++s_ramClock;
	return true;
}

bool texcache_ram_warm(const TexPack* pack, u32 hash) {
	const TexPackEntry* e = texpack_find(pack, hash);
	if (!e)
		return false;
	if (!s_ramOn || ramFind(e))
		return true;
	u8* rgba = decode_entry_rgba(e);
	if (!rgba)
		return false;
	const int texW = next_pow2(e->width), texH = next_pow2(e->height);
	const bool rgb8 = rgba_is_rgb8(rgba, e->width, e->height, texW, texH);
	const int bpp = rgb8 ? 3 : 4;
	TexRamSlot* r = ramNew(e, (u32)texW * (u32)texH * (u32)bpp);
	if (r) {
		r->texW = (u16)texW;
		r->texH = (u16)texH;
		r->tex = rgb8 ? GPU_RGB8 : GPU_RGBA8;
		memset(r->px, 0, r->bytes);
		swizzle_rgba(rgba, e->width, e->height, texW, bpp, r->px);
	}
	free(rgba);
	return true;
}

void texcache_free(TexCache* c) {
	for (int i = 0; i < c->count; i++) {
		if (c->slots[i].valid && !poolPark(&c->slots[i]))
			C3D_TexDelete(&c->slots[i].tex);
	}
	memset(c, 0, sizeof(*c));
}


// TEXFMT_P8 to a malloc'd RGBA8888 buffer. The palette is BGRA. NULL without a palette or
// if the data is too short.
static u8* decode_p8(const u8* data, u32 len, const u8* palette, u16 width, u16 height) {
	u32 npix = (u32)width * height;
	if (!palette || len < npix)
		return NULL;
	u8* out = (u8*)malloc((size_t)npix * 4);
	if (!out)
		return NULL;
	for (u32 i = 0; i < npix; i++) {
		const u8* p = palette + (u32)data[i] * 4;
		out[i * 4 + 0] = p[2];
		out[i * 4 + 1] = p[1];
		out[i * 4 + 2] = p[0];
		out[i * 4 + 3] = p[3];
	}
	return out;
}

// Decodes any entry to a malloc'd RGBA8888 buffer, reading its pixels from the card first
// if they aren't in memory. NULL on failure.
static u8* decode_entry_rgba(const TexPackEntry* e) {
	if (!e || e->width == 0 || e->height == 0)
		return NULL;
	const u8* px = e->pixelData;
	const u8* pal = e->palette;
	u8* own = NULL;
	if (!px) {
		// Still on the card: read the pixels, and the palette behind them.
		const size_t palLen = e->srcPalOff ? 0x400u : 0u;
		own = e->src ? (u8*)malloc((size_t)e->pixelLen + palLen) : NULL;
		if (!own || !read_at(e->src, e->srcOff, own, e->pixelLen) ||
				(palLen && !read_at(e->src, e->srcPalOff, own + e->pixelLen, palLen))) {
			free(own);
			return NULL;
		}
		px = own;
		if (palLen)
			pal = own + e->pixelLen;
	}
	u8* rgba;
	if (e->format == TEXFMT_RAW_BGRA8888)
		rgba = decode_raw_bgra8888(px, e->pixelLen, e->width, e->height);
	else if (e->format == TEXFMT_P8)
		rgba = decode_p8(px, e->pixelLen, pal, e->width, e->height);
	else
		rgba = decode_dxt(px, e->pixelLen, e->width, e->height, e->format == TEXFMT_DXT3);
	free(own);
	return rgba;
}

// Halves an image in place with a 2x2 box filter. Both sides must be even.
static void halve_rgba(u8* rgba, u16* w, u16* h) {
	u16 nw = (u16)(*w / 2), nh = (u16)(*h / 2);
	for (u16 y = 0; y < nh; y++) {
		for (u16 x = 0; x < nw; x++) {
			const u8* a = rgba + (((size_t)(y * 2) * *w) + x * 2) * 4;
			const u8* b = a + 4;
			const u8* c = a + (size_t)*w * 4;
			const u8* d = c + 4;
			u8* o = rgba + ((size_t)y * nw + x) * 4;
			for (int k = 0; k < 4; k++)
				o[k] = (u8)((a[k] + b[k] + c[k] + d[k] + 2) / 4);
		}
	}
	*w = nw;
	*h = nh;
}

bool texpack_decode_entry(const TexPackEntry* e, int maxDim, bool opaqueIfAlphaEmpty,
		C3D_Tex* tex, Tex3DS_SubTexture* subtex) {
	u8* rgba = decode_entry_rgba(e);
	if (!rgba)
		return false;
	u16 w = e->width, h = e->height;

	// An image with alpha 0 everywhere wouldn't show at all, so for these textures it
	// means "no alpha".
	if (opaqueIfAlphaEmpty) {
		size_t npix = (size_t)w * h;
		bool empty = true;
		for (size_t i = 0; i < npix; i++) {
			if (rgba[i * 4 + 3] != 0) {
				empty = false;
				break;
			}
		}
		if (empty) {
			for (size_t i = 0; i < npix; i++)
				rgba[i * 4 + 3] = 255;
		}
	}
	// Halve until it fits, as long as both sides are even.
	while (maxDim > 0 && ((int)w > maxDim || (int)h > maxDim) &&
			(w & 1) == 0 && (h & 1) == 0 && w > 1 && h > 1)
		halve_rgba(rgba, &w, &h);
	bool ok = upload_rgba_tiled(rgba, w, h, tex, subtex);
	free(rgba);
	return ok;
}

bool texpack_decode_entry_alpha_full(const TexPackEntry* e, C3D_Tex* tex,
		Tex3DS_SubTexture* subtex) {
	u8* rgba = decode_entry_rgba(e);
	if (!rgba)
		return false;
	const size_t npix = (size_t)e->width * e->height;
	u8 peak = 0;
	for (size_t i = 0; i < npix; i++) {
		if (rgba[i * 4 + 3] > peak)
			peak = rgba[i * 4 + 3];
	}
	// Nothing to do if it already reaches 255, or is empty (peak 0).
	if (peak > 0 && peak < 255) {
		for (size_t i = 0; i < npix; i++) {
			const unsigned a = (unsigned)rgba[i * 4 + 3] * 255u / peak;
			rgba[i * 4 + 3] = (u8)(a > 255u ? 255u : a);
		}
	}
	const bool ok = upload_rgba_tiled(rgba, e->width, e->height, tex, subtex);
	free(rgba);
	return ok;
}

C2D_Image texcache_get(TexCache* c, const TexPack* pack, u32 hash) {
	C2D_Image zero = {0};
	for (int i = 0; i < c->count; i++) {
		if (c->slots[i].valid && c->slots[i].hash == hash)
			return c->slots[i].image;
	}
	if (c->count >= TEX_CACHE_MAX)
		return zero;

	const TexPackEntry* e = texpack_find(pack, hash);
	if (!e)
		return zero;

	TexCacheSlot* slot = &c->slots[c->count];
	// Left behind by an earlier screen? Then take it back.
	for (int i = 0; i < s_poolCount; i++) {
		const TexPoolSlot* p = &s_pool[i];
		if (p->s.hash != hash || p->w != e->width || p->h != e->height ||
				p->fmt != (u32)e->format || p->len != e->pixelLen)
			continue;
		*slot = p->s;
		s_poolBytes -= p->s.tex.size;
		s_pool[i] = s_pool[--s_poolCount];
		slot->image.tex = &slot->tex;
		slot->image.subtex = &slot->subtex;
		slot->valid = true;
		c->count++;
		s_poolHits++;
		return slot->image;
	}

	// From the RAM store, or decode it now.
	if (ramUpload(e, &slot->tex, &slot->subtex)) {
		s_ramHits++;
	} else {
		u8* rgba = decode_entry_rgba(e);
		if (!rgba)
			return zero;

		bool ok = upload_rgba_tiled(rgba, e->width, e->height, &slot->tex, &slot->subtex);
		free(rgba);
		if (!ok)
			return zero;
		s_poolMisses++;
		s_ramMisses++;
		ramKeep(e, &slot->tex);
	}

	slot->key.w = e->width;
	slot->key.h = e->height;
	slot->key.fmt = (u32)e->format;
	slot->key.len = e->pixelLen;
	slot->hash = hash;
	slot->image.tex = &slot->tex;
	slot->image.subtex = &slot->subtex;
	slot->valid = true;
	c->count++;
	return slot->image;
}

C2D_Image texcache_find(const TexCache* c, u32 hash) {
	C2D_Image zero = {0};
	for (int i = 0; i < c->count; i++) {
		if (c->slots[i].valid && c->slots[i].hash == hash)
			return c->slots[i].image;
	}
	return zero;
}

u8* texpack_decode_rgba(const TexPackEntry* e, u16* w, u16* h) {
	u8* rgba = decode_entry_rgba(e);
	if (rgba) {
		if (w) *w = e->width;
		if (h) *h = e->height;
	}
	return rgba;
}

bool texpack_upload_rgba(const u8* rgba, u16 w, u16 h, C3D_Tex* tex,
		Tex3DS_SubTexture* subtex) {
	if (!rgba || !tex || !subtex || w == 0 || h == 0)
		return false;
	return upload_rgba_tiled(rgba, w, h, tex, subtex);
}
