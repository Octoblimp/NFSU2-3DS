#include "trackmap.h"
#include "texpack.h"
#include <stdio.h>
#include <string.h>

// Loads one track's city map with its route drawn on it. See trackmap.h.

void trackmap_init(TrackMap* m) {
	memset(m, 0, sizeof(*m));
	m->trackId = -1;
}

void trackmap_free(TrackMap* m) {
	if (m->valid)
		C3D_TexDelete(&m->tex);
	memset(m, 0, sizeof(*m));
	m->trackId = -1;
}

u32 trackmap_texture_hash(int trackId) {
	// Same bStringHash as trackdb_track_name_hash(): seed 0xFFFFFFFF,
	// h = c + h * 0x21. The name is already upper case, so no fold is needed.
	char key[32];
	snprintf(key, sizeof(key), "TRACKMAP%d", trackId);
	u32 h = 0xFFFFFFFFu;
	for (const unsigned char* p = (const unsigned char*)key; *p; p++)
		h = (u32)*p + h * 0x21u;
	return h;
}

void trackmap_rel_path(int trackId, char* out, size_t outSize) {
	snprintf(out, outSize, "TRACKS/TRACKMAP%d.BIN", trackId);
}

bool trackmap_load(TrackMap* m, const char* filePath, int trackId, int maxDim) {
	if (m->valid && m->trackId == trackId)
		return true;

	trackmap_free(m);

	// The file is one texture pack, released again as soon as its one texture
	// is decoded.
	TexPack pack;
	if (!texpack_load(filePath, &pack))
		return false;

	u32 hash = trackmap_texture_hash(trackId);
	const TexPackEntry* e = texpack_find(&pack, hash);
	// These packs hold exactly one texture. If its name does not match, take it
	// anyway: the file was chosen by track id, so it cannot be another track's.
	if (!e && pack.count == 1)
		e = &pack.entries[0];
	if (!e) {
		texpack_free(&pack);
		return false;
	}

	// opaqueIfAlphaEmpty: these are DXT3 with an entirely empty alpha channel
	// (see trackmap.h) and would come out fully transparent without it.
	bool ok = texpack_decode_entry(e, maxDim, true, &m->tex, &m->subtex);
	texpack_free(&pack);
	if (!ok)
		return false;

	m->image.tex = &m->tex;
	m->image.subtex = &m->subtex;
	m->trackId = trackId;
	m->valid = true;
	return true;
}
