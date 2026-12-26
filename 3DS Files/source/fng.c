// Parser for the game's .fng frontend screens (menus, dialogs, HUD) into a flat
// widget list. See fng.h for the format notes and what each field means.
#include "fng.h"
#include <math.h>
#include <string.h>
#include "ffn.h"

#define FNG_MAX_RES_RECORDS 128

typedef struct {
	u32 nameOffset; // byte offset into the RsNm blob captured by this package's Res\xCC chunk
} FngResRecord;

// Working state of one fng_parse() call.
typedef struct {
	FngResRecord records[FNG_MAX_RES_RECORDS];
	int recordCount;
	const u8* nameBlob; // Res\xCC's RsNm sibling; records' nameOffset indexes into this
	size_t nameBlobLen;
	FngScreen* screen;
	int curWidget; // the FOb's ObjD widget its Scrp chunks belong to, or -1
	// FngWidget.initHides' two halves, per widget, until the post-pass in
	// fng_parse() joins them: INIT's Sc names HIDE, and HIDE takes alpha to 0.
	u8 initChainsHide[FNG_MAX_WIDGETS];
	u8 hideClearsAlpha[FNG_MAX_WIDGETS];
} FngParseState;

#define FNG_SCRIPT_INIT 0x001744B3u // FEHashUpper("INIT")
#define FNG_SCRIPT_HIDE 0x0016A259u // FEHashUpper("HIDE")

// Hash the texture packs are keyed by (retail bStringHash). An image's texture is
// found by hashing its upper-cased base name, as the engine does at load
// (FEngine LoadResources, Speed.elf 0x8014d644). The RsRq record's own `hash`
// field is a package-local one and won't find anything.
static u32 b_string_hash(const char* s) {
	u32 h = (u32)-1;
	for (const unsigned char* p = (const unsigned char*)s; *p; p++)
		h = (u32)*p + h * 0x21u;
	return h;
}

// True for a resource record naming one of the engine's `.ffn` bitmap fonts. The
// record's kind field (2 for fonts) isn't kept, and the suffix says the same.
static bool name_is_font(const char* name) {
	size_t n = strlen(name);
	return n >= 4 && (strcmp(name + n - 4, ".ffn") == 0 || strcmp(name + n - 4, ".FFN") == 0);
}

// Point size from a font record's name, its last run of digits:
// "ConduitMdITC_TT21i.ffn" -> 21. 0 when there are none, which the caller takes
// as "use the flat menu scale".
static u16 font_point_size(const char* name) {
	size_t n = strlen(name);
	if (n >= 4)
		n -= 4; // skip ".ffn"
	size_t end = n;
	while (end > 0 && (name[end - 1] < '0' || name[end - 1] > '9'))
		end--;
	size_t start = end;
	while (start > 0 && name[start - 1] >= '0' && name[start - 1] <= '9')
		start--;
	u16 v = 0;
	for (size_t i = start; i < end; i++)
		v = (u16)(v * 10 + (name[i] - '0'));
	return v;
}

// Texture hash for a resource name: directory and extension stripped, upper-cased.
static u32 resource_texture_hash(const char* name) {
	// Base name (retail GetBaseName).
	const char* base = name;
	for (const char* p = name; *p; p++) {
		if (*p == '\\' || *p == '/')
			base = p + 1;
	}
	char buf[256];
	size_t n = 0;
	for (; base[n] && n < sizeof(buf) - 1; n++)
		buf[n] = base[n];
	buf[n] = '\0';
	for (size_t i = n; i > 0; i--) {
		if (buf[i - 1] == '.') {
			buf[i - 1] = '\0';
			break;
		}
	}
	// ASCII a-z only, as retail bToUpper.
	for (size_t i = 0; buf[i]; i++) {
		if ((unsigned char)(buf[i] - 'a') < 26)
			buf[i] &= 0x5f;
	}
	return b_string_hash(buf);
}

static u32 read_u32(const u8* b, size_t off) {
	u32 v;
	memcpy(&v, b + off, 4);
	return v;
}

static u16 read_u16(const u8* b, size_t off) {
	u16 v;
	memcpy(&v, b + off, 2);
	return v;
}

static float read_float(const u8* b, size_t off) {
	float v;
	memcpy(&v, b + off, 4);
	return v;
}

static bool tag2_is(const u8* payload, const char* tag) {
	return payload[0] == tag[0] && payload[1] == tag[1];
}

