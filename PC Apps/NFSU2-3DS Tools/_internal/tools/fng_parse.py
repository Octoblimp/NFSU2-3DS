#!/usr/bin/env python3
"""
Parses a real `.fng`/`FEPackage` screen file (as extracted by fng_extract.py)
into a structured JSON widget-tree dump.

Implements the on-disk format fully reverse-engineered from `Speed.elf`'s
`FEPackageReader` class -- see docs/formats/frontend-menu-re.md for the
decompile-derived spec this directly follows:

- Outer container: `[FourCC:4][Length(LE u32, payload-only):4][Payload]`
  chunks, siblings found by linear scan (payload_start + length).
  Root: `FEn\xE7` -> `PkHd` -> `TypS` -> (`RefP`? `LibR`?) -> `Res\xCC` ->
  `Obj\xCC` { `FOb\xEA` { `ObjD`, `Scrp`*, `MsgR`? } }* -> `PkgR` -> `Targ`.
- Inner `ObjD` interior: `[Tag:2][Length(LE u16):2][Payload]` records,
  walked linearly for the entry's byte range. `Ot` starts a new widget;
  `OP`/`PA`/`SA`/`On`/`Oh` are generic; `SH`/`SL`/`St`/`Sb`/`Sl`/`Sw`/`Sj`
  are String-type; `IF` is Image-type; `LD`/`SI`/`Lj`/`Cc`/`Cs`/`Lt`/`Lv`
  are CodeListBox-type.

Usage:
    python fng_parse.py <file.fng> [out.json]
    python fng_parse.py <file.fng>          # prints JSON to stdout
"""
import json
import struct
import sys

# FEObject type ids, as the Ot tag and the TypS chunk give them.
OBJ_TYPE_NAMES = {
    1: "Image", 2: "String", 4: "ListBox", 5: "Group", 6: "CodeListBox",
    9: "Image9", 10: "Image10",
}

# Outer chunk tags that are themselves containers of more outer chunks
# (walked recursively) rather than leaf payload blobs.
CONTAINER_TAGS = {b"FEn\xe7", b"Obj\xcc", b"FOb\xea"}


def u32(b, off):
    return struct.unpack_from("<I", b, off)[0]


def u16(b, off):
    return struct.unpack_from("<H", b, off)[0]


def cstr(b, off):
    end = b.find(b"\x00", off)
    if end == -1:
        end = len(b)
    return b[off:end].decode("latin1")


def parse_objd(payload):
    """Parses one ObjD entry's inner Tag/Len/Payload TLV stream."""
    widget = {"type": None, "typeName": None, "tags": {}}
    off = 0
    n = len(payload)
    while off + 4 <= n:
        tag = payload[off:off + 2].decode("latin1", "replace")
        length = u16(payload, off + 2)
        off += 4
        data = payload[off:off + length]
        off += length

        if tag == "Ot":
            t = u32(data, 0) if len(data) >= 4 else None
            widget["type"] = t
            widget["typeName"] = OBJ_TYPE_NAMES.get(t, f"Unknown({t})")
        elif tag == "OP" and len(data) >= 16:
            # ReadObjectTags writes field 0 to FEObject+0xc (a cross-package
            # GUID used by FindReferencedObject) and field 1 to +0x10 (shared
            # with the Oh tag). Neither is a position: that and the size come
            # from the SA tag below.
            widget["guid"] = u32(data, 0)
            widget["objHashField"] = u32(data, 4)
            widget["flags"] = u32(data, 8)
            # FEObject+0x22: index into this package's Res\xCC/RsRq resource table,
            # or 0xFFFF for a cross-package reference, which retail resolves through
            # FindReferencedObject. parse_fng() turns it into a name and hash once
            # the whole file has been read.
            widget["resourceIndex"] = u16(data, 12)
        elif tag == "On":
            widget["name"] = cstr(data, 0)
        elif tag == "SH" and len(data) >= 4:
            widget["stringHash"] = u32(data, 0)
        elif tag == "SL":
            widget["literalLabel"] = cstr(data, 0)
        elif tag == "If" and len(data) >= 4:
            # The tag is mixed case ("If"). ProcessImageTag writes it to the live
            # FEImage at +0x5c, which is NOT the +0x24 field FEngGetTextureHash and
            # FEngSetTextureHash use.
            widget["textureHash"] = u32(data, 0)
        elif tag == "Oh" and len(data) >= 4:
            # NOT a texture hash, although Image widgets carry it: ReadObjectTags
            # writes it to FEObject+0x10, the same place as OP's second field. What
            # it means is still unclear.
            widget["objHash"] = u32(data, 0)
        elif tag == "SA":
            # Copied verbatim into the FEObject's per-instance "track data" buffer.
            # GetDataOffset__8FEObject18FEKeyTrack_Indices gives each track's offset
            # in it: Position (Vector3) at +0x1c, Rotation (quaternion) at +0x28,
            # Size (Vector3) at +0x38 (docs/formats/frontend-menu-re.md).
            widget["tags"].setdefault(tag, []).append(data.hex())
            if len(data) >= 0x28:
                widget["posX"], widget["posDepth"], widget["posZ"] = struct.unpack_from("<3f", data, 0x1c)
            if len(data) >= 0x38:
                widget["rotation"] = struct.unpack_from("<4f", data, 0x28)
            if len(data) >= 0x44:
                sizeW, sizeH, _ = struct.unpack_from("<3f", data, 0x38)
                widget["sizeW"], widget["sizeH"] = sizeW, sizeH
        else:
            # Not decoded (PA, St, Sb, Sl, Sw, Sj, LD, SI, Lj, Cc, Cs, Lt, Lv...):
            # keep the raw bytes as hex so nothing is silently dropped.
            widget["tags"].setdefault(tag, []).append(data.hex())
    return widget


