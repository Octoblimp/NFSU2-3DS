#pragma once
#include <3ds.h>

// Reader for the game's LANGUAGES/*.bin string tables (bChunk type 0x00039000), which map
// a string-name hash to its text. The layout is written up in tools/language_bin.py. The
// file is read from GameDir at run time; no game text is built into the app.
typedef struct {
	void* data; // malloc'd payload of the 0x39000 leaf
	u32 numStrings;
	u32 tableOffset;   // hash-sorted {hash, offset} entries, from `data`
	u32 stringsOffset; // the original string blob, from `data`
	// UTF-8 rebuild of the strings, or NULL when they were pure ASCII. When set, the entry
	// offsets index it and the original blob has been dropped.
	char* utf8;
	bool kept; // borrowed from the kept table: langbin_free() only forgets it
} LangTable;

// False if the file is missing or not a string table.
bool langbin_load(const char* path, LangTable* out);
// The UTF-8 text for `hash`, owned by the table. NULL if it isn't there.
const char* langbin_lookup(const LangTable* t, u32 hash);
void langbin_free(LangTable* t);

// Keeps the language file in memory while a world is open, so in-world screens don't read
// it off the card again. langbin_load_kept() is plain langbin_load() while keeping is off.
// Tables it returned must be freed before langbin_keep(false).
void langbin_keep(bool on);
bool langbin_load_kept(const char* path, LangTable* out);