// Calls `handle` for each sibling chunk in [start, end). A chunk is
// [FourCC:4][payload length, LE u32:4][payload].
typedef void (*ChunkHandler)(const u8* buf, size_t pstart, size_t pend, const u8* tag, FngParseState* st);

static void walk_chunks(const u8* buf, size_t start, size_t end, FngParseState* st, ChunkHandler handle) {
	size_t off = start;
	while (off + 8 <= end) {
		const u8* tag = buf + off;
		u32 length = read_u32(buf, off + 4);
		size_t pstart = off + 8;
		size_t pend = pstart + length;
		if (pend > end)
			break;
		handle(buf, pstart, pend, tag, st);
		off = pend;
	}
}

// Parses one ObjD entry, a run of [Tag:2][Length:u16][Payload] records, into a new
// widget on the screen. The Res\xCC table has to have been walked already, or the
// widget's resource index can't be resolved.
static void parse_objd(const u8* payload, size_t n, FngParseState* st) {
	st->curWidget = -1;
	if (st->screen->widgetCount >= FNG_MAX_WIDGETS)
		return;
	st->curWidget = st->screen->widgetCount;
	FngWidget* w = &st->screen->widgets[st->screen->widgetCount++];
	memset(w, 0, sizeof(*w));
	w->parentIndex = -1;
	bool hasResourceIndex = false;
	u16 resourceIndex = 0;

	size_t off = 0;
	while (off + 4 <= n) {
		const u8* tag = payload + off;
		u16 length = read_u16(payload, off + 2);
		off += 4;
		if (off + length > n)
			break;
		const u8* data = payload + off;
		off += length;

		if (tag2_is(tag, "Ot")) {
			if (length >= 4)
				w->type = (int)read_u32(data, 0);
		} else if (tag2_is(tag, "OP")) {
			if (length >= 16) {
				// Not a position, whatever the name suggests: a GUID (what a
				// child's PA tag names as its parent), then the name hash that
				// screen code finds the widget by.
				w->guid = read_u32(data, 0);
				w->hasGuid = true;
				w->objHash = read_u32(data, 4);
				w->hasObjHash = true;
				w->flags = read_u32(data, 8);
				w->hasFlags = true;
				resourceIndex = read_u16(data, 12);
				hasResourceIndex = true;
			}
		} else if (tag2_is(tag, "PA")) {
			// Parent GUID. resolve_parents() turns it into an index once every
			// widget's own GUID is known.
			if (length >= 4) {
				w->parentGuid = read_u32(data, 0);
				w->hasParentGuid = true;
			}
		} else if (tag2_is(tag, "SA")) {
			// The object's track data, copied verbatim by the engine: color,
			// position, rotation, size. +0x20 is the vertical axis and +0x24 the
			// z-order (see fng.h).
			if (length >= 0x10) {
				// Color: four u32 channels in B,G,R,A order.
				w->colorB = (u8)read_u32(data, 0x00);
				w->colorG = (u8)read_u32(data, 0x04);
				w->colorR = (u8)read_u32(data, 0x08);
				w->colorA = (u8)read_u32(data, 0x0c);
				w->hasColor = true;
			}
			if (length >= 0x28) {
				w->posX = read_float(data, 0x1c);
				w->posY = read_float(data, 0x20);
				w->posDepth = read_float(data, 0x24);
				w->hasPos = true;
			}
			if (length >= 0x38) {
				// Rotation quaternion, reduced to the screen-plane 2x2 of its matrix.
				float qx = read_float(data, 0x28);
				float qy = read_float(data, 0x2c);
				float qz = read_float(data, 0x30);
				float qw = read_float(data, 0x34);
				w->rotAngle = 2.0f * atan2f(qz, qw);
				w->rotM[0] = 1.0f - 2.0f * (qy * qy + qz * qz);
				w->rotM[1] = 2.0f * (qx * qy - qz * qw);
				w->rotM[2] = 2.0f * (qx * qy + qz * qw);
				w->rotM[3] = 1.0f - 2.0f * (qx * qx + qz * qz);
				w->hasRot = true;
			}
			if (length >= 0x44) {
				w->sizeW = read_float(data, 0x38);
				w->sizeH = read_float(data, 0x3c);
				w->hasSize = true;
			}
		} else if (tag2_is(tag, "SH")) {
			if (length >= 4) {
				w->stringHash = read_u32(data, 0);
				w->hasStringHash = true;
			}
		} else if (tag2_is(tag, "Sj")) {
			// Justification bits, see FngWidget.justify.
			if (length >= 4) {
				w->justify = read_u32(data, 0);
				w->hasJustify = true;
			}
		} else if (tag2_is(tag, "Sw")) { // word-wrap width
			if (length >= 4) {
				w->maxWidth = read_u32(data, 0);
				w->hasMaxWidth = true;
			}
		} else if (tag2_is(tag, "Sl")) { // extra line spacing
			if (length >= 4) {
				w->leading = (s32)read_u32(data, 0);
				w->hasLeading = true;
			}
		} else if (tag2_is(tag, "St")) {
			// Literal UTF-16LE text, for strings that can't come from a language
			// file (see FngWidget.literalText). Reduced to ASCII.
			size_t chars = length / 2;
			size_t maxChars = sizeof(w->literalText) - 1;
			size_t i;
			for (i = 0; i < chars && i < maxChars; i++) {
				u16 cu = read_u16(data, i * 2);
				if (cu == 0)
					break;
				w->literalText[i] = (cu < 0x80) ? (char)cu : '?';
			}
			w->literalText[i] = '\0';
			if (i > 0)
				w->hasLiteralText = true;
		}
	}

	if (hasResourceIndex) {
		if (resourceIndex != 0xFFFF && resourceIndex < (u16)st->recordCount) {
			u32 nameOff = st->records[resourceIndex].nameOffset;
			if (st->nameBlob && nameOff < st->nameBlobLen) {
				const char* name = (const char*)st->nameBlob + nameOff;
				if (name_is_font(name)) {
					// A font picks a point size and is not a texture, so
					// hasResourceRef stays false.
					w->hasFontRef = true;
					w->fontPointSize = font_point_size(name);
					w->fontNameHash = ffn_name_hash(name);
				} else {
					w->resourceHash = resource_texture_hash(name);
					w->hasResourceRef = true;
				}
			}
		}
		// else: out of range, or 0xFFFF for a resource in another package.
	}
}