def parse_chunks(buf, start, end):
    """Yields (tag, length, payload_start, payload_end) for each sibling
    chunk in buf[start:end], per the outer FourCC+length format."""
    off = start
    while off + 8 <= end:
        tag = bytes(buf[off:off + 4])
        length = u32(buf, off + 4)
        pstart = off + 8
        pend = pstart + length
        if pend > end or length < 0:
            break
        yield tag, length, pstart, pend
        off = pend


def walk(buf, start, end, node):
    """Fills `node` from the chunks in buf[start:end], recursing into containers."""
    for tag, length, pstart, pend in parse_chunks(buf, start, end):
        tag_str = tag.decode("latin1")
        if tag == b"PkHd":
            node["header"] = parse_pkhd(buf, pstart, pend)
        elif tag == b"TypS":
            node["typeSizes"] = parse_typs(buf, pstart, pend)
        elif tag == b"Res\xcc":
            node["resources"] = parse_res(buf, pstart, pend)
        elif tag in CONTAINER_TAGS:
            child = {}
            walk(buf, pstart, pend, child)
            node.setdefault("_containers", []).append({"tag": tag_str, **child})
        elif tag == b"ObjD":
            node["widget"] = parse_objd(buf[pstart:pend])
        elif tag == b"Scrp":
            node.setdefault("scripts", []).append(buf[pstart:pend].hex())
        elif tag == b"MsgR":
            node["messageResponses"] = buf[pstart:pend].hex()
        else:
            node.setdefault("_other", []).append(
                {"tag": tag_str, "length": length}
            )


def parse_pkhd(buf, start, end):
    # A fixed 24-byte header (+0 version stamp 0x00020000, +4/+8/+12 not yet
    # understood, +16 name length and +20 filename length, both with the NUL),
    # then the two C strings back to back.
    hdr = {}
    if end - start >= 24:
        hdr["version"] = u32(buf, start + 0)
        hdr["field_4"] = u32(buf, start + 4)
        hdr["field_8"] = u32(buf, start + 8)
        hdr["field_12"] = u32(buf, start + 12)
    name_off = start + 24
    hdr["name"] = cstr(buf, name_off)
    filename_off = name_off + len(hdr["name"]) + 1
    hdr["filename"] = cstr(buf, filename_off)
    return hdr


def parse_typs(buf, start, end):
    """The TypS chunk: {object type, size} pairs."""
    entries = []
    off = start
    while off + 8 <= end:
        obj_type = u32(buf, off)
        size = u32(buf, off + 4)
        entries.append({"type": obj_type, "typeName": OBJ_TYPE_NAMES.get(obj_type, f"Unknown({obj_type})"), "size": size})
        off += 8
    return entries


