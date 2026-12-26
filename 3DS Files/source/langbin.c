// Language string tables: loading, UTF-8 conversion and lookup. See langbin.h.
#include "langbin.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// One string: its key and its place in the string blob. Sorted by hash.
typedef struct {
	u32 hash;
	s32 stringOffset;
} LangTableEntry;

// The strings are stored one byte per character in a codepage of the file's own, which it
// carries as a 256-entry byte -> Unicode table (header[0]). It is not Windows-1252: 0x82 is
// U+2122 (TM) and 0x81 is U+2019, for example. citro2d parses UTF-8 and would draw such
// bytes as '?', so the blob is converted once, at load.
//
// A zero entry is taken as identity (byte = codepoint, i.e. Latin-1). It may really mean
// "no glyph in the game's font", but a plausible glyph beats a '?'.
#define LANGBIN_WCHAR_COUNT 256

// PORT: French.bin puts a no-break space (U+00A0) before every colon, and the UI font has
// no glyph for it. A plain space looks the same.
static u32 langbin_fold(u32 cp) {
	return cp == 0xA0 ? 0x20 : cp;
}

// Bytes `cp` takes in UTF-8.
static u32 langbin_utf8_len(u32 cp) {
	if (cp < 0x80) return 1;
	if (cp < 0x800) return 2;
	return 3; // the table is u16, so U+FFFF is the ceiling
}

// Writes `cp` as UTF-8 at `p` and returns the end.
static char* langbin_utf8_put(char* p, u32 cp) {
	if (cp < 0x80) {
		*p++ = (char)cp;
	} else if (cp < 0x800) {
		*p++ = (char)(0xC0 | (cp >> 6));
		*p++ = (char)(0x80 | (cp & 0x3F));
	} else {
		*p++ = (char)(0xE0 | (cp >> 12));
		*p++ = (char)(0x80 | ((cp >> 6) & 0x3F));
		*p++ = (char)(0x80 | (cp & 0x3F));
	}
	return p;
}

// Rebuilds the strings as UTF-8 and repoints every table entry at the new blob, copying
// entry by entry since nothing reads a string any other way. False only when out of
// memory, which leaves the table as it was loaded.
static bool langbin_to_utf8(LangTable* t, const u16* remap) {
	LangTableEntry* entries = (LangTableEntry*)((u8*)t->data + t->tableOffset);
	const char* blob = (const char*)t->data + t->stringsOffset;

	u32 need = 0;
	// Measure first.
	bool anyHigh = false;
	for (u32 i = 0; i < t->numStrings; i++) {
		const u8* s = (const u8*)blob + entries[i].stringOffset;
		for (; *s; s++) {
			if (*s < 0x80) {
				need++;
			} else {
				anyHigh = true;
				const u16 m = remap[*s];
				need += langbin_utf8_len(langbin_fold(m ? m : *s));
			}
		}
		need++; // NUL
	}
	if (!anyHigh)
		return true; // already valid UTF-8; leave the blob alone

	char* out = (char*)malloc(need);
	if (!out)
		return false;

	char* w = out;
	for (u32 i = 0; i < t->numStrings; i++) {
		const u8* s = (const u8*)blob + entries[i].stringOffset;
		entries[i].stringOffset = (s32)(w - out);
		for (; *s; s++) {
			const u16 m = *s < 0x80 ? 0 : remap[*s];
			w = langbin_utf8_put(w, langbin_fold(m ? m : *s));
		}
		*w++ = '\0';
	}
	t->utf8 = out;

	// The original blob is dead now and is most of the file. The entry table sits below
	// it, so the payload can be trimmed at stringsOffset. A realloc that fails just keeps
	// the bigger buffer.
	void* shrunk = realloc(t->data, t->stringsOffset);
	if (shrunk)
		t->data = shrunk;
	return true;
}

#define LANGBIN_MAX_SIZE (16u << 20) // far above any real table (about 300 KB)