// Handles the children of the Res\xCC chunk: RsNm, the name blob, and RsRq, the
// table of 24-byte records {hash, nameOffset, kind, field3, field4, field5}. See
// docs/formats/frontend-menu-re.md.
static void parse_res_child(const u8* buf, size_t pstart, size_t pend, const u8* tag, FngParseState* st) {
	static const u8 TAG_RsNm[4] = {'R', 's', 'N', 'm'};
	static const u8 TAG_RsRq[4] = {'R', 's', 'R', 'q'};
	if (memcmp(tag, TAG_RsNm, 4) == 0) {
		st->nameBlob = buf + pstart;
		st->nameBlobLen = pend - pstart;
		return;
	}
	if (memcmp(tag, TAG_RsRq, 4) != 0)
		return;
	size_t n = pend - pstart;
	if (n < 4)
		return;
	u32 count = read_u32(buf, pstart);
	for (u32 i = 0; i < count && st->recordCount < FNG_MAX_RES_RECORDS; i++) {
		size_t roff = pstart + 4 + (size_t)i * 24;
		if (roff + 24 > pend)
			break;
		st->records[st->recordCount].nameOffset = read_u32(buf, roff + 4);
		st->recordCount++;
	}
}

// Reads one Scrp (animation script) chunk, the same [Tag:2][Length:2][Payload]
// records as ObjD (retail FEPackageReader::ReadScriptTags, 0x8013c44c). The port
// doesn't run scripts; this only collects three things:
//   - which members the tracks drive (scriptTrackMask);
//   - whether INIT leads to the object being hidden (initHides);
//   - the Color track of a looping INIT, as on the loading screens' dots.
//
//   Sh  opens a script: {hash, length ms, flags, track count}. Flags & 3 == 1
//       means it loops. INIT plays from the moment the package is up.
//   FI  opens a track: {u8 param type, param size, interp type, interp action,
//       u32 length}. It drives the member at the running offset, which then
//       advances by param size / 4.
//   To  overrides that offset with its first byte.
//   Sc  names the script to run after this one.
//   Kd  key rows of {u32 time, values}. The first row, stamped 0xFFFFFFFF, is the
//       base; the others hold deltas from it.
//
// Only linear color tracks (interp 1 or 3) with two keys or more are kept.
static void parse_scrp(const u8* payload, size_t n, FngParseState* st) {
	if (st->curWidget < 0)
		return;
	FngWidget* w = &st->screen->widgets[st->curWidget];
	int running = 0, track = -1;
	u32 shHash = 0, shLen = 0, shFlags = 0;
	u8 fiType = 0, fiSize = 0, fiInterp = 0, fiAction = 0;
	u32 fiLen = 0;
	size_t off = 0;
	while (off + 4 <= n) {
		const u8* tag = payload + off;
		u16 length = read_u16(payload, off + 2);
		off += 4;
		if (off + length > n)
			break;
		const u8* data = payload + off;
		off += length;
		if (tag2_is(tag, "Sh") || tag2_is(tag, "FI")) {
			if (track >= 0 && track < 32)
				w->scriptTrackMask |= 1u << track;
			track = -1;
			if (tag2_is(tag, "Sh")) {
				running = 0;
				if (length >= 12) {
					shHash = read_u32(data, 0);
					shLen = read_u32(data, 4);
					shFlags = read_u32(data, 8);
				}
			} else {
				track = running;
				if (length >= 2)
					running += data[1] >> 2;
				if (length >= 8) {
					fiType = data[0];
					fiSize = data[1];
					fiInterp = data[2];
					fiAction = data[3];
					fiLen = read_u32(data, 4);
				}
			}
		} else if (tag2_is(tag, "To") && track >= 0 && length >= 1) {
			track = data[0];
		} else if (tag2_is(tag, "Sc") && shHash == FNG_SCRIPT_INIT && length >= 4 &&
				read_u32(data, 0) == FNG_SCRIPT_HIDE) {
			st->initChainsHide[st->curWidget] = 1;
		} else if (tag2_is(tag, "Kd") && shHash == FNG_SCRIPT_HIDE && track == 0 &&
				fiType == 6 && fiSize == 16 && length >= 20) {
			// Base row {time, B, G, R, A}: does HIDE take alpha to 0?
			if (read_u32(data, 16) == 0)
				st->hideClearsAlpha[st->curWidget] = 1;
		} else if (tag2_is(tag, "Kd") && track == 0 && fiType == 6 && fiSize == 16 &&
				shHash == 0x1744B3u && (shFlags & 3) == 1 && shLen > 0 && shLen <= 0xFFFF &&
				fiLen <= 0xFFFF && (fiInterp == 1 || fiInterp == 3) && w->loopColorKeys == 0) {
			// Looping INIT color track: rows of {time, B, G, R, A}.
			FngScreen* s = st->screen;
			const int keys = length / 20 - 1;
			if (keys >= 2 && keys <= 255 && s->colorKeyCount + keys <= FNG_MAX_COLOR_KEYS) {
				for (int c = 0; c < 4; c++) {
					const u32 v = read_u32(data, 4 + 4 * c);
					w->loopColorBase[c] = (u8)(v > 255 ? 255 : v);
				}
				w->loopColorFirst = (u8)s->colorKeyCount;
				w->loopColorKeys = (u8)keys;
				w->loopColorAction = fiAction & 0x7f;
				w->loopColorMs = (u16)shLen;
				w->loopColorTrackMs = (u16)fiLen;
				for (int k = 0; k < keys; k++) {
					FngColorKey* key = &s->colorKeys[s->colorKeyCount++];
					const size_t row = 20 * (size_t)(k + 1);
					key->t = (s32)read_u32(data, row);
					for (int c = 0; c < 4; c++)
						key->d[c] = (s16)(s32)read_u32(data, row + 4 + 4 * c);
				}
			}
		}
	}
	if (track >= 0 && track < 32)
		w->scriptTrackMask |= 1u << track;
}

