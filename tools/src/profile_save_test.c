// Host test for profile_save.c's career save, run by tools/profile_save_check.py in an empty
// folder. It makes a profile, saves it, damages the save the ways a power loss can, and
// checks that the profile still loads and that the next save repairs both files.
#include "profile_save.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

// What profile_save.c needs from the rest of the game.
void dbglog_line(const char* tag, const char* msg) { (void)tag; printf("    %s\n", msg); }
void options_default(ProfileOptions* o, int language) { (void)language; memset(o, 0, sizeof(*o)); }
void options_default_trax(OptTraxSong t[OPTIONS_TRAX_SONGS]) { (void)t; }
bool options_trax_valid(const OptTraxSong t[OPTIONS_TRAX_SONGS]) { (void)t; return true; }

#define MAIN   "save/Test/Test"
#define MIRROR MAIN PROFILE_MIRROR_EXT

static int g_faults;
static void check(bool ok, const char* what) {
	printf("%s: %s\n", ok ? "ok" : "FAULT", what);
	if (!ok) g_faults++;
}

static long sizeOf(const char* path) {
	struct stat st;
	return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

// Overwrites the middle of the file, as a write cut off part way leaves it.
static void tear(const char* path) {
	FILE* f = fopen(path, "r+b");
	fseek(f, sizeOf(path) / 2, SEEK_SET);
	for (int i = 0; i < 4096; i++) fputc(0xA5, f);
	fclose(f);
}

static void cutTo(const char* path, long n) {
	unsigned char* d = calloc(1, (size_t)n + 1);
	FILE* f = fopen(path, "rb");
	if (fread(d, 1, (size_t)n, f) != (size_t)n) g_faults++;
	fclose(f);
	f = fopen(path, "wb");
	fwrite(d, 1, (size_t)n, f);
	fclose(f);
	free(d);
}

static bool same(const char* a, const char* b) {
	FILE *x = fopen(a, "rb"), *y = fopen(b, "rb");
	int c = 0, d = 0;
	while (x && y && (c = fgetc(x)) == (d = fgetc(y)) && c != EOF) {}
	const bool r = x && y && c == EOF && d == EOF;
	if (x) fclose(x);
	if (y) fclose(y);
	return r;
}

static NfsProfile p, q;

// The save has just been damaged as `what` says: load it, save it, load it again.
static void repair(const char* what, unsigned cash) {
	printf("-- %s\n", what);
	memset(&p, 0, sizeof(p));
	check(profile_load_file(MAIN, &p) && p.cash == cash, "loads, from the good copy");
	check(strcmp(p.sourcePath, MAIN) == 0, "keeps the main file's path");
	p.cash = cash + 1;
	check(profile_save_career(&p), "saves");
	check(same(MAIN, MIRROR), "both files whole and the same");
	memset(&q, 0, sizeof(q));
	check(profile_load_file(MAIN, &q) && q.cash == cash + 1, "the new save loads");
}

int main(void) {
	profile_set_save_root("save");
	check(profile_save_create("Test", 1000), "create");
	check(profile_load_file(MAIN, &p) && !p.jumpToGarage, "a new profile has no Jump to Garage");
	p.cash = 5000;
	p.jumpToGarage = true;
	check(profile_save_career(&p), "save");
	check(same(MAIN, MIRROR), "the mirror is the save");
	check(profile_load_file(MAIN, &q) && q.cash == 5000 && q.jumpToGarage,
		"cash and Jump to Garage come back");

	tear(MAIN);
	repair("the save torn", 5000);
	cutTo(MAIN, 100);
	repair("the save cut short", 5001);
	cutTo(MAIN, 0);
	repair("the save empty", 5002);
	remove(MAIN);
	repair("the save gone", 5003);
	tear(MIRROR);
	repair("the mirror torn", 5004);

	// The torn save must be written before its mirror, the only good copy. With the save's
	// path blocked, that first write fails and the mirror has to be left alone.
	printf("-- the save cannot be written\n");
	remove(MAIN);
#ifdef _WIN32
	mkdir(MAIN);
#else
	mkdir(MAIN, 0777);
#endif
	check(profile_load_file(MAIN, &p), "loads from the mirror");
	p.cash = 1;
	check(!profile_save_career(&p), "the save fails");
	check(profile_load_file(MIRROR, &q) && q.cash == 5005, "the mirror is untouched");

	tear(MIRROR);
	check(!profile_load_file(MAIN, &p), "neither whole: refused");
	printf("faults %d\n", g_faults);
	return g_faults != 0;
}
