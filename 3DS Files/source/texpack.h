#pragma once
#include <3ds.h>
#include <citro2d.h>
#include <stdio.h>

// Loader for the game's texture packs (.tpk) and the caches that turn their textures into
// GPU ones. It reads the variant embedded in GLOBALB.BUN, the InGame*.bun files, the
// track maps and FrontB.lzc: a 0xb3300000 container holding a 0xb3310000 info chunk and a
// 0xb3320000 chunk of pixels. Unlike the car and track TEXTURES.BIN, the pixels aren't
// compressed any further than their DXT blocks.
//
// The format is written up in docs/formats/texture-tpk.md ("Frontend/global variant").
// tools/extract_global_textures.py is the Python version of the same parser.

// Pixel formats, from the format record's code at +0x14: ASCII "DXT1" or "DXT3", 0x15 for
// raw BGRA8888, 0x29 for palettized.
typedef enum {
	TEXFMT_DXT1,
	TEXFMT_DXT3,
	TEXFMT_RAW_BGRA8888,
	// D3DFMT_P8: one byte per pixel into a 256-entry BGRA8888 palette. A container's
	// palettes are packed together at the start of its pixel leaf, one per palettized
	// record, in record order. No record says where its own is, only how long (+0x3C).
	TEXFMT_P8,
} TexPixFormat;

// One texture in a pack.
typedef struct {
	u32 hash;
	u16 width, height;
	TexPixFormat format;
	const u8* pixelData; // into the pack's buffer, valid only while that lives
	u32 pixelLen;
	// TEXFMT_P8 only: this texture's palette. NULL for other formats, and when the
	// palettes don't fit in front of the pixels; such a texture isn't drawn at all rather
	// than in another one's colours.
	const u8* palette;
	// For a pack still on the card (texpack_load()), pixelData and palette are NULL and
	// these say where the bytes are in the open file. srcPalOff 0 = no palette.
	FILE* src;
	u32 srcOff, srcPalOff;
} TexPackEntry;

// An indexed pack.
typedef struct {
	u8* fileBuf; // the whole file if it had to be read whole, otherwise NULL
	size_t fileSize;
	TexPackEntry* entries;
	int count;
	FILE* fp; // texpack_load()'s open file, closed by texpack_free()
} TexPack;

// Why the last texpack_load() or texpack_load_mem() returned false. For logging only.
enum {
	TEXPACK_FAIL_NONE = 0,
	TEXPACK_FAIL_OPEN,            // fopen() refused
	TEXPACK_FAIL_SIZE,            // ftell() <= 0
	TEXPACK_FAIL_MALLOC_FILE,     // whole-file malloc refused  (size = bytes asked)
	TEXPACK_FAIL_READ,            // short fread()
	TEXPACK_FAIL_CALLOC_ENTRIES,  // entry-table calloc refused (size = bytes asked)
	TEXPACK_FAIL_NO_CONTAINERS,   // parsed fine, found zero textures
};

typedef struct {
	int stage; // TEXPACK_FAIL_*
	u32 size;
	int count;
} TexPackFail;

extern TexPackFail g_texpackFail;

// Indexes the textures of every container in `path`. The file isn't read into memory:
// the chunk headers are walked with seeks and the pixels stay on the card until a texture
// is decoded, because an 8MB block for GLOBALB.BUN is often not to be had while a world
// is open. The file stays open until texpack_free(). If the walk finds no container the
// file is read whole and searched instead. False if it can't be opened or has none.
bool texpack_load(const char* path, TexPack* out);

// The same for a buffer that is already in memory and decompressed. FRONTEND/FrontB.lzc
// needs it: next to the .fng screens it holds two packs of its own, with the
// frontend-only textures such as the main menu's icons and logo. The buffer stays the
// caller's and must outlive the pack.
bool texpack_load_mem(const u8* buf, size_t len, TexPack* out);

void texpack_free(TexPack* t);

// texpack_load() that remembers: later calls for the same path get the same index back
// without touching the card. A pack that had to be read whole isn't kept, to save memory.
// Give the result back with texpack_release(), never texpack_free().
bool texpack_load_shared(const char* path, TexPack* out);
void texpack_release(TexPack* t);

// Finds a texture by name hash, NULL if the pack hasn't got it. A linear scan, which is
// fine for the few lookups a screen does as it loads.
const TexPackEntry* texpack_find(const TexPack* t, u32 hash);

