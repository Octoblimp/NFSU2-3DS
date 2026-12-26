// The audio mixer: music and speech streams, movie sound, UI and world effects,
// and the engine synth's packets, all through the 3DS DSP (libctru's ndsp).
//
// Music is stored as Nintendo DSPADPCM (.dspm, written by tools/src/dspenc.c). A
// streaming thread reads it off the SD card and expands it to PCM16, so the
// render thread never stalls on I/O; the DSP resamples and mixes. The effects
// stay DSPADPCM and the DSP expands them.
//
// The buses are the real game's, named after its mixer volume settings
// (SPEED2.EXE ~0x393FC8-0x394028). A voice's final gain is
// voiceGain * busGain * masterGain.
//
// NDSP channel budget (24 total):
//   0        cutscene / boot-movie stereo PCM16 (the pre-existing video path)
//   1        music stream A  (stereo PCM16; 2 is spare)
//   3        music stream B  (for crossfades and FE->IG handoff; 4 is spare)
//   5        character speech (mono, so the second of its pair is never opened)
//   6,7      packet voices: the player engine's Ginsu synth (ginsu.h)
//   8..23    one-shot SFX voices
#pragma once

#include <3ds.h>
#include <stdbool.h>
#include <stdint.h>

// Mixer buses. Order is ours; the names are the game's own setting keys.
typedef enum {
	AUDIO_BUS_MASTER = 0, // AOMasterVol     -- scales every other bus
	AUDIO_BUS_FE_MUSIC,   // AOFEMusicVol    -- frontend / menu music
	AUDIO_BUS_IG_MUSIC,   // AOIGMusicVol    -- in-race music
	AUDIO_BUS_SFX,        // AOSFXMasterVol  -- UI clicks, world one-shots
	AUDIO_BUS_ENGINE,     // AOEngineVol
	AUDIO_BUS_TIRE,       // AOTireVol
	AUDIO_BUS_SPEECH,     // AOSpeechVol
	// For voices whose gain the mix map (mixmap.h) computed: it already carries
	// the master and per-kind sliders, so this bus applies neither.
	AUDIO_BUS_MIXMAP,
	AUDIO_BUS_COUNT
} AudioBus;

// A streaming music slot. Two exist so one can fade in while the other fades
// out (the frontend does this when a race starts).
typedef enum {
	AUDIO_MUSIC_A = 0,
	AUDIO_MUSIC_B,
	// Character speech (speech.h). A line is a ten-second stream rather than a
	// one-shot, and has a slot of its own so that starting one never disturbs
	// the music handoff. Mono. Retail gives speech its own bus too
	// (SpeechModule::GenStreamVol, Speed.elf 0x800899C4).
	AUDIO_MUSIC_SPEECH,
	AUDIO_MUSIC_SLOTS
} AudioMusicSlot;

// Brings up ndsp and the streaming thread. Safe to call when the DSP firmware
// is unavailable: it returns false, and every other entry point in this header
// then becomes a no-op that reports "not playing", so callers need no guards.
bool audioInit(void);
void audioExit(void);

// True when the DSP came up and audio is actually available.
bool audioAvailable(void);

// Bus gains, 0.0 .. 1.0. Applied to already-playing voices immediately.
void  audioSetBusVolume(AudioBus bus, float gain);
float audioGetBusVolume(AudioBus bus);

// The Audio Mode option: the DSP's output folded to mono, or left stereo.
void audioSetMono(bool mono);

// ---------------------------------------------------------------- music

// Starts streaming a .dspm file into `slot` on `bus`. Any stream already in
// that slot is stopped first. `loop` restarts from the file's loop points (or
// from the beginning when it carries none).
//
// It only asks: the streaming thread opens the file and primes the buffers a few
// tens of ms later, so the caller's frame never waits on the card. Until then
// the slot counts as playing (audioMusicIsPlaying), and a gain, fade or pause
// set on it holds for the stream when it starts. A file that turns out missing
// or malformed leaves the slot finished with audioMusicFailed() true. Returns
// false only when nothing could be asked: no DSP, a bad slot, an empty or
// over-long path.
bool audioMusicPlay(AudioMusicSlot slot, const char* path, AudioBus bus, bool loop);
// True while the slot's start is still being opened.
bool audioMusicStarting(AudioMusicSlot slot);
// True when the slot's last start found no file, or a bad one.
bool audioMusicFailed(AudioMusicSlot slot);
// Debug: the steps of the slot's last start in ms, or why it failed.
const char* audioMusicStartBreakdown(AudioMusicSlot slot);
void audioMusicStop(AudioMusicSlot slot);
bool audioMusicIsPlaying(AudioMusicSlot slot);

// Holds `slot` where it is, or lets it carry on from there; the pause menu does
// this to the music. A new audioMusicPlay() on the slot, or a stop, starts it
// unpaused again (retail's PATH_pause, EAXS_PFController::SetGameState,
// 0x80085D5C).
void audioMusicPause(AudioMusicSlot slot, bool paused);
bool audioMusicIsPaused(AudioMusicSlot slot);

// Per-slot gain on top of the bus gain, for fades. 0.0 .. 1.0.
void  audioMusicSetGain(AudioMusicSlot slot, float gain);
float audioMusicGetGain(AudioMusicSlot slot);

// Fades `slot` to `target` over `seconds`, driven by the streaming thread.
void audioMusicFadeTo(AudioMusicSlot slot, float target, float seconds);

// Dialogue ducking: where the music buses sit, 0.0 .. 1.0, while a line plays on
// AUDIO_MUSIC_SPEECH. The mixer drives it by itself, so starting a line is all
// anyone has to do and a line cut short never leaves the music quiet. It rides
// on top of the bus gain, so the player's Music Volume setting still holds.
void  audioSetMusicDuckLevel(float gain);

