#pragma once
#include <stdbool.h>

// The rolling text of the Credits screen (Credits.fng).
//
// The file: retail picks CREDITS\<prefix><language>.TXT (SPEED2.EXE 0x4B87F8),
// where the prefix is "NA_" or "UK_" by territory, or GERMAN.TXT. This port
// ships English and reads CREDITS/NA_ENGLISH.TXT, retail's own UTF-16 file,
// unconverted.
//
// How it is split into lines (0x525A30, 0x5113F0): the BOM is skipped, CR and
// LF end a line, and blank lines are dropped, so they never reach the roll. A
// line longer than CREDITS_WRAP_CHARS is wrapped at the last run of spaces that
// fits. When the lines run out the screen starts the roll again (0x4B88D3).
//
// Retail does this in place in the file buffer; here it is done once at load,
// into UTF-8.
#define CREDITS_WRAP_CHARS 45

// Reads and parses one credits file, replacing any earlier one. False leaves the
// roll empty, which the screen must cope with: the file is optional on the card.
bool credits_load(const char* path);
void credits_unload(void);

// The parsed roll, in file order. credits_line() returns UTF-8, or NULL when `i`
// is out of range.
int credits_count(void);
const char* credits_line(int i);