// Decodes one texture into a GPU texture the caller owns and must C3D_TexDelete(). For
// textures that get swapped while a screen is up, like the track map: TexCache never
// evicts, so it would only fill up.
//
// `maxDim`, when above 0, halves the image until neither side exceeds it, which saves
// linear memory (see trackmap.h).
//
// `opaqueIfAlphaEmpty` makes the image opaque if every texel has alpha 0. The track maps
// need it: they are DXT3 with empty alpha blocks and would be invisible otherwise.
bool texpack_decode_entry(const TexPackEntry* e, int maxDim, bool opaqueIfAlphaEmpty,
	C3D_Tex* tex, Tex3DS_SubTexture* subtex);

// texpack_decode_entry() with the alpha rescaled so that its peak becomes 255. For
// MINIMAP_MASK, whose circle has alpha 204: that is the translucency the PC draws the
// minimap over the 3D view with (psMiniMapAlphaMask, Speed.elf 0x801e6640), but here the
// map sits on a panel and only the shape is wanted. Scaling keeps the rim's soft edge.
bool texpack_decode_entry_alpha_full(const TexPackEntry* e, C3D_Tex* tex,
	Tex3DS_SubTexture* subtex);

// Decoded GPU textures keyed by hash, one cache per screen. Widgets that share a texture
// share the slot, and the pack can be freed once everything the screen uses is in here.
// It never evicts. The size is set by UI_QRCarSelect, which holds every car's badge and
// every manufacturer's logo (48 on the US data) on top of its own art.
#define TEX_CACHE_MAX 128

// One cached texture. `image` points at the slot's own tex and subtex, so a slot can't be
// copied without setting those pointers again.
typedef struct {
	u32 hash;
	C3D_Tex tex;
	Tex3DS_SubTexture subtex;
	C2D_Image image;
	bool valid;
	// Size, format and byte count of the pack entry it came from. The pool compares them
	// so that another pack's texture of the same name isn't mistaken for this one.
	// len 0 = not from texcache_get(), never kept in the pool.
	struct { u16 w, h; u32 fmt, len; } key;
} TexCacheSlot;

typedef struct {
	TexCacheSlot slots[TEX_CACHE_MAX];
	int count;
} TexCache;

void texcache_init(TexCache* c);
// Empties the cache. Textures go to the cross-screen pool where possible, the rest are
// deleted.
void texcache_free(TexCache* c);

// The cross-screen pool: textures of closed screens, kept for the next screen that wants
// them. It must be off while a world is open, since the world needs the linear memory;
// turning it off empties it.
void texcache_pool_enable(bool on);
void texcache_pool_flush(void);
void texcache_pool_stats(u32* hits, u32* misses, int* parked, u32* bytes);
// The RAM store, used instead of the pool while a world is open: textures kept decoded in
// the ordinary heap, so opening an in-world screen neither reads the card nor decodes.
// Turning it off leaves the contents for the next world; drop frees them.
void texcache_ram_enable(bool on);
// Puts a texture into the store before any screen needs it. False if the pack doesn't
// have it (try the next pack) or it couldn't be decoded.
bool texcache_ram_warm(const TexPack* pack, u32 hash);
void texcache_ram_drop(void);
void texcache_ram_stats(int* count, u32* bytes, u32* hits, u32* misses);
// Counts since boot: textures that went into the world's arena because the ordinary
// linear heap was full, and textures that fitted in neither.
u32 texpack_arena_uploads(void);
u32 texpack_upload_fails(void);
// Textures uploaded as RGB8 instead of RGBA8 since boot, and the KB that saved.
void texpack_rgb8_stats(u32* uploads, u32* savedKB);

// The texture for `hash`, decoded from `pack` and cached on first use. Returns an empty
// image if the pack hasn't got it, it can't be decoded or the cache is full, so check
// img.tex != NULL before drawing.
C2D_Image texcache_get(TexCache* c, const TexPack* pack, u32 hash);

// Looks in the cache only, for use once the pack has been freed. Empty image if the
// texture was never cached.
C2D_Image texcache_find(const TexCache* c, u32 hash);

// Decodes a texture to RGBA8 in main memory, row 0 at the top, for one the CPU reads
// itself (rain.c's RAINDROPPC). The caller frees it. NULL if it can't be decoded; `w` and
// `h` receive the size and may be NULL.
u8* texpack_decode_rgba(const TexPackEntry* e, u16* w, u16* h);

// Uploads RGBA8 pixels (row 0 at the top) as a GPU texture padded to a power of two, with
// `subtex` covering the used part. For the port's own art, such as the button sheet
// data/buttons3ds.bin.
bool texpack_upload_rgba(const u8* rgba, u16 w, u16 h, C3D_Tex* tex,
	Tex3DS_SubTexture* subtex);
