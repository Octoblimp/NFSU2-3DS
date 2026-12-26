// The build's own date and time, for the log's first lines, so a log always
// says which build wrote it. tools/build_cia.ps1 touches this file before every
// make to force a recompile; __DATE__ in any other file only changes when that
// file does.

#include "buildstamp.h"

const char g_buildStamp[] = __DATE__ " " __TIME__;