// The factor the music is currently scaled by: 1.0 when nothing is speaking.
float audioMusicDuck(void);

// The in-game music's level from the world's mix map (SFXObj_Music's output).
// It has the sliders and retail's own speech duck in it, so while it is set it
// replaces AUDIO_BUS_IG_MUSIC's bus gain and the duck above. Below 0 hands the
// music back to the bus: no world, no map (retail EAXS_UpdateMusic, Speed.elf
// 0x80086570).
void audioSetMusicMapGain(float gain);

// Playback position and length in seconds. Both return 0 when idle.
float audioMusicPosition(AudioMusicSlot slot);
float audioMusicDuration(AudioMusicSlot slot);

// True once a non-looping stream has played out, or failed to start. EA Trax
// moves to the next track on this.
bool audioMusicFinished(AudioMusicSlot slot);

// ---------------------------------------------------------------- cutscenes

// The movie voice is NDSP channel 0; the video path owns the PCM it plays. This
// silences the channel and drops anything still queued on it.
//
// Call it BEFORE freeing that PCM: a queued waveBuf keeps the DSP reading it.
#define AUDIO_CH_CUTSCENE 0
void audioCutsceneStop(void);

// Sets the movie voice up for a clip of `channels` (1 or 2) PCM16 at `rate`, at
// the AUDIO_BUS_SPEECH gain, since retail's movies follow the master and
// "Speech & Movie" volumes (RCMP_Manager::SetMovieCategoryVolume, GameCube
// 0x80119B44). audioSetBusVolume keeps it current while a movie plays.
// PORT: the per-movie volume (GetMovieVolume 0x8014D288) is not read; every
// movie plays at full level.
void audioCutsceneStart(uint32_t rate, int channels);
// Queues one buffer of the clip; the buffer must stay valid until it is done.
void audioCutsceneQueue(ndspWaveBuf* wb);
// Whether the movie voice is still sounding.
bool audioCutscenePlaying(void);

// ---------------------------------------------------------------- sfx

// Fire-and-forget PCM16 one-shot from a RIFF/WAVE file, mixed on the DSP.
// Returns the NDSP channel used, or -1 if no voice was free. `pan` is -1.0
// (hard left) .. 1.0 (hard right).
int  audioSfxPlay(const char* path, AudioBus bus, float gain, float pan);
void audioSfxStopAll(void);

// ------------------------------------------------- frontend sound banks
//
// Retail's two sets of menu sounds, both built by tools/fesfx_build.py. Which
// one a menu sound is in follows EAXSound::PlayUISoundFX (0x8007AC9C):
//   - AUDIO_FEBANK_COMMON, audio/FESFX.BIN: the menu clicks and scrolls
//     (FE_COMMON_MB.abk; eMenuSoundTriggers 0..0x16);
//   - AUDIO_FEBANK_FRONTEND, audio/FEMB.BIN: the sounds of the garage, the shops
//     and the customiser (FE_MB.abk; 0x17..0x5D).
// Every clip is held in linear memory, so a sound costs no file I/O.
//
// Both files are optional on the card. Without one its load returns false, its
// count is 0, and audioSfxBankPlay() on it is a no-op: those sounds stay silent.
typedef enum {
	AUDIO_FEBANK_COMMON,
	AUDIO_FEBANK_FRONTEND,
	AUDIO_FEBANK_COUNT
} AudioFeBank;

bool audioSfxBankLoad(AudioFeBank bank, const char* path);
void audioSfxBankFree(AudioFeBank bank);
int  audioSfxBankCount(AudioFeBank bank);
int  audioSfxBankPlay(AudioFeBank bank, int index, AudioBus bus, float gain, float pan);

// ------------------------------------------------------ packet voices
//
// NDSP channels 6 and 7: mono PCM16 voices fed one packet at a time, which the
// Ginsu engine synth plays through (SND's packet player, SNDPKTPLAY). `fill` runs
// on the packet thread whenever a packet has played: it writes the next one (at
// most `capacity` samples) and returns its length, and must not call back into
// this API. Start queues silent packets of `silentLen` first. The mix is
// gain * pan per side on `bus`, as an AEMS voice's.
#define AUDIO_PACKET_VOICES 2
typedef int (*AudioPacketFill)(void* user, int16_t* out);
bool audioPacketStart(int voice, uint32_t rate, int capacity, int silentLen,
                      AudioPacketFill fill, void* user);
void audioPacketStop(int voice);
void audioPacketSetRate(int voice, float rate);
void audioPacketSetMix(int voice, int bus, float gain, float panLeft, float panRight);
// The voice's low-pass cutoff in Hz; anything from 16 kHz up leaves it open
// (retail SNDCTRL_lowpass).
void audioPacketSetLowpass(int voice, float hz);
void audioPacketPause(int voice, bool paused);

// Debug: what NDSP channel `ch` is doing (rate, front mix, position), read
// back from NDSP itself. 0 and nothing written when the channel is silent.
int  audioDebugChannel(int ch, char* out, size_t n);

// Debug: the output stage since the last call: the loudest summed front gain,
// the lowest master volume, fades running, and starts refused for want of a
// channel.
int  audioDebugMix(char* out, size_t n);

// Debug: the DSP's side since the last call: frames run and dropped, the frame
// callback's longest run and longest gap, the packet thread's slowest answer to
// a wake, and the fewest packets an engine voice had left when refilled (0 = it
// ran dry).
int  audioDebugDsp(char* out, size_t n);

// Reclaims finished effect voices and gives channels back to loops that can be
// heard again. Call once a frame. Streaming and fades have their own thread.
void audioUpdate(void);