static void walk(const u8* buf, size_t start, size_t end, FngParseState* st);

// Dispatches one chunk: descends into containers, parses the ones we need.
static void walk_child(const u8* buf, size_t pstart, size_t pend, const u8* tag, FngParseState* st) {
	static const u8 TAG_FEn[4] = {'F', 'E', 'n', 0xE7};
	static const u8 TAG_ObjCC[4] = {'O', 'b', 'j', 0xCC};
	static const u8 TAG_FObEA[4] = {'F', 'O', 'b', 0xEA};
	static const u8 TAG_ResCC[4] = {'R', 'e', 's', 0xCC};
	static const u8 TAG_ObjD[4] = {'O', 'b', 'j', 'D'};
	static const u8 TAG_Scrp[4] = {'S', 'c', 'r', 'p'};

	if (memcmp(tag, TAG_ResCC, 4) == 0) {
		walk_chunks(buf, pstart, pend, st, parse_res_child);
	} else if (memcmp(tag, TAG_FEn, 4) == 0 || memcmp(tag, TAG_ObjCC, 4) == 0 || memcmp(tag, TAG_FObEA, 4) == 0) {
		walk(buf, pstart, pend, st);
	} else if (memcmp(tag, TAG_ObjD, 4) == 0) {
		parse_objd(buf + pstart, pend - pstart, st);
	} else if (memcmp(tag, TAG_Scrp, 4) == 0) {
		parse_scrp(buf + pstart, pend - pstart, st);
	} else if (memcmp(tag, "MsgR", 4) == 0 && st->curWidget >= 0) {
		// Only whether the object has one; the responses themselves are not read.
		st->screen->widgets[st->curWidget].hasMsgResp = true;
	}
	// PkHd/TypS/PkgR/Targ/LibL/LibR aren't needed for drawing.
}

