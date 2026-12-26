#pragma once
#include <3ds.h>
#include <citro2d.h>

// A track's map: the Bayview city map with that track's route drawn on it. The
// track-select screen shows it in a panel and the minimap uses it as its art.
//
// Each track has its own file, TRACKS/TRACKMAP<id>.BIN: a texture pack holding
// one 512x512 DXT3 texture named TRACKMAP<id>. UI_QRTrackSelect.fng only names a
// placeholder, on Image widget 0x90FE80F3, and the engine puts the current
// track's map on that widget each time the selection changes [SPEED2.EXE
// 0x4B53C0 loads the file, 0x4E04AA sets the widget's texture].
//
// The textures' alpha channel is empty in every one of the files although the
// format says it is used, so they have to be decoded as opaque
// (texpack_decode_entry()'s opaqueIfAlphaEmpty) or the map is invisible.

// The largest side for the track-select panel. The panel is about 163 screen
// pixels wide, so half size loses nothing and takes 256 KB instead of 1 MB.
#define TRACKMAP_MAX_DIM 256

// Native size, for the free-roam minimap (minimap.c), which blows a small part
// of the art up to fill the bottom screen. 1 MB while loaded.
#define TRACKMAP_FULL_DIM 512

// The one map loaded; trackmap_load() replaces whatever was there. It does not
// go through TexCache because that never evicts.
typedef struct {
	int trackId; // -1 when nothing is loaded
	C3D_Tex tex;
	Tex3DS_SubTexture subtex;
	C2D_Image image;
	bool valid;
} TrackMap;

void trackmap_init(TrackMap* m);
void trackmap_free(TrackMap* m);

// bStringHash of "TRACKMAP<id>", the texture's name in its pack [SPEED2.EXE
// 0x50B990, 0x43DB50].
u32 trackmap_texture_hash(int trackId);

// "TRACKS/TRACKMAP<id>.BIN", the file's path under the game folder.
void trackmap_rel_path(int trackId, char* out, size_t outSize);

// Loads the map at `filePath` (an absolute path to TRACKMAP<trackId>.BIN) and
// uploads its texture. Returns true at once when `trackId` is already loaded,
// whatever size it was loaded at. On failure the previous map is gone and
// `m->valid` is false, so a missing file draws nothing rather than the wrong
// track's route.
//
// The image is halved until neither side is over `maxDim`: TRACKMAP_MAX_DIM for
// the track-select panel, TRACKMAP_FULL_DIM for the minimap.
bool trackmap_load(TrackMap* m, const char* filePath, int trackId, int maxDim);
