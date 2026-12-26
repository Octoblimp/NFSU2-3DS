#pragma once
#include <3ds.h>

// Decoder for EA Black Box's "JDLZ" compression, a C port of tools/jdlz.py (its docstring
// has the header layout and the reference implementations). The game packs its .fng
// screens with it, among other things; FrontB.lzc is one big block holding a block for
// each screen, back to back (docs/formats/frontend-menu-re.md).

// Reads and checks the 16-byte header at data[offset]. *compressedLen includes the header,
// as on disk; *uncompressedLen is the payload's size. False if there is no room for a
// header or the magic or version don't match.
bool jdlz_read_header(const u8* data, size_t dataLen, size_t offset,
                       u32* uncompressedLen, u32* compressedLen);

// Decompresses the block at data[offset] into a malloc'd *outBuf of *outLen bytes, which
// the caller frees. *consumed is the block's compressed length, to step to the next block
// of a stream. False on a bad header, a block that runs past dataLen or bad data.
bool jdlz_decompress(const u8* data, size_t dataLen, size_t offset,
                      u8** outBuf, u32* outLen, u32* consumed);

// Decompresses only the front of the block, at most `outCap` bytes into the caller's
// buffer, and returns how many it produced (0 on a bad header). A bundle scan uses it to
// read a .fng's magic and name, which sit in the first bytes, without unpacking every
// screen it passes.
u32 jdlz_decompress_prefix(const u8* data, size_t dataLen, size_t offset,
                            u8* out, u32 outCap);