static void walk(const u8* buf, size_t start, size_t end, FngParseState* st) {
	walk_chunks(buf, start, end, st, walk_child);
}

// Links each widget to its parent. Done after the whole file is parsed, because
// a widget can name a parent that is declared later.
static void resolve_parents(FngScreen* screen) {
	for (int i = 0; i < screen->widgetCount; i++) {
		FngWidget* w = &screen->widgets[i];
		if (!w->hasParentGuid)
			continue;
		for (int j = 0; j < screen->widgetCount; j++) {
			if (j == i)
				continue;
			if (screen->widgets[j].hasGuid && screen->widgets[j].guid == w->parentGuid) {
				w->parentIndex = j;
				break;
			}
		}
	}
}

bool fng_parse(const u8* buf, size_t len, FngScreen* out) {
	memset(out, 0, sizeof(*out));
	if (len < 4 || memcmp(buf, "FEn\xE7", 4) != 0)
		return false;

	FngParseState st = {0};
	st.screen = out;
	st.curWidget = -1;
	walk(buf, 0, len, &st);
	resolve_parents(out);
	for (int i = 0; i < out->widgetCount; i++)
		out->widgets[i].initHides = st.initChainsHide[i] && st.hideClearsAlpha[i];
	return true;
}

// Plays a looping INIT color track kept by parse_scrp() (retail FEInterpLinear,
// Speed.elf 0x80140318). Time wraps at the script's length, and deltas are
// lerped between keys. Outside the keys the track's interp action decides:
//   - 0 holds the end key;
//   - 1 runs on from the last key to the first across the track's length;
//   - 2 runs the time back from the track's end.
bool fng_loop_color(const FngScreen* s, const FngWidget* w, u32 ms, u8 out[4]) {
	if (!w->loopColorKeys || !w->loopColorMs)
		return false;
	const FngColorKey* k = &s->colorKeys[w->loopColorFirst];
	const int n = w->loopColorKeys;
	const s32 len = w->loopColorTrackMs;
	s32 t = (s32)(ms % w->loopColorMs);
	if (w->loopColorAction == 2 && t > len)
		t = 2 * len - t;
	int j = 0;
	// j: the first key at or after t, else the last one.
	while (j < n - 1 && k[j].t < t)
		j++;
	const FngColorKey* a = &k[j];
	const FngColorKey* b = &k[j];
	float f = 0.0f;
	if (k[j].t < t) {
		if (w->loopColorAction == 1) {
			const float span = (float)(len - k[j].t + k[0].t);
			b = &k[0];
			f = span > 0.0f ? (float)(t - k[j].t) / span : 0.0f;
		}
	} else if (k[j].t > t) {
		if (j > 0) {
			a = &k[j - 1];
			f = (float)(t - a->t) / (float)(k[j].t - a->t);
		} else if (w->loopColorAction == 1) {
			a = &k[n - 1];
			const float span = (float)(len - a->t + k[0].t);
			f = span > 0.0f ? (float)(t + len - a->t) / span : 1.0f;
		}
	}
	for (int c = 0; c < 4; c++) {
		const float v = (float)w->loopColorBase[c] + (float)a->d[c] + (float)(b->d[c] - a->d[c]) * f;
		out[c] = (u8)(v < 0.0f ? 0 : v > 255.0f ? 255 : (int)v);
	}
	return true;
}