def parse_res(buf, start, end):
    """Parses the Res\\xCC chunk: the RsNm blob of NUL-separated resource names,
    then the RsRq table, [count:u32] and `count` 24-byte records
    {hash:u32, nameOffset:u32, kind:u32, field3:u32, field4:u32, field5:u32}.
    nameOffset is a byte offset into the RsNm blob, not a string index. field4
    and field5 (which ResourceConnector copies to FEObject+0x24/+0x28) are 0 on
    disk and look to be filled in at runtime. `hash` is a precomputed hash of
    the name in a package-local hash space: see resource_texture_hash() for the
    one textures are found by.
    """
    name_blob = b""
    records = []
    for tag, length, pstart, pend in parse_chunks(buf, start, end):
        if tag == b"RsNm":
            name_blob = buf[pstart:pend]
        elif tag == b"RsRq":
            rq = buf[pstart:pend]
            if len(rq) >= 4:
                count = u32(rq, 0)
                for i in range(count):
                    roff = 4 + i * 24
                    if roff + 24 > len(rq):
                        break
                    h, name_off, kind, f3, f4, f5 = struct.unpack_from("<6I", rq, roff)
                    records.append({
                        "index": i,
                        "hash": h,
                        "nameOffset": name_off,
                        "name": cstr(name_blob, name_off) if name_off < len(name_blob) else None,
                        "kind": kind,
                        "field3": f3,
                        "field4": f4,
                        "field5": f5,
                    })

    # Flat name list, for callers that only want the names.
    parts = name_blob.split(b"\x00")
    names = [p.decode("latin1", "replace") for p in parts if p]

    return {"names": names, "records": records}


def b_string_hash(s):
    """djb2-style hash used by bStringHash__FPCc (Speed.elf @ 8005dbe0)."""
    h = 0xFFFFFFFF
    for ch in s.encode("latin1"):
        h = (ch + h * 0x21) & 0xFFFFFFFF
    return h


def resource_texture_hash(name):
    """The hash a resource's texture is looked up by at runtime (LoadResources,
    Speed.elf 0x8014d644): the base name without directory or extension,
    upper-cased, through bStringHash. NOT the RsRq record's own `hash`, which is
    in a different, package-local hash space. "U2_Menu_Box.tga" gives
    0xa67c3fe2, GLOBALB.BUN's hash for "U2_MENU_BOX".
    """
    base = name.replace("\\", "/").rsplit("/", 1)[-1]
    if "." in base:
        base = base.rsplit(".", 1)[0]
    base = "".join(c.upper() if "a" <= c <= "z" else c for c in base)
    return b_string_hash(base)


def resolve_resource_indices(node, table):
    """Turns every widget's resourceIndex into a resourceRef, and the texture hash
    where the resource has a name."""
    if table is None:
        return
    records = table.get("records", [])
    widget = node.get("widget")
    if widget is not None and "resourceIndex" in widget:
        idx = widget["resourceIndex"]
        if idx == 0xFFFF:
            widget["resourceRef"] = "cross-package (0xFFFF sentinel, resolved via FindReferencedObject)"
        elif idx < len(records):
            rec = records[idx]
            widget["resourceRef"] = {"hash": rec["hash"], "name": rec["name"], "kind": rec["kind"]}
            if rec["name"]:
                widget["textureHashResolved"] = resource_texture_hash(rec["name"])
        else:
            widget["resourceRef"] = f"out of range (index {idx}, table has {len(records)} records)"
    for c in node.get("_containers", []):
        resolve_resource_indices(c, table)


def collect_widgets(node, out):
    """Flattens the widget tree into `out`, in file order."""
    if "widget" in node:
        out.append(node["widget"])
    for c in node.get("_containers", []):
        collect_widgets(c, out)


def parse_fng(path):
    """Parses one .fng file into the dictionary main() dumps as JSON."""
    with open(path, "rb") as f:
        buf = f.read()

    if buf[0:4] != b"FEn\xe7":
        raise ValueError(f"{path}: missing FEn\\xE7 magic, got {buf[0:4]!r}")

    root = {}
    walk(buf, 0, len(buf), root)

    # The whole file is one outer FEn\xE7 container chunk; unwrap it so
    # header/typeSizes/resources/widgets are exposed directly rather than
    # nested under root["_containers"][0].
    fen = root["_containers"][0]

    resolve_resource_indices(fen, fen.get("resources"))

    widgets = []
    collect_widgets(fen, widgets)

    return {
        "file": path,
        "header": fen.get("header"),
        "typeSizes": fen.get("typeSizes"),
        "resources": fen.get("resources"),
        "widgetCount": len(widgets),
        "widgets": widgets,
    }


def main():
    if len(sys.argv) not in (2, 3):
        print(__doc__)
        sys.exit(1)

    result = parse_fng(sys.argv[1])
    text = json.dumps(result, indent=2)

    if len(sys.argv) == 3:
        with open(sys.argv[2], "w") as f:
            f.write(text)
        print(f"wrote {sys.argv[2]} ({result['widgetCount']} widgets)")
    else:
        print(text)


if __name__ == "__main__":
    main()