// Whether the entry table and every string it points at lie inside the `size` bytes loaded.
// The table has to sit below the strings, see the end of langbin_to_utf8().
static bool langbin_valid(const LangTable* t, u32 size) {
	if (t->stringsOffset > size || t->tableOffset > t->stringsOffset ||
			t->numStrings > (t->stringsOffset - t->tableOffset) / sizeof(LangTableEntry))
		return false;
	const LangTableEntry* entries = (const LangTableEntry*)((const u8*)t->data + t->tableOffset);
	for (u32 i = 0; i < t->numStrings; i++)
		if ((u32)entries[i].stringOffset >= size - t->stringsOffset)
			return false;
	return true;
}

bool langbin_load(const char* path, LangTable* out) {
	out->data = NULL;
	out->utf8 = NULL;
	out->kept = false;

	FILE* f = fopen(path, "rb");
	if (!f) return false;

	u32 chunkHeader[2]; // {type, size}, per the shared bChunk container format
	if (fread(chunkHeader, 4, 2, f) != 2) { fclose(f); return false; }
	if (chunkHeader[0] != 0x00039000) { fclose(f); return false; } // not a string table

	u32 size = chunkHeader[1];
	if (size < 16 || size > LANGBIN_MAX_SIZE) { fclose(f); return false; }
	void* buf = malloc(size + 1);
	if (!buf) { fclose(f); return false; }
	if (fread(buf, 1, size, f) != size) { free(buf); fclose(f); return false; }
	fclose(f);
	((u8*)buf)[size] = 0; // ends the last string even in a damaged file

	// Header: {wcharTableOffset, numStrings, tableOffset, stringsOffset}, all u32 LE.
	u32* header = (u32*)buf;
	out->data = buf;
	out->numStrings = header[1];
	out->tableOffset = header[2];
	out->stringsOffset = header[3];
	if (!langbin_valid(out, size)) {
		free(buf);
		out->data = NULL;
		return false;
	}

	// The codepage table is {s32 count; u16 entries[count];}. Anything but the 256-entry
	// form is left undecoded.
	const u32 wcharOffset = header[0];
	if (wcharOffset <= size - 4) {
		const s32 count = *(const s32*)((u8*)buf + wcharOffset);
		if (count == LANGBIN_WCHAR_COUNT &&
				size - 4 - wcharOffset >= LANGBIN_WCHAR_COUNT * 2) {
			const u16* remap = (const u16*)((u8*)buf + wcharOffset + 4);
			langbin_to_utf8(out, remap);
		}
	}
	return true;
}

const char* langbin_lookup(const LangTable* t, u32 hash) {
	if (!t->data) return NULL;

	LangTableEntry* entries = (LangTableEntry*)((u8*)t->data + t->tableOffset);
	// Entries are sorted by hash, so this is a binary search, as the game's own is.
	s32 lo = 0, hi = (s32)t->numStrings - 1;
	while (lo <= hi) {
		s32 mid = (lo + hi) / 2;
		if (entries[mid].hash == hash) {
			// Offsets index the UTF-8 rebuild once langbin_to_utf8() has run.
			return t->utf8 ? t->utf8 + entries[mid].stringOffset
					: (const char*)t->data + t->stringsOffset + entries[mid].stringOffset;
		} else if (entries[mid].hash < hash) {
			lo = mid + 1;
		} else {
			hi = mid - 1;
		}
	}
	return NULL;
}

void langbin_free(LangTable* t) {
	if (t->kept) {
		memset(t, 0, sizeof(*t));
		return;
	}
	if (t->data) free(t->data);
	t->data = NULL;
	if (t->utf8) free(t->utf8);
	t->utf8 = NULL;
}

// The table langbin_keep() holds, and whether keeping is on.
static LangTable s_kept;
static bool s_keep;

void langbin_keep(bool on) {
	s_keep = on;
	if (!on)
		langbin_free(&s_kept);
}

bool langbin_load_kept(const char* path, LangTable* out) {
	if (!s_keep)
		return langbin_load(path, out);
	// The game loads one language at a time, so the first file in is the one.
	if (!s_kept.data && !langbin_load(path, &s_kept))
		return langbin_load(path, out);
	*out = s_kept;
	out->kept = true;
	return true;
}
