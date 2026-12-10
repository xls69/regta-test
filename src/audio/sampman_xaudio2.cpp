#include "common.h"
#ifdef AUDIO_XAUDIO2

// The Xbox 360's sound: XAudio2 behind the sampman seam, in place of sampman_oal.cpp, whose
// OpenAL calls and C++11 threads do not reach the XDK. The bank and ped comment bookkeeping is
// sampman_oal.cpp's. What differs:
// - the PC data is little-endian and XAudio2 does not swap: 16-bit PCM has to be big-endian
//   before it is submitted (XDK: "Audio Data and Endianness"), and so does sfx.SDT's table;
// - a voice plays the sample memory in place, where OpenAL copied it into a buffer, so a slot
//   that gets reloaded stops the channels still reading it first;
// - OpenAL's inverse-distance-clamped attenuation and its left/right panning are worked out here
//   and set as the voice's volume and output matrix.
// Streams (radio, cutscene and mission audio) are opened and decoded on threads of their own, which
// keep about a second queued: WAV (PCM16 and IMA ADPCM) here, MP3 and the radio's .adf (MP3 with
// every byte XORed with 0x22) with minimp3, since vendor/mpg123 is prebuilt binaries only.

#include <time.h>
#include <xaudio2.h>
#include <xaudio2fx.h>

#include "sampman.h"
#include "AudioManager.h"
#include "MusicManager.h"
#include "Timer.h"

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_SIMD		// no SSE or NEON on the 360
#define MINIMP3_NO_STDIO	// its file mapping wants windows.h; files come through the callbacks
#include "../../vendor/minimp3/minimp3_ex.h"

cSampleManager SampleManager;
bool8 _bSampmanInitialised = FALSE;

uint32 BankStartOffset[MAX_SFX_BANKS];
uint32 nNumMP3s;

// The MP3 player station: the player's own files in game:\mp3, found the way sampman_oal.cpp finds
// them in the PC game's MP3 folder. Their lengths laid end to end are the station's length, so a radio
// position picks a file and a place in it. Shortcuts (.lnk) are a Windows thing and are not followed.
#define MP3_DIRECTORY "game:\\mp3\\"
struct tMP3Entry
{
	char aFilename[MAX_PATH];
	uint32 nTrackLength;	// ms
	uint32 nTrackStreamPos;	// ms into the station where the file starts
};
static tMP3Entry *aMP3Entries;
static uint32 _CurMP3Index;
static int32 _CurMP3Pos;
static bool8 _bIsMp3Active;
static void _InitMP3Station(void);
static int32 nSpeakerConfig;	// the menu's speaker setup, see SetSpeakerConfig

char SampleBankDescFilename[] = "audio/sfx.SDT";
char SampleBankDataFilename[] = "audio/sfx.RAW";

static FILE *fpSampleDataHandle;
#ifdef _XBOX
static void StopAudioLoadThread(void);	// defined next to LoadPedComment, which is what it serves
#endif
static int8 gBankLoaded[MAX_SFX_BANKS];
static int32 nSampleBankDiscStartOffset[MAX_SFX_BANKS];
static int32 nSampleBankSize[MAX_SFX_BANKS];
static uintptr nSampleBankMemoryStartAddress[MAX_SFX_BANKS];
static int32 nPedSlotSfx[MAX_PEDSFX];
static uint8 nCurrentPedSlot;
#ifdef FIX_BUGS
static uint32 gPlayerTalkSfx = UINT32_MAX;
static void *gPlayerTalkData;
static uint32 gPlayerTalkDataSize;
#endif
static uint8 nChannelVolume[NUM_CHANNELS];

// Every voice is declared 16-bit mono at this rate and pitched to the sample's own rate with its
// frequency ratio, so one voice can play any sample without SetSourceSampleRate, which needs an
// empty queue that a just-flushed voice may not have yet.
#define VOICE_RATE 44100
#define MAX_FREQ_RATIO 4.0f

struct tXChannel
{
	IXAudio2SourceVoice *voice;
	uint8 *data;
	uint32 size;		// bytes
	uint32 baseFreq;
	int32 loopStart, loopEnd;	// sample frames; loopEnd -1 is the end
	bool loop;
	bool playing;
	bool is3D;
	uint8 pan;		// 2D only, 0..127
	float gain;		// the channel volume, 0..1
	float pos[3];		// relative to the listener, X already flipped the way OpenAL got it
	float minDist, maxDist;
	bool reverb;		// SetChannelReverbFlag's last word, for UpdateReverb to follow the room
};

static IXAudio2 *pXAudio2;
static IXAudio2MasteringVoice *pMasteringVoice;
// The reverb every sound effect can be sent to, as much of it as UpdateReverb asks for. One submix
// with the XAudio2 reverb on it; each channel's send level is its own, so a sound indoors is wet
// while the one outside it stays dry. Streams have no send: radio and cutscenes are not in the room.
static IXAudio2SubmixVoice *pReverbVoice;
static float fRoomRolloff;	// the room's RoomRolloffFactor, for the sends (ApplySend)
static uint32 nOutputChannels, nOutputRate;

// The room the reverb puts around a sound, the way the original PC game ran it on EAX 3 hardware:
// the listener's environment slides from StartEAX3, a hard small space, towards FinishEAX3, a huge
// hall, by how enclosed the listener is, and the sends follow (UpdateReverb). The two settings are the
// original tables (sampman_oal.cpp and sampman_miles.cpp carry the same ones), cut down to the fields
// XAudio2's reverb has a place for, and the slide follows EAX3ListenerInterpolate: gains in mB and
// the diffusion and rolloff straight, sizes, times and ratios on a log scale.
struct EaxRoom
{
	float size, diffusion;
	float room, roomHF;			// mB
	float decayTime, decayHFRatio;		// s
	float reflections, reflectionsDelay;	// mB, s
	float reverb, reverbDelay;		// mB, s
	float hfReference, roomRolloff;		// Hz
};
static const EaxRoom StartEAX3  = { 1.7f,   0.8f, -1000.0f, -1000.0f,  4.42f, 0.14f,  429.0f, 0.014f, 1023.0f, 0.021f, 2727.1f, 0.00f };
static const EaxRoom FinishEAX3 = { 100.0f, 1.0f,     0.0f, -1000.0f, 20.0f,  1.39f, 1000.0f, 0.069f,  400.0f, 0.100f, 3530.8f, 6.70f };

static float
LerpStraight(float a, float b, float t)
{
	return a == b ? a : a*(1.0f - t) + b*t;
}

static float
LerpLog(float a, float b, float t, float bias = 0.0f)
{
	return a == b ? a : (float)exp(log(a + bias)*(1.0f - t) + log(b + bias)*t);
}

#ifndef MASTER
// The verbtest switch's tweaks: native reverb fields set on top of what the room converts to, by name,
// "=" for a value and "~" for an offset ("1,LowEQGain=2,ReverbGain~-6"). Calibration only.
#define REVERB_FIELD(name, type) { #name, offsetof(XAUDIO2FX_REVERB_PARAMETERS, name), type }
static const struct { const char *name; size_t offset; char type; } aReverbFields[] = {
	REVERB_FIELD(ReflectionsDelay, 'u'), REVERB_FIELD(ReverbDelay, 'b'), REVERB_FIELD(RearDelay, 'b'),
	REVERB_FIELD(PositionLeft, 'b'), REVERB_FIELD(PositionRight, 'b'),
	REVERB_FIELD(PositionMatrixLeft, 'b'), REVERB_FIELD(PositionMatrixRight, 'b'),
	REVERB_FIELD(EarlyDiffusion, 'b'), REVERB_FIELD(LateDiffusion, 'b'),
	REVERB_FIELD(LowEQGain, 'b'), REVERB_FIELD(LowEQCutoff, 'b'), REVERB_FIELD(HighEQGain, 'b'), REVERB_FIELD(HighEQCutoff, 'b'),
	REVERB_FIELD(RoomFilterFreq, 'f'), REVERB_FIELD(RoomFilterMain, 'f'), REVERB_FIELD(RoomFilterHF, 'f'),
	REVERB_FIELD(ReflectionsGain, 'f'), REVERB_FIELD(ReverbGain, 'f'), REVERB_FIELD(DecayTime, 'f'),
	REVERB_FIELD(Density, 'f'), REVERB_FIELD(RoomSize, 'f'),
};
#undef REVERB_FIELD
static struct { int field; bool offset; float value; } aReverbTweaks[8];
static int nReverbTweaks;
static float fReverbSendTweak = 1.0f;	// "Send~dB"
static float fReverbLowCutTweak = -1.0f, fReverbLowCutQTweak = -1.0f, fReverbCrossTweak = -1.0f;	// -1 is unset

static void
TweakReverb(XAUDIO2FX_REVERB_PARAMETERS &params)
{
	for(int i = 0; i < nReverbTweaks; i++){
		void *field = (char*)&params + aReverbFields[aReverbTweaks[i].field].offset;
		float v = aReverbTweaks[i].value;
		switch(aReverbFields[aReverbTweaks[i].field].type){
		case 'b': *(BYTE*)field = (BYTE)Clamp((aReverbTweaks[i].offset ? *(BYTE*)field : 0) + v, 0.0f, 255.0f); break;
		case 'u': *(UINT32*)field = (UINT32)Clamp((aReverbTweaks[i].offset ? *(UINT32*)field : 0) + v, 0.0f, 300.0f); break;
		case 'f': *(float*)field = (aReverbTweaks[i].offset ? *(float*)field : 0.0f) + v; break;
		}
	}
}
#endif

static void
SetReverbRoom(float t)
{
	if(pReverbVoice == nil)
		return;
	t = Clamp(t, 0.0f, 1.0f);
	const EaxRoom &a = StartEAX3, &b = FinishEAX3;
	float size = LerpLog(a.size, b.size, t);

	// Into I3DL2 terms the way oal_utils.cpp's EFX_Set maps the same listener onto OpenAL's reverb,
	// then into the effect's own parameters by the XDK's converter.
	XAUDIO2FX_REVERB_I3DL2_PARAMETERS i3dl2;
	i3dl2.WetDryMix = 100.0f;
	i3dl2.Room = (INT32)Clamp(LerpStraight(a.room, b.room, t), -10000.0f, 0.0f);
	i3dl2.RoomHF = (INT32)Clamp(LerpStraight(a.roomHF, b.roomHF, t), -10000.0f, 0.0f);
	i3dl2.RoomRolloffFactor = Clamp(LerpStraight(a.roomRolloff, b.roomRolloff, t), 0.0f, 10.0f);
	i3dl2.DecayTime = Clamp(LerpLog(a.decayTime, b.decayTime, t), 0.1f, 20.0f);
	// Both tables carry EAXLISTENERFLAGS_DECAYHFLIMIT: highs never outlast the room's own decay. The
	// XDK's converter reads a ratio over 1 as a longer decay instead (FinishEAX3's 1.39 turned 20 s
	// into 28), and the tail came out half as long again as OpenAL's EAX 3 path gives it.
	i3dl2.DecayHFRatio = Clamp(LerpLog(a.decayHFRatio, b.decayHFRatio, t), 0.1f, 1.0f);
	i3dl2.Reflections = (INT32)Clamp(LerpStraight(a.reflections, b.reflections, t), -10000.0f, 1000.0f);
	i3dl2.ReflectionsDelay = Clamp(LerpLog(a.reflectionsDelay, b.reflectionsDelay, t, 0.0001f), 0.0f, 0.3f);
	i3dl2.Reverb = (INT32)Clamp(LerpStraight(a.reverb, b.reverb, t), -10000.0f, 2000.0f);
	i3dl2.ReverbDelay = Clamp(LerpLog(a.reverbDelay, b.reverbDelay, t, 0.0001f), 0.0f, 0.1f);
	i3dl2.Diffusion = Clamp(LerpStraight(a.diffusion, b.diffusion, t), 0.0f, 1.0f) * 100.0f;
	i3dl2.Density = Clamp(size*size*size/16.0f, 0.0f, 1.0f) * 100.0f;
	i3dl2.HFReference = Clamp(LerpLog(a.hfReference, b.hfReference, t), 20.0f, 20000.0f);

	XAUDIO2FX_REVERB_PARAMETERS params;
	ReverbConvertI3DL2ToNative(&i3dl2, &params);	// which ignores RoomRolloffFactor: see ApplySend
	fRoomRolloff = i3dl2.RoomRolloffFactor;

	// What EAX 3 does that I3DL2 has no field for, fitted by measurement (P14, 2026-09-13): a pistol
	// shot through each build at rooms 0.25, 0.5, 0.75 and 1 (the verbtest switch), octave bands of the
	// tail from 1 to 5 s against the Linux build on OpenAL's EAX 3 path (EAX3_Set, every field of the
	// tables). 125 Hz to 2 kHz now agree within 3 dB at every room; 63 Hz is 8-16 dB quieter.
	// EchoTime/EchoDepth need nothing: the reference's tail has no 250 ms repeat at any room.
	// - RoomLF with LFReference, -1 dB below 250 Hz in the small room to -22 dB below 418 Hz in the far
	//   one: the effect has no low shelf (LowEQ shapes the decay, not the level), so a high-pass on the
	//   submix takes the lows off the wet signal, sliding up with the room. LowEQ shortens the lows'
	//   decay in the small room, where the lows outlasted the reference's.
	// - AirAbsorptionHF, -5 to -18: highs die faster than DecayHFRatio alone makes them. The HighEQ
	//   corner goes up to 6 kHz so that the faster decay leaves 1 kHz alone. The reference still loses
	//   4 kHz some 15 dB sooner; the room filter that would follow it takes 1 kHz down with it.
	// - The far room's late field was 12 dB louder and slower than the reference's.
	// - The two sides of the reference's reverb are half alike (L/R correlation 0.5); XAudio2's stereo
	//   late field is nearly unrelated (0.1), so a little of each side goes into the other.
	params.ReverbGain -= 13.0f * t * t;
	params.DecayTime *= 1.0f - 0.15f * t;
	params.LowEQGain = (BYTE)(4.5f + 4.0f * t);
	params.HighEQGain = params.HighEQGain > 2 ? params.HighEQGain - 2 : 0;
	params.HighEQCutoff = 10;
	float lowCut = LerpLog(300.0f, 900.0f, t), lowCutOneOverQ = 1.0f, cross = 0.28f;
#ifndef MASTER
	TweakReverb(params);
#endif
	HRESULT hr = pReverbVoice->SetEffectParameters(0, &params, sizeof(params));

#ifndef MASTER
	if(fReverbLowCutTweak >= 0.0f) lowCut = fReverbLowCutTweak;
	if(fReverbLowCutQTweak >= 0.0f) lowCutOneOverQ = fReverbLowCutQTweak;
	if(fReverbCrossTweak >= 0.0f) cross = fReverbCrossTweak;
#endif
	XAUDIO2_FILTER_PARAMETERS filter;
	filter.Type = HighPassFilter;
	// XAudio2CutoffFrequencyToRadians, which the XDK only has under XAUDIO2_HELPER_FUNCTIONS
	filter.Frequency = lowCut * 6.0f >= nOutputRate ? XAUDIO2_MAX_FILTER_FREQUENCY : 2.0f * (float)sin(PI * lowCut / nOutputRate);
	filter.OneOverQ = Clamp(lowCutOneOverQ, 0.01f, XAUDIO2_MAX_FILTER_ONEOVERQ);
	if(SUCCEEDED(hr))
		hr = pReverbVoice->SetFilterParameters(&filter);
	float matrix[2*8];
	memset(matrix, 0, sizeof(matrix));
	float same = (float)sqrt(1.0f - cross*cross);
	matrix[0*2 + 0] = same;  matrix[0*2 + 1] = cross;
	matrix[1*2 + 0] = cross; matrix[1*2 + 1] = same;
	if(SUCCEEDED(hr) && nOutputChannels <= 8)
		hr = pReverbVoice->SetOutputMatrix(pMasteringVoice, 2, nOutputChannels, matrix);
	if(FAILED(hr)){
		static bool said = false;	// once: it fails the same way every time the room changes
		if(!said){
			said = true;
			debug("sampman: reverb room %.2f refused, %08X\n", t, hr);
		}
	}
}
static float _fEffectsLevel;
static float _fPrevReverbRatio = -1.0f;	// the last room UpdateReverb measured, so it can tell a change
static tXChannel aChannel[NUM_CHANNELS];

static uint32 nStreamLength[TOTAL_STREAMED_SOUNDS];
static bool8 nStreamLoopedFlag[MAX_STREAMS];

static uint16 Le16(const uint8 *p) { return (uint16)(p[0] | p[1] << 8); }
static uint32 Le32(const uint8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32)p[3] << 24; }

// sampman_oal.cpp's IMA ADPCM decoder; the table moves out of the class, where VS2010 cannot
// initialise an array.
static const uint16 ImaStepTable[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
	34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
	157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
	724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024,
	3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
	15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

struct tImaDecoder
{
	int16 sample;
	int16 stepIndex;

	int16 DecodeNibble(uint8 adpcm)
	{
		uint16 step = ImaStepTable[stepIndex];
		if(adpcm & 4)
			stepIndex += ((adpcm & 3) + 1) * 2;
		else
			stepIndex--;
		if(stepIndex < 0) stepIndex = 0;
		if(stepIndex > 88) stepIndex = 88;
		int delta = step >> 3;
		if(adpcm & 1) delta += step >> 2;
		if(adpcm & 2) delta += step >> 1;
		if(adpcm & 4) delta += step;
		if(adpcm & 8) delta = -delta;
		int s = sample + delta;
		sample = (int16)(s < -32768 ? -32768 : s > 32767 ? 32767 : s);
		return sample;
	}
};

static size_t Mp3Read(void *buf, size_t size, void *user);
class CXStream;
static void LiveMix(CXStream &stream);
static int Mp3Seek(uint64_t position, void *user);

#define STREAM_BUFFERS 4	// a quarter of a second each

// One stream: a decoder, a source voice in the file's own format, and a ring of buffers that
// Update() keeps queued. The ring needs no callbacks: a buffer is only refilled while fewer than
// STREAM_BUFFERS-1 are queued, so the one after the newest has always been played.
class CXStream
{
public:
	enum { TYPE_NONE, TYPE_WAV_PCM, TYPE_WAV_ADPCM, TYPE_MP3 };

	FILE *file;
	bool xorBytes;
	int type;
	uint32 channels, rate;
	uint32 dataStart, dataSize, blockAlign, samplesPerBlock;	// WAV
	uint8 *adpcmBlock;
	tImaDecoder ima[2];
	mp3dec_ex_t *mp3;
	mp3dec_io_t io;
	IXAudio2SourceVoice *voice;
	int16 *buffers[STREAM_BUFFERS];
	uint32 bufferFrames;
	int32 nextBuffer;
	bool started, paused, ended, loop;
	bool primed;	// preloaded: the first buffers from the top are queued on the stopped voice
	uint32 startMs;
	UINT64 samplesAtStart;
	uint32 fileSize;
	float gain;	// these kept across files, as the game sets them once per track or less
	float mix[4];	// the file's left channel to FL, FR, then its right channel to FL, FR (a mono file plays both)

	CXStream(void)
	{
		memset(this, 0, sizeof(*this));
		gain = mix[0] = mix[3] = 1.0f;
	}

	bool IsOpen(void) { return type != TYPE_NONE; }

	// The file and its decoder, no voice: enough to measure it (LengthMs).
	bool OpenDecoder(const char *path)
	{
		Close();
		file = fopen(path, "rb");
		if(file == nil)
			return false;
		fseek(file, 0, SEEK_END);
		fileSize = ftell(file);
		fseek(file, 0, SEEK_SET);
		const char *ext = strrchr(path, '.');
		if(ext && _stricmp(ext, ".wav") == 0)
			return OpenWav();
		if(ext && (_stricmp(ext, ".mp3") == 0 || _stricmp(ext, ".adf") == 0)){
			xorBytes = _stricmp(ext, ".adf") == 0;
			return OpenMp3();
		}
		return false;
	}

	bool Open(const char *path)
	{
		bool ok = OpenDecoder(path);
		if(ok)
			ok = CreateVoice();
		if(!ok){
			debug("sampman: cannot play %s\n", path);
			Close();
		}else
			debug("sampman: %s, %s, %d ch, %d Hz\n", path,
				type == TYPE_MP3 ? "mp3" : type == TYPE_WAV_ADPCM ? "ima adpcm" : "pcm", channels, rate);
		return ok;
	}

	bool OpenWav(void)
	{
		uint8 riff[12];
		if(fread(riff, 1, 12, file) != 12 || memcmp(riff, "RIFF", 4) != 0 || memcmp(riff+8, "WAVE", 4) != 0)
			return false;
		uint16 format = 0, bits = 0;
		for(;;){
			uint8 chunk[8];
			if(fread(chunk, 1, 8, file) != 8)
				return false;
			uint32 size = Le32(chunk+4);
			if(memcmp(chunk, "fmt ", 4) == 0){
				uint8 fmt[16];
				if(size < 16 || fread(fmt, 1, 16, file) != 16)
					return false;
				fseek(file, size - 16, SEEK_CUR);
				format = Le16(fmt);
				channels = Le16(fmt+2);
				rate = Le32(fmt+4);
				blockAlign = Le16(fmt+12);
				bits = Le16(fmt+14);
			}else if(memcmp(chunk, "data", 4) == 0){
				dataStart = ftell(file);
				dataSize = size;
				break;
			}else
				fseek(file, size, SEEK_CUR);	// no pad byte, like sampman_oal.cpp, which the data works with
		}
		if(channels < 1 || channels > 2 || rate == 0 || blockAlign == 0)
			return false;
		if(format == 1 && bits == 16){
			if(blockAlign != channels*2)	// DecodeFrames reads frames*blockAlign into a buffer sized for 16-bit frames
				return false;
			type = TYPE_WAV_PCM;
			samplesPerBlock = 1;
		}else if(format == 0x11 || format == 0x69){	// IMA ADPCM, and the original Xbox's
			type = TYPE_WAV_ADPCM;
			samplesPerBlock = (blockAlign / channels - 4) * 2 + 1;
			adpcmBlock = (uint8*)malloc(blockAlign + 8);	// the decode loop can read up to 3 bytes past a block
			if(adpcmBlock == nil)
				return false;
			memset(adpcmBlock, 0, blockAlign + 8);
		}else{
			debug("sampman: wav format %x is not played\n", format);
			return false;
		}
		return true;
	}

	bool OpenMp3(void)
	{
		mp3 = (mp3dec_ex_t*)malloc(sizeof(mp3dec_ex_t));
		if(mp3 == nil)
			return false;
		memset(mp3, 0, sizeof(mp3dec_ex_t));
		io.read = Mp3Read;
		io.read_data = this;
		io.seek = Mp3Seek;
		io.seek_data = this;
		// MP3D_DO_NOT_SCAN: without a VBR tag the open would read the whole file to count its
		// samples, 60-75 MB for a radio station. With it the open reads one 128 KB buffer.
		if(mp3dec_ex_open_cb(mp3, &io, MP3D_SEEK_TO_BYTE | MP3D_DO_NOT_SCAN) != 0){
			mp3dec_ex_close(mp3);	// frees the I/O buffer the failed open may have allocated
			free(mp3);
			mp3 = nil;
			return false;
		}
		type = TYPE_MP3;
		channels = mp3->info.channels;
		rate = mp3->info.hz;
		return channels >= 1 && channels <= 2 && rate != 0;
	}

	bool CreateVoice(void)
	{
		WAVEFORMATEX format;
		memset(&format, 0, sizeof(format));
		format.wFormatTag = WAVE_FORMAT_PCM;
		format.nChannels = (WORD)channels;
		format.nSamplesPerSec = rate;
		format.wBitsPerSample = 16;
		format.nBlockAlign = (WORD)(channels * 2);
		format.nAvgBytesPerSec = rate * channels * 2;
		if(FAILED(pXAudio2->CreateSourceVoice(&voice, &format, 0, 1.0f))){
			voice = nil;
			return false;
		}
		bufferFrames = rate / 4;
		if(type == TYPE_WAV_ADPCM)
			bufferFrames = (bufferFrames / samplesPerBlock + 1) * samplesPerBlock;
		for(int i = 0; i < STREAM_BUFFERS; i++){
			buffers[i] = (int16*)malloc(bufferFrames * channels * sizeof(int16));
			if(buffers[i] == nil)
				return false;
		}
		ApplyMix();
		return true;
	}

	void Close(void)
	{
		if(voice){
			voice->Stop(0);
			voice->DestroyVoice();
			voice = nil;
		}
		for(int i = 0; i < STREAM_BUFFERS; i++){
			free(buffers[i]);
			buffers[i] = nil;
		}
		if(mp3){
			mp3dec_ex_close(mp3);
			free(mp3);
			mp3 = nil;
		}
		free(adpcmBlock);
		adpcmBlock = nil;
		if(file){
			fclose(file);
			file = nil;
		}
		type = TYPE_NONE;
		xorBytes = false;
		fileSize = 0;
		started = paused = ended = primed = false;
		loop = false;	// a preloaded track (a cutscene's, the end tune) plays once, as OpenAL's Open has it; it took the radio's loop
		nextBuffer = 0;
		startMs = 0;
	}

	// Milliseconds of sound in the file. An MP3 with a VBR tag says how many samples it holds; without
	// one it is taken as constant bit rate, as the game's own files are, so no file is read through.
	uint32 LengthMs(void)
	{
		if(type == TYPE_MP3){
			if(mp3->vbr_tag_found && mp3->samples)
				return (uint32)(mp3->samples / channels * 1000 / rate);
			return mp3->info.bitrate_kbps ? (uint32)((fileSize - mp3->start_offset) * 8 / mp3->info.bitrate_kbps) : 0;
		}
		if(type != TYPE_NONE)
			return (uint32)((uint64_t)dataSize / blockAlign * samplesPerBlock * 1000 / rate);
		return 0;
	}

	void SeekMs(uint32 ms)
	{
		if(type == TYPE_MP3){
			// Constant bit rate: the radio's .adf and the game's .mp3 are, so the byte offset follows
			// from the bit rate, where a sample-exact seek would have to read the file up to there.
			// A player's VBR file goes by its average rate instead, which lands close enough for a
			// radio that starts somewhere in a song anyway.
			uint32 length = mp3->vbr_tag_found ? LengthMs() : 0;
			if(length)
				mp3dec_ex_seek(mp3, mp3->start_offset + (uint64_t)(fileSize - mp3->start_offset) * Min(ms, length) / length);
			else
				mp3dec_ex_seek(mp3, mp3->start_offset + (uint64_t)ms * mp3->info.bitrate_kbps / 8);
		}
		else if(type != TYPE_NONE){
			uint32 blocks = (uint32)((uint64_t)ms * rate / 1000) / samplesPerBlock;
			fseek(file, dataStart + Min(blocks * blockAlign, dataSize), SEEK_SET);
		}
		ended = false;
		primed = false;
		startMs = ms;
	}

	// What SeekMs cannot do itself: Fill's loop rewind calls it with buffers in flight on purpose
	// (that is what makes a looping station seamless), while a restart of a stream that is already
	// playing has to drop them, or the old track sounds on past the new start and SamplesPlayed
	// counts from the wrong place. sampman_oal.cpp's SetPosMS empties its queues for the same reason.
	void Flush(void)
	{
		if(voice){
			voice->Stop(0);
			voice->FlushSourceBuffers();
			nextBuffer = 0;
		}
	}

	uint32 DataLeft(void)
	{
		uint32 pos = (uint32)ftell(file) - dataStart;
		return pos < dataSize ? dataSize - pos : 0;
	}

	void DecodeAdpcmBlock(int16 *out)
	{
		uint8 *p = adpcmBlock;
		for(uint32 c = 0; c < channels; c++){
			ima[c].sample = (int16)Le16(p);
			ima[c].stepIndex = (int16)Le16(p+2);
			if(ima[c].stepIndex < 0 || ima[c].stepIndex > 88)
				ima[c].stepIndex = 0;
			out[c] = ima[c].sample;
			p += 4;
		}
		// sampman_oal.cpp's layout: four bytes of each channel in turn, two samples to a byte
		for(uint32 s = 1; s < samplesPerBlock; s += 8)
			for(uint32 c = 0; c < channels; c++)
				for(uint32 b = 0; b < 4; b++, p++){
					int16 lo = ima[c].DecodeNibble(*p & 0xF);
					int16 hi = ima[c].DecodeNibble(*p >> 4);
					uint32 i = s + b*2;
					if(i < samplesPerBlock) out[i*channels + c] = lo;
					if(i+1 < samplesPerBlock) out[(i+1)*channels + c] = hi;
				}
	}

	uint32 DecodeFrames(int16 *out, uint32 frames)
	{
		if(type == TYPE_MP3)
			return (uint32)(mp3dec_ex_read(mp3, out, frames * channels) / channels);
		if(type == TYPE_WAV_PCM){
			uint32 bytes = fread(out, 1, Min(frames * blockAlign, DataLeft()), file);
			rw::memNative16(out, bytes & ~1);
			return bytes / blockAlign;
		}
		if(type == TYPE_WAV_ADPCM){
			uint32 done = 0;
			while(done + samplesPerBlock <= frames && DataLeft() >= blockAlign){
				if(fread(adpcmBlock, 1, blockAlign, file) != blockAlign)
					break;
				DecodeAdpcmBlock(out + done*channels);
				done += samplesPerBlock;
			}
			return done;
		}
		return 0;
	}

	void Update(void)
	{
		if(started)
			Fill();
	}

	// A preloaded stream queues its first buffers at once, so that starting it is only the voice's
	// Start: cutscene music keeps time with the pictures.
	void Prime(void)
	{
		Fill();
		primed = true;
	}

	void Fill(void)
	{
		if(!IsOpen() || voice == nil)
			return;
		XAUDIO2_VOICE_STATE state;
		voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
		uint32 queued = state.BuffersQueued;
		bool rewound = false;
		while(!ended && queued < STREAM_BUFFERS - 1){
			int16 *buf = buffers[nextBuffer];
			uint32 frames = DecodeFrames(buf, bufferFrames);
			if(frames == 0){
				if(loop && !rewound){
					uint32 ms = startMs;
					SeekMs(0);
					startMs = ms;	// the position keeps counting through the loop
					rewound = true;
					continue;
				}
				ended = true;
				break;
			}
			rewound = false;
			XAUDIO2_BUFFER buffer;
			memset(&buffer, 0, sizeof(buffer));
			buffer.AudioBytes = frames * channels * sizeof(int16);
			buffer.pAudioData = (BYTE*)buf;
			if(FAILED(voice->SubmitSourceBuffer(&buffer))){
				ended = true;
				break;
			}
			nextBuffer = (nextBuffer + 1) % STREAM_BUFFERS;
			queued++;
		}
	}

	void Start(void)
	{
		if(!IsOpen() || voice == nil)
			return;
		started = true;
		paused = false;
		Update();
		LiveMix(*this);
		XAUDIO2_VOICE_STATE state;
		voice->GetState(&state);
		samplesAtStart = state.SamplesPlayed;
		voice->Start(0);
	}

	void SetPause(bool pause)
	{
		if(!IsOpen() || voice == nil || pause == paused)
			return;
		paused = pause;
		if(pause)
			voice->Stop(0);
		else if(started)
			voice->Start(0);
	}

	uint32 GetPosMs(void)
	{
		if(!IsOpen() || voice == nil)
			return 0;
		XAUDIO2_VOICE_STATE state;
		voice->GetState(&state);
		return startMs + (uint32)((state.SamplesPlayed - samplesAtStart) * 1000 / rate);
	}

	bool IsPlaying(void)
	{
		if(!IsOpen() || !started || voice == nil)
			return false;
		if(!ended)
			return true;
		XAUDIO2_VOICE_STATE state;
		voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
		return state.BuffersQueued != 0;
	}

	void ApplyMix(void)
	{
		if(voice == nil)
			return;
		float levels[16] = { 0.0f };	// [channels * output + input]
		uint32 outs = Min(nOutputChannels, (uint32)8);
		if(outs == 1){
			levels[0] = channels == 1 ? (mix[0] + mix[1] + mix[2] + mix[3]) * 0.5f : (mix[0] + mix[1]) * 0.5f;
			if(channels == 2)
				levels[1] = (mix[2] + mix[3]) * 0.5f;
		}else if(channels == 1){
			levels[0] = mix[0] + mix[2];	// OpenAL plays a mono file through both sources
			levels[1] = mix[1] + mix[3];
		}else{
			levels[0] = mix[0];	// input 0 to FL
			levels[2] = mix[1];	// input 0 to FR
			levels[1] = mix[2];	// input 1 to FL
			levels[3] = mix[3];	// input 1 to FR
		}
		voice->SetOutputMatrix(nil, channels, outs, levels);
		voice->SetVolume(gain);
	}
};

static size_t
Mp3Read(void *buf, size_t size, void *user)
{
	CXStream *stream = (CXStream*)user;
	size_t n = fread(buf, 1, size, stream->file);
	if(stream->xorBytes){
		uint8 *p = (uint8*)buf;
		for(size_t i = 0; i < n; i++)
			p[i] ^= 0x22;
	}
	return n;
}

static int
Mp3Seek(uint64_t position, void *user)
{
	return fseek(((CXStream*)user)->file, (long)position, SEEK_SET);
}

static CXStream aStream[MAX_STREAMS];

// The streams belong to threads of their own, as sampman_oal.cpp's do under MULTITHREADED_AUDIO.
// On the main thread, a change of radio station froze the console's picture for about half a
// second: opening the file, finding the place in it and decoding the first 0.75 s all ran inside
// one frame. Under Xenia, whose files come from the host's cache, the same took 5-15 ms. The game's
// calls now leave requests in a tStreamControl. The stream's thread carries them out, keeps the buffers
// full, and reports back whether the stream plays and where it is. Until the thread has caught up
// with the last request, the game gets the answer that request will give.
enum { STREAM_KEEP, STREAM_CLOSE, STREAM_PRELOAD, STREAM_START };
struct tStreamControl
{
	// the game's requests since the thread last looked
	int32 todo;	// STREAM_*: the last close or open asked for
	bool startPreloaded;	// StartPreloadedStreamedFile after it
	bool stopped;	// a stop among them: the MP3 station starts over from the radio position
	tTrack track;
	uint32 pos;
	bool loop;
	// what the game wants the stream to be
	bool paused;
	bool mixChanged;
	float gain, mix[4];
	// the game's answers until the thread catches up
	uint32 requests, served;	// how many requests the game has made, and the thread carried out
	bool wantOpen, wantPlaying;
	uint32 wantPos;
	// the thread's answers, current once served == requests
	bool isOpen, playing;
	uint32 posMs;
	bool mp3Active;	// stream 0 plays the MP3 Player station; its next file starts at mp3NextPos
	uint32 mp3NextPos;
};
static tStreamControl aStreamControl[MAX_STREAMS];
static CRITICAL_SECTION gStreamLock;
static HANDLE hStreamThread[MAX_STREAMS], hStreamEvent[MAX_STREAMS];	// a thread each: a slow open of one never starves another's buffers
static bool bStreamThreads;	// the lock and the threads are up
static volatile bool bStreamThreadQuit;
static bool StartStreamThreads(void);
static void StopStreamThreads(void);

// The volume the game last asked for, set on a stream about to start: the game often asks for it
// right after the start, and the thread may have taken the start before that.
static void
LiveMix(CXStream &stream)
{
	int32 i = (int32)(&stream - aStream);
	if(i < 0 || i >= MAX_STREAMS || !bStreamThreads)
		return;
	tStreamControl &c = aStreamControl[i];
	EnterCriticalSection(&gStreamLock);
	stream.gain = c.gain;
	memcpy(stream.mix, c.mix, sizeof(stream.mix));
	c.mixChanged = false;
	LeaveCriticalSection(&gStreamLock);
	stream.ApplyMix();
}

static void
SwapPcm16(void *data, uint32 bytes)
{
	rw::memNative16(data, bytes & ~1);
}

// Stops the channels that play from [addr, addr+size), before that memory is read again.
static void
StopChannelsReading(uintptr addr, uint32 size)
{
	for(int32 i = 0; i < NUM_CHANNELS; i++){
		uintptr data = (uintptr)aChannel[i].data;
		if(aChannel[i].voice && data >= addr && data < addr + size){
			aChannel[i].voice->Stop(0);
			aChannel[i].voice->FlushSourceBuffers();
			aChannel[i].playing = false;
			aChannel[i].data = nil;
		}
	}
}

// A channel's send into the reverb, as EFX sends it: the room's level, and for a sound in the world
// the room's own rolloff with distance instead of the dry sound's, ref / (ref + rolloff * (dist - ref)).
// The small room's rolloff is 0, so its reverb is as loud however far the sound; the far room's is
// 6.7, so a sound twice the reference distance away sends 18 dB less (verbtest against OpenAL's EAX 3
// path: -18 dB at 50 m and -27 dB at 100 m for a 25 m reference). The mono sound goes into both of
// the stereo reverb's inputs alike.
static void
ApplySend(tXChannel &c)
{
	if(pReverbVoice == nil || c.voice == nil)
		return;
	float level = c.reverb ? _fEffectsLevel : 0.0f;
#ifndef MASTER
	level *= fReverbSendTweak;
#endif
	if(c.is3D && c.minDist > 0.0f){
		// the voice's volume already carries the dry sound's ref / dist
		float d = Sqrt(c.pos[0]*c.pos[0] + c.pos[1]*c.pos[1] + c.pos[2]*c.pos[2]);
		float dist = Min(Max(d, c.minDist), c.maxDist);
		level *= dist / (c.minDist + fRoomRolloff * (dist - c.minDist));
	}
	float levels[2] = { level, level };
	c.voice->SetOutputMatrix(pReverbVoice, 1, 2, levels);
}

// The left and right gains openal-soft's stereo output gives a source-relative position in OpenAL's frame
// (x right, y up, z back), measured on the Linux reference: 0.5 -+ 0.5 of the direction's sideways part plus
// 0.101 of its forward part, with the azimuth made half as wide again while the source is in front (held at
// the side). pantest positions and streamtest name#pan agree within 0.2 dB. sampman_oal.cpp makes every
// source relative, so the listener orientation it sets never applies: the game's ahead (+Y) is OpenAL's up,
// level with behind, and the game's down is its front. The 360 had an equal-power law by x instead, 3 dB
// louder ahead and behind than at the side, where the reference is 6 dB down.
static void
OpenALPan(float x, float y, float z, float *left, float *right)
{
	float d = Sqrt(x*x + y*y + z*z);
	float side = 0.0f, front = 1.0f;	// no direction: openal-soft takes the front
	if(d > 0.0001f){
		float el = Asin(Clamp(y / d, -1.0f, 1.0f));
		float az = Atan2(x / d, -z / d);
		if(Abs(az) < 0.5f * PI)
			az = az < 0.0f ? -Min(-az * 1.5f, 0.5f * PI) : Min(az * 1.5f, 0.5f * PI);
		side = Sin(az) * Cos(el);
		front = Cos(az) * Cos(el);
	}
	*left = 0.5f - 0.5f * side + 0.101f * front;
	*right = 0.5f + 0.5f * side + 0.101f * front;
}

static void
ApplyMix(tXChannel &c)
{
	if(c.voice == nil)
		return;
	float gain = c.gain;
	float left = 1.0f, right = 1.0f;
	float front = 1.0f, back = 0.0f;
	if(c.is3D){
		float d = Sqrt(c.pos[0]*c.pos[0] + c.pos[1]*c.pos[1] + c.pos[2]*c.pos[2]);
		// AL_INVERSE_DISTANCE_CLAMPED with rolloff 1: ref / (ref + (dist - ref)), dist in [ref, max]
		if(c.minDist > 0.0f){
			float dist = Min(Max(d, c.minDist), c.maxDist);
			gain *= c.minDist / dist;
		}
		OpenALPan(c.pos[0], c.pos[1], c.pos[2], &left, &right);
		// Four speakers: the same equal-power split between front and back, by how far the source is
		// ahead (the game's +Y). Level stays constant all round.
		if(nSpeakerConfig == 2 && nOutputChannels >= 6){
			float f = d > 0.001f ? c.pos[1] / d : 1.0f;
			float b = (1.0f - f) * 0.25f * PI;
			front = Cos(b);
			back = Sin(b);
		}
	}else{
		// sampman_oal.cpp's 2D pan, baked there into a stereo copy
		left = c.pan <= 63 ? 1.0f : (127 - c.pan) / 64.0f;
		right = c.pan >= 63 ? 1.0f : c.pan / 64.0f;
	}
	float levels[8] = { 0.0f };
	uint32 outs = Min(nOutputChannels, (uint32)8);
	if(outs == 1)
		levels[0] = (left + right) * 0.5f;
	else{
		levels[0] = left * front;
		levels[1] = right * front;
		if(outs >= 6){
			levels[4] = left * back;	// XAudio2's 5.1 order: FL, FR, FC, LFE, BL, BR
			levels[5] = right * back;
		}
	}
	c.voice->SetOutputMatrix(pMasteringVoice, 1, outs, levels);
	c.voice->SetVolume(gain);
	ApplySend(c);
}

static void
ResetChannel(uint32 i)
{
	tXChannel &c = aChannel[i];
	c.data = nil;
	c.size = 0;
	c.baseFreq = VOICE_RATE;
	c.loopStart = 0;
	c.loopEnd = -1;
	c.loop = false;
	c.is3D = i < MAXCHANNELS;
	c.pan = 63;
	c.gain = 1.0f;
	c.pos[0] = c.pos[1] = c.pos[2] = 0.0f;
	c.minDist = 0.0f;
	c.maxDist = 1.0e30f;
}

cSampleManager::cSampleManager(void)
{
}

cSampleManager::~cSampleManager(void)
{
}

// The menu's speaker setup: 0 two speakers, 2 four. Four puts the 3D sounds behind the listener into
// the 360's rear outputs (a stereo set gets the console's own downmix of them). The PC's headphone
// mode was Miles' own processing, with nothing here to match, so the 360 menu skips it (Frontend.cpp).

void cSampleManager::SetSpeakerConfig(int32 nConfig)
{
	nSpeakerConfig = nConfig;
}

uint32 cSampleManager::GetMaximumSupportedChannels(void)
{
	return MAXCHANNELS;
}

uint32 cSampleManager::GetNum3DProvidersAvailable()
{
	return 1;
}

void cSampleManager::SetNum3DProvidersAvailable(uint32 num)
{
}

char *cSampleManager::Get3DProviderName(uint8 id)
{
	static char name[64] = "XAudio2";
	return name;
}

void cSampleManager::Set3DProviderName(uint8 id, char *name)
{
}

int8 cSampleManager::GetCurrent3DProviderIndex(void)
{
	return 0;
}

int8 cSampleManager::SetCurrent3DProvider(uint8 nProvider)
{
	return 0;
}

int8 cSampleManager::AutoDetect3DProviders()
{
	return 0;
}

bool8
cSampleManager::IsMP3RadioChannelAvailable(void)
{
	return nNumMP3s != 0;
}

void cSampleManager::ReleaseDigitalHandle(void)
{
}

void cSampleManager::ReacquireDigitalHandle(void)
{
}

bool8
cSampleManager::Initialise(void)
{
	if(_bSampmanInitialised)
		return TRUE;

	for(int32 i = 0; i < TOTAL_AUDIO_SAMPLES; i++){
		m_aSamples[i].nOffset = 0;
		m_aSamples[i].nSize = 0;
		m_aSamples[i].nFrequency = 22050;
		m_aSamples[i].nLoopStart = 0;
		m_aSamples[i].nLoopEnd = -1;
	}
	m_nEffectsVolume = MAX_VOLUME;
	m_nMusicVolume = MAX_VOLUME;
	m_nEffectsFadeVolume = MAX_VOLUME;
	m_nMusicFadeVolume = MAX_VOLUME;
	m_nMonoMode = 0;

	for(int32 i = 0; i < MAX_SFX_BANKS; i++){
		gBankLoaded[i] = LOADING_STATUS_NOT_LOADED;
		nSampleBankDiscStartOffset[i] = 0;
		nSampleBankSize[i] = 0;
		nSampleBankMemoryStartAddress[i] = 0;
	}
	for(int32 i = 0; i < MAX_PEDSFX; i++)
		nPedSlotSfx[i] = NO_SAMPLE;
	nCurrentPedSlot = 0;
	for(int32 i = 0; i < NUM_CHANNELS; i++){
		nChannelVolume[i] = 0;
		aChannel[i].voice = nil;
		aChannel[i].playing = false;
		ResetChannel(i);
	}

	HRESULT hr = XAudio2Create(&pXAudio2, 0, XAUDIO2_DEFAULT_PROCESSOR);
	if(FAILED(hr)){
		debug("sampman: XAudio2Create failed, %08X\n", hr);
		return FALSE;
	}
	hr = pXAudio2->CreateMasteringVoice(&pMasteringVoice);
	if(FAILED(hr)){
		debug("sampman: CreateMasteringVoice failed, %08X\n", hr);
		Terminate();
		return FALSE;
	}
	XAUDIO2_VOICE_DETAILS details;
	pMasteringVoice->GetVoiceDetails(&details);
	nOutputChannels = details.InputChannels;
	nOutputRate = details.InputSampleRate;

#ifdef AUDIO_REVERB
	{
		// One reverb for every sound effect, in the original EAX 3 room (SetReverbRoom). It was I3DL2's
		// ROOM first and then CAVE, the OpenAL reference's EFX fallback; both were barely audible in a
		// car park on the console, where the original on EAX hardware was plainly a car park.
		IUnknown *reverbApo = nil;
		if(SUCCEEDED(XAudio2CreateReverb(&reverbApo))){
			XAUDIO2_EFFECT_DESCRIPTOR effect;
			effect.pEffect = reverbApo;
			effect.InitialState = TRUE;
			effect.OutputChannels = 2;
			XAUDIO2_EFFECT_CHAIN chain;
			chain.EffectCount = 1;
			chain.pEffectDescriptors = &effect;
			// At the mastering voice's rate, not the source voices' 44100. XAudio2 processes in quanta
			// of 256 frames at the output rate, and a submix at 44100 gets 235.2 of them per quantum:
			// the reverb, which carries state from one block to the next, came out with a step at a
			// block edge several times a second - the crackle heard in car parks, and quietly there
			// under the CAVE room before it. At the output rate the source voices are resampled on the
			// way in instead, and the wet signal is continuous.
			hr = pXAudio2->CreateSubmixVoice(&pReverbVoice, 2, details.InputSampleRate, XAUDIO2_VOICE_USEFILTER, 0, nil, &chain);
			reverbApo->Release();
			if(FAILED(hr)){
				debug("sampman: CreateSubmixVoice for reverb failed, %08X\n", hr);
				pReverbVoice = nil;
			}else
				SetReverbRoom(0.0f);
		}
	}
#endif

	WAVEFORMATEX format;
	memset(&format, 0, sizeof(format));
	format.wFormatTag = WAVE_FORMAT_PCM;
	format.nChannels = 1;
	format.nSamplesPerSec = VOICE_RATE;
	format.wBitsPerSample = 16;
	format.nBlockAlign = 2;
	format.nAvgBytesPerSec = VOICE_RATE * 2;
	// Two outputs where there is reverb: the mastering voice carries the dry sound and the submix
	// the wet one. SetOutputMatrix then has to name which of the two it means - a nil destination
	// is only allowed while a voice has exactly one output.
	XAUDIO2_SEND_DESCRIPTOR sends[2];
	sends[0].Flags = 0;
	sends[0].pOutputVoice = pMasteringVoice;
	sends[1].Flags = 0;
	sends[1].pOutputVoice = pReverbVoice;
	XAUDIO2_VOICE_SENDS sendList;
	sendList.SendCount = pReverbVoice ? 2 : 1;
	sendList.pSends = sends;
	for(int32 i = 0; i < NUM_CHANNELS; i++){
		hr = pXAudio2->CreateSourceVoice(&aChannel[i].voice, &format, 0, MAX_FREQ_RATIO, nil, &sendList);
		if(FAILED(hr)){
			debug("sampman: CreateSourceVoice %d failed, %08X\n", i, hr);
			aChannel[i].voice = nil;
		}
	}

	if(!InitialiseSampleBanks()){
		Terminate();
		return FALSE;
	}
	nSampleBankMemoryStartAddress[SFX_BANK_0] = (uintptr)malloc(nSampleBankSize[SFX_BANK_0]);
	nSampleBankMemoryStartAddress[SFX_BANK_PED_COMMENTS] = (uintptr)malloc(PED_BLOCKSIZE*MAX_PEDSFX);
#ifdef FIX_BUGS
	uint32 nMaxPedSize = 0;
	for(uint32 i = PLAYER_COMMENTS_START; i <= PLAYER_COMMENTS_END; i++)
		nMaxPedSize = Max(nMaxPedSize, m_aSamples[i].nSize);
	gPlayerTalkData = malloc(nMaxPedSize);
	gPlayerTalkDataSize = gPlayerTalkData ? nMaxPedSize : 0;	// a size without a buffer is a fread into nil
#endif
	if(nSampleBankMemoryStartAddress[SFX_BANK_0] == 0 || nSampleBankMemoryStartAddress[SFX_BANK_PED_COMMENTS] == 0){
		debug("sampman: no memory for the sample banks\n");
		Terminate();
		return FALSE;
	}

	for(int32 i = 0; i < MAX_STREAMS; i++)
		nStreamLoopedFlag[i] = TRUE;
	// Track lengths in ms, as the PC build measured and wrote them (little-endian). Measuring 1224
	// files here, as sampman_oal.cpp does without the cache, would hold the console's boot.
	memset(nStreamLength, 0, sizeof(nStreamLength));
	FILE *cache = fopen("audio\\sound.cache", "rb");
	if(cache){
		if(fread(nStreamLength, sizeof(uint32), TOTAL_STREAMED_SOUNDS, cache) != TOTAL_STREAMED_SOUNDS)
			debug("sampman: audio\\sound.cache is short, so some tracks have no length\n");
		fclose(cache);
		rw::memNative32(nStreamLength, sizeof(nStreamLength));
	}else
		debug("sampman: no audio\\sound.cache, so no track lengths\n");
	_InitMP3Station();
	// The cache comes from a PC re3 run, not the game's own data. Without it MusicManager would take a
	// radio position modulo a length of 0, a division by zero at boot; 1 starts every track at its top.
	for(int32 i = 0; i < TOTAL_STREAMED_SOUNDS; i++)
		if(nStreamLength[i] == 0)
			nStreamLength[i] = 1;

	if(!StartStreamThreads()){
		debug("sampman: no stream thread\n");
		Terminate();
		return FALSE;
	}

	_bSampmanInitialised = TRUE;
	LoadSampleBank(SFX_BANK_0);
	debug("sampman: XAudio2, %d output channels at %d Hz, bank 0 %d KB\n",
		nOutputChannels, details.InputSampleRate, nSampleBankSize[SFX_BANK_0] / 1024);
	return TRUE;
}

void
cSampleManager::Terminate(void)
{
	StopStreamThreads();
	for(int32 i = 0; i < MAX_STREAMS; i++)
		aStream[i].Close();
	free(aMP3Entries);
	aMP3Entries = nil;
	nNumMP3s = 0;
	_bIsMp3Active = FALSE;
	for(int32 i = 0; i < NUM_CHANNELS; i++){
		if(aChannel[i].voice){
			aChannel[i].voice->DestroyVoice();
			aChannel[i].voice = nil;
		}
		aChannel[i].playing = false;
		aChannel[i].reverb = false;
	}
	if(pReverbVoice){
		pReverbVoice->DestroyVoice();
		pReverbVoice = nil;
	}
	_fEffectsLevel = 0.0f;
	_fPrevReverbRatio = -1.0f;	// a new run measures the room again from nothing
	if(pMasteringVoice){
		pMasteringVoice->DestroyVoice();
		pMasteringVoice = nil;
	}
	if(pXAudio2){
		pXAudio2->Release();
		pXAudio2 = nil;
	}
#ifdef _XBOX
	// First, before anything it writes into: a comment being read right now is an fread straight
	// into one of the blocks below, and a read takes 6 to 40 ms. Freeing them with the loader
	// still running corrupted the heap in the middle of shutdown - a crash on Quit Game with
	// nothing in the log to name it.
	StopAudioLoadThread();
#endif
	for(int32 i = 0; i < MAX_SFX_BANKS; i++){
		free((void*)nSampleBankMemoryStartAddress[i]);
		nSampleBankMemoryStartAddress[i] = 0;
	}
#ifdef FIX_BUGS
	free(gPlayerTalkData);
	gPlayerTalkData = nil;
	gPlayerTalkDataSize = 0;
	gPlayerTalkSfx = UINT32_MAX;
#endif
	if(fpSampleDataHandle){
		fclose(fpSampleDataHandle);
		fpSampleDataHandle = nil;
	}
	_bSampmanInitialised = FALSE;
}

bool8 cSampleManager::CheckForAnAudioFileOnCD(void)
{
	return TRUE;
}

char cSampleManager::GetCDAudioDriveLetter(void)
{
	return '\0';
}

void
cSampleManager::UpdateEffectsVolume(void)
{
	if(!_bSampmanInitialised)
		return;
	for(int32 i = 0; i < NUM_CHANNELS; i++)
		if(GetChannelUsedFlag(i) && nChannelVolume[i] != 0){
			aChannel[i].gain = (m_nEffectsFadeVolume*nChannelVolume[i]*m_nEffectsVolume >> 14) / (float)MAX_VOLUME;
			ApplyMix(aChannel[i]);
		}
}

void
cSampleManager::SetEffectsMasterVolume(uint8 nVolume)
{
	m_nEffectsVolume = nVolume;
	UpdateEffectsVolume();
}

void
cSampleManager::SetMusicMasterVolume(uint8 nVolume)
{
	m_nMusicVolume = nVolume;
}

void
cSampleManager::SetMP3BoostVolume(uint8 nVolume)
{
	m_nMP3BoostVolume = nVolume;
}

void
cSampleManager::SetEffectsFadeVolume(uint8 nVolume)
{
	m_nEffectsFadeVolume = nVolume;
	UpdateEffectsVolume();
}

void
cSampleManager::SetMusicFadeVolume(uint8 nVolume)
{
	m_nMusicFadeVolume = nVolume;
}

void
cSampleManager::SetMonoMode(bool8 nMode)
{
	m_nMonoMode = nMode;
}

// How long a blocking audio load takes and where it went. The hitch line in FrameVitals says
// "audio 30-110 ms" and DMAudio.Service covers all of these, so the three loads below say which
// one it was and how it splits between the drive and the byte swap.
//
// Not in MASTER: debug() is an empty function there, but the arguments were still evaluated - a
// clock read apiece, three per load. One read, so the three numbers also add up; each expansion
// used to take its own, from a different instant.
#if defined(_XBOX) && !defined(MASTER)
#define AUDIOLOAD_MS(t0) (CTimer::GetCyclesPerMillisecond() ? (CTimer::GetCurrentTimeInCycles() - (t0))/CTimer::GetCyclesPerMillisecond() : 0)
#endif

bool8
cSampleManager::LoadSampleBank(uint8 nBank)
{
	ASSERT(nBank < MAX_SFX_BANKS);
	if(CTimer::GetIsCodePaused())
		return FALSE;
	if(MusicManager.IsInitialised() && MusicManager.GetMusicMode() == MUSICMODE_CUTSCENE && nBank != SFX_BANK_0)
		return FALSE;

#if defined(_XBOX) && !defined(MASTER)
	uint32 seekT0 = CTimer::GetCurrentTimeInCycles();
#endif
	StopChannelsReading(nSampleBankMemoryStartAddress[nBank], nSampleBankSize[nBank]);
	if(fseek(fpSampleDataHandle, nSampleBankDiscStartOffset[nBank], SEEK_SET) != 0)
		return FALSE;
	if(fread((void*)nSampleBankMemoryStartAddress[nBank], 1, nSampleBankSize[nBank], fpSampleDataHandle) != nSampleBankSize[nBank])
		return FALSE;
#if defined(_XBOX) && !defined(MASTER)
	uint32 swapT0 = CTimer::GetCurrentTimeInCycles();
#endif
	SwapPcm16((void*)nSampleBankMemoryStartAddress[nBank], nSampleBankSize[nBank]);
#if defined(_XBOX) && !defined(MASTER)
	{
		uint32 total = AUDIOLOAD_MS(seekT0), swap = AUDIOLOAD_MS(swapT0);
		debug("audioload: bank %d, %u KB took %u ms: seek+read %u, swap %u\n",
			(int)nBank, nSampleBankSize[nBank]/1024, total, total - swap, swap);
	}
#endif
	gBankLoaded[nBank] = LOADING_STATUS_LOADED;
	return TRUE;
}

void
cSampleManager::UnloadSampleBank(uint8 nBank)
{
	ASSERT(nBank < MAX_SFX_BANKS);
	gBankLoaded[nBank] = LOADING_STATUS_NOT_LOADED;
}

int8
cSampleManager::IsSampleBankLoaded(uint8 nBank)
{
	ASSERT(nBank < MAX_SFX_BANKS);
	return gBankLoaded[nBank];
}

#ifdef _XBOX
/* Ped comments are read off the game thread.
 *
 * Measured on the console: a comment is 8-58 KB and loading it took 6-40 ms, all of it in
 * fseek+fread (the byte swap rounds to zero at these sizes), and it happens inside
 * DMAudio.Service - eight of the fourteen hitches of a lap were this. Nothing has to wait for it:
 * the game asks for a comment, is told "not loaded" and asks again on a later frame (the
 * LOADING_STATUS_NOT_LOADED path in AudioLogic, which is how the PS2 version waited for its DMA),
 * so the read can take as many frames as the drive needs.
 */
static HANDLE hAudioLoadThread, hAudioLoadEvent;
static volatile bool bAudioLoadQuit;
static FILE *fpAudioLoadHandle;	// its own handle: a file position cannot be shared with the game thread
static volatile uint32 nAudioLoadSample = NO_SAMPLE;	// what the loader is reading, NO_SAMPLE when idle
static volatile int32 nAudioLoadSlot;	// -1 for the player's own comment, which has no slot
static uint32 nAudioLoadOffset, nAudioLoadSize;
static uintptr nAudioLoadAddr;

static DWORD WINAPI
AudioLoadThread(LPVOID)
{
	for(;;){
		WaitForSingleObject(hAudioLoadEvent, INFINITE);
		if(bAudioLoadQuit)
			break;
		uint32 comment = nAudioLoadSample;
		if(comment == NO_SAMPLE)
			continue;
		bool8 ok = fseek(fpAudioLoadHandle, nAudioLoadOffset, SEEK_SET) == 0 &&
			fread((void*)nAudioLoadAddr, 1, nAudioLoadSize, fpAudioLoadHandle) == nAudioLoadSize;
		if(ok)
			SwapPcm16((void*)nAudioLoadAddr, nAudioLoadSize);
		// The slot says "loaded" only after its data is in it, hence the barrier. No debug() here
		// either: its buffer is one static one and a worker thread garbles whatever is printing.
		MemoryBarrier();
		if(ok){
			if(nAudioLoadSlot < 0)
				gPlayerTalkSfx = comment;
			else
				nPedSlotSfx[nAudioLoadSlot] = comment;
		}
		nAudioLoadSample = NO_SAMPLE;
	}
	return 0;
}

static void
StopAudioLoadThread(void)
{
	if(hAudioLoadThread){
		bAudioLoadQuit = true;
		SetEvent(hAudioLoadEvent);
		WaitForSingleObject(hAudioLoadThread, INFINITE);
		CloseHandle(hAudioLoadThread);
		hAudioLoadThread = nil;
	}
	if(hAudioLoadEvent){
		CloseHandle(hAudioLoadEvent);
		hAudioLoadEvent = nil;
	}
	if(fpAudioLoadHandle){
		fclose(fpAudioLoadHandle);
		fpAudioLoadHandle = nil;
	}
	// A request posted and not picked up before the quit would stay here, and the test that one
	// is in flight comes before the thread is started again: no speech for the rest of the run.
	nAudioLoadSample = NO_SAMPLE;
}

// Started on the first comment rather than at startup, so a failure here costs nothing: the
// caller falls back to reading it itself, as it always did.
static bool
StartAudioLoadThread(void)
{
	if(hAudioLoadThread)
		return true;
	// Once. Everything below costs nothing on a second call, but a failed open costs about 20 ms
	// on the console, and this runs on the first comment of every ped - the stutter the thread
	// exists to remove would come back worse.
	static bool failed = false;
	if(failed)
		return false;
	// Rooted, like OpenTrack's: a relative name goes by xenon_crt's current directory, which the
	// main thread moves with every SetDir, and this open happens mid-game rather than at startup
	// where Initialise opened the same file with the directory still at the game's root.
	char path[64];
	_snprintf(path, sizeof(path), "\\%s", SampleBankDataFilename);
	path[sizeof(path) - 1] = '\0';
	fpAudioLoadHandle = fopen(path, "rb");
	if(fpAudioLoadHandle == nil){
		debug("sampman: no %s for the loader thread, comments stay on the game thread\n", path);
		failed = true;
		return false;
	}
	bAudioLoadQuit = false;
	nAudioLoadSample = NO_SAMPLE;
	hAudioLoadEvent = CreateEvent(nil, FALSE, FALSE, nil);
	hAudioLoadThread = hAudioLoadEvent ? CreateThread(nil, 32*1024, AudioLoadThread, nil, CREATE_SUSPENDED, nil) : nil;
	if(hAudioLoadThread == nil){
		StopAudioLoadThread();
		return false;
	}
	// Where the stream threads are: the game has hardware thread 0, CdStream 2, XAudio2 4 and 5.
	XSetThreadProcessor(hAudioLoadThread, 3);
	ResumeThread(hAudioLoadThread);
	return true;
}
#endif

#ifdef FIX_BUGS
uint8
cSampleManager::IsMissionAudioLoaded(uint8 nSlot, uint32 nSample)
{
	ASSERT(nSlot == MISSION_AUDIO_PLAYER_COMMENT);	// only the player's comments, as on PC
	return nSample == gPlayerTalkSfx ? LOADING_STATUS_LOADED : LOADING_STATUS_NOT_LOADED;
}

bool8
cSampleManager::LoadMissionAudio(uint8 nSlot, uint32 nSample)
{
	ASSERT(nSlot == MISSION_AUDIO_PLAYER_COMMENT);
	ASSERT(nSample < TOTAL_AUDIO_SAMPLES);
	if(m_aSamples[nSample].nSize > gPlayerTalkDataSize)
		return FALSE;
#ifdef _XBOX
	// Off the game thread as well, and for the same reason: measured on the console, a 64 KB
	// player comment took 19 ms, all of it in the read. IsMissionAudioLoaded says "not loaded"
	// until gPlayerTalkSfx names this sample, which the loader sets once the data is there.
	if(nAudioLoadSample != NO_SAMPLE)
		return FALSE;
	if(StartAudioLoadThread()){
		StopChannelsReading((uintptr)gPlayerTalkData, gPlayerTalkDataSize);
		gPlayerTalkSfx = UINT32_MAX;
		nAudioLoadSlot = -1;
		nAudioLoadAddr = (uintptr)gPlayerTalkData;
		nAudioLoadOffset = m_aSamples[nSample].nOffset;
		nAudioLoadSize = m_aSamples[nSample].nSize;
		MemoryBarrier();
		nAudioLoadSample = nSample;
		SetEvent(hAudioLoadEvent);
		return TRUE;
	}
#endif
#if defined(_XBOX) && !defined(MASTER)
	uint32 seekT0 = CTimer::GetCurrentTimeInCycles();
#endif
	StopChannelsReading((uintptr)gPlayerTalkData, gPlayerTalkDataSize);
	gPlayerTalkSfx = UINT32_MAX;
	if(fseek(fpSampleDataHandle, m_aSamples[nSample].nOffset, SEEK_SET) != 0)
		return FALSE;
	if(fread(gPlayerTalkData, 1, m_aSamples[nSample].nSize, fpSampleDataHandle) != m_aSamples[nSample].nSize)
		return FALSE;
#if defined(_XBOX) && !defined(MASTER)
	uint32 swapT0 = CTimer::GetCurrentTimeInCycles();
#endif
	SwapPcm16(gPlayerTalkData, m_aSamples[nSample].nSize);
#if defined(_XBOX) && !defined(MASTER)
	{
		uint32 total = AUDIOLOAD_MS(seekT0), swap = AUDIOLOAD_MS(swapT0);
		if(total >= 5)
			debug("audioload: mission audio %d, %u KB took %u ms: seek+read %u, swap %u\n",
				(int)nSample, m_aSamples[nSample].nSize/1024, total, total - swap, swap);
	}
#endif
	gPlayerTalkSfx = nSample;
	return TRUE;
}
#endif

uint8
cSampleManager::IsPedCommentLoaded(uint32 nComment)
{
	ASSERT(nComment < TOTAL_AUDIO_SAMPLES);
	return _GetPedCommentSlot(nComment) >= 0 ? LOADING_STATUS_LOADED : LOADING_STATUS_NOT_LOADED;
}

int32
cSampleManager::_GetPedCommentSlot(uint32 nComment)
{
	for(int32 i = 0; i < 3; i++){
		int32 slot = (int32)nCurrentPedSlot - i - 1;
		if(slot < 0)
			slot += MAX_PEDSFX;
		if((int32)nComment == nPedSlotSfx[slot])
			return slot;
	}
	return -1;
}


bool8
cSampleManager::LoadPedComment(uint32 nComment)
{
	ASSERT(nComment < TOTAL_AUDIO_SAMPLES);
	if(CTimer::GetIsCodePaused())
		return FALSE;
	// no talking peds during cutscenes or the game end
	if(MusicManager.IsInitialised() && MusicManager.GetMusicMode() == MUSICMODE_CUTSCENE)
		return FALSE;
	// A comment bigger than a slot would run off its end (see sampman_oal.cpp).
	if(m_aSamples[nComment].nSize > PED_BLOCKSIZE)
		return FALSE;

#ifdef _XBOX
	// One at a time. A second comment while this one is in flight is simply not taken; the queue
	// asks again next frame, as it does for one that has not arrived yet.
	if(nAudioLoadSample != NO_SAMPLE)
		return FALSE;
	if(StartAudioLoadThread()){
		uintptr slotAddr = nSampleBankMemoryStartAddress[SFX_BANK_PED_COMMENTS] + PED_BLOCKSIZE*nCurrentPedSlot;
		// Stays here: it touches the XAudio2 voices, which belong to this thread.
		StopChannelsReading(slotAddr, PED_BLOCKSIZE);
		nPedSlotSfx[nCurrentPedSlot] = NO_SAMPLE;
		nAudioLoadSlot = nCurrentPedSlot;
		nAudioLoadAddr = slotAddr;
		nAudioLoadOffset = m_aSamples[nComment].nOffset;
		nAudioLoadSize = m_aSamples[nComment].nSize;
		if(++nCurrentPedSlot >= MAX_PEDSFX)
			nCurrentPedSlot = 0;
		MemoryBarrier();
		nAudioLoadSample = nComment;
		SetEvent(hAudioLoadEvent);
		return TRUE;
	}
#endif
	uintptr slotAddr = nSampleBankMemoryStartAddress[SFX_BANK_PED_COMMENTS] + PED_BLOCKSIZE*nCurrentPedSlot;
#if defined(_XBOX) && !defined(MASTER)
	uint32 seekT0 = CTimer::GetCurrentTimeInCycles();
#endif
	StopChannelsReading(slotAddr, PED_BLOCKSIZE);
	nPedSlotSfx[nCurrentPedSlot] = NO_SAMPLE;
	if(fseek(fpSampleDataHandle, m_aSamples[nComment].nOffset, SEEK_SET) != 0)
		return FALSE;
#if defined(_XBOX) && !defined(MASTER)
	uint32 readT0 = CTimer::GetCurrentTimeInCycles();
#endif
	if(fread((void*)slotAddr, 1, m_aSamples[nComment].nSize, fpSampleDataHandle) != m_aSamples[nComment].nSize)
		return FALSE;
#if defined(_XBOX) && !defined(MASTER)
	uint32 swapT0 = CTimer::GetCurrentTimeInCycles();
#endif
	SwapPcm16((void*)slotAddr, m_aSamples[nComment].nSize);
#if defined(_XBOX) && !defined(MASTER)
	{
		uint32 total = AUDIOLOAD_MS(seekT0), swap = AUDIOLOAD_MS(swapT0);
		(void)readT0;
		if(total >= 5)
			debug("audioload: ped comment %d, %u KB took %u ms: seek+read %u, swap %u\n",
				(int)nComment, m_aSamples[nComment].nSize/1024, total, total - swap, swap);
	}
#endif
	nPedSlotSfx[nCurrentPedSlot] = nComment;
	if(++nCurrentPedSlot >= MAX_PEDSFX)
		nCurrentPedSlot = 0;
	return TRUE;
}

int32
cSampleManager::GetBankContainingSound(uint32 offset)
{
	if(offset >= BankStartOffset[SFX_BANK_PED_COMMENTS])
		return SFX_BANK_PED_COMMENTS;
	if(offset >= BankStartOffset[SFX_BANK_0])
		return SFX_BANK_0;
	return INVALID_SFX_BANK;
}

uint32
cSampleManager::GetSampleBaseFrequency(uint32 nSample)
{
	ASSERT(nSample < TOTAL_AUDIO_SAMPLES);
	return m_aSamples[nSample].nFrequency;
}

uint32
cSampleManager::GetSampleLoopStartOffset(uint32 nSample)
{
	ASSERT(nSample < TOTAL_AUDIO_SAMPLES);
	return m_aSamples[nSample].nLoopStart;
}

int32
cSampleManager::GetSampleLoopEndOffset(uint32 nSample)
{
	ASSERT(nSample < TOTAL_AUDIO_SAMPLES);
	return m_aSamples[nSample].nLoopEnd;
}

uint32
cSampleManager::GetSampleLength(uint32 nSample)
{
	ASSERT(nSample < TOTAL_AUDIO_SAMPLES);
	return m_aSamples[nSample].nSize / sizeof(uint16);
}

// How much reverb the place the listener stands in deserves, from the distances the audio manager
// measured to the walls and the ceiling around them - sampman_oal.cpp's arithmetic, which is the
// reference this port is compared against. Returns TRUE when the answer changed, which is what tells
// the caller to go round the channels again.
bool8 cSampleManager::UpdateReverb(void)
{
	if(pReverbVoice == nil)
		return FALSE;

	if(AudioManager.m_FrameCounter & 15)
		return FALSE;

	float fRatio = 0.0f;

#ifdef AUDIO_REFLECTIONS
#define MIN_DIST 0.5f
#define CALCULATE_RATIO(value, maxDist, maxRatio) (value > MIN_DIST && value < maxDist ? value / maxDist * maxRatio : 0)

	fRatio += CALCULATE_RATIO(AudioManager.m_afReflectionsDistances[REFLECTION_CEIL_NORTH], 10.0f, 1/2.f);
	fRatio += CALCULATE_RATIO(AudioManager.m_afReflectionsDistances[REFLECTION_CEIL_SOUTH], 10.0f, 1/2.f);
	fRatio += CALCULATE_RATIO(AudioManager.m_afReflectionsDistances[REFLECTION_CEIL_WEST], 10.0f, 1/2.f);
	fRatio += CALCULATE_RATIO(AudioManager.m_afReflectionsDistances[REFLECTION_CEIL_EAST], 10.0f, 1/2.f);

	fRatio += CALCULATE_RATIO((AudioManager.m_afReflectionsDistances[REFLECTION_NORTH] + AudioManager.m_afReflectionsDistances[REFLECTION_SOUTH]) / 2.f, 4.0f, 1/3.f);
	fRatio += CALCULATE_RATIO((AudioManager.m_afReflectionsDistances[REFLECTION_WEST] + AudioManager.m_afReflectionsDistances[REFLECTION_EAST]) / 2.f, 4.0f, 1/3.f);

#undef CALCULATE_RATIO
#undef MIN_DIST
#endif

	fRatio = Clamp(fRatio, 0.0f, 0.6f);

	if(fRatio == _fPrevReverbRatio)
		return FALSE;
	_fPrevReverbRatio = fRatio;

	// The EAX 3 path of the original (sampman_oal.cpp and sampman_miles.cpp, usingEAX3): the
	// enclosure, stretched by 1.67 so the most enclosed places reach the far room, slides the
	// environment, and the sends are 0.75 of it.
	float room = Min(fRatio * 1.67f, 1.0f);
	SetReverbRoom(room);
	_fEffectsLevel = Min(room * 0.75f, 1.0f);

	// And the room follows the sounds already playing. The game only sets a channel's send when it
	// asks for it: the generic channels every frame, but the player's own engine once, when it
	// starts - so a car started in the street stayed dry all the way down into a car park, and one
	// started in a car park kept the echo out on the road. Vanilla does the same (on OpenAL's EFX
	// path too); here every channel that wants reverb moves with the room instead. An improvement
	// over the original the owner asked for, 2026-09-13: same room, same levels, only on time.
	for(int32 i = 0; i < NUM_CHANNELS; i++)
		if(aChannel[i].reverb && aChannel[i].voice)
			ApplySend(aChannel[i]);
	return TRUE;
}

#ifndef MASTER
void
cSampleManager::SetReverbTestRoom(float room, const char *tweaks)
{
	// tweaks: ",Name=value,Name~offset..." up to the next blank, as verbtest's file has them
	nReverbTweaks = 0;
	fReverbSendTweak = 1.0f;
	fReverbLowCutTweak = fReverbLowCutQTweak = fReverbCrossTweak = -1.0f;
	while(*tweaks == ','){
		tweaks++;
		int len = 0;
		while(tweaks[len] && tweaks[len] != '=' && tweaks[len] != '~' && tweaks[len] != ' ')
			len++;
		char op = tweaks[len];
		if(op != '=' && op != '~')
			break;
		char *end;
		float v = (float)strtod(tweaks + len + 1, &end);
		if(len == 4 && strncmp(tweaks, "Send", 4) == 0)
			fReverbSendTweak = (float)pow(10.0, v / 20.0);
		else if(len == 6 && strncmp(tweaks, "LowCut", 6) == 0)
			fReverbLowCutTweak = v;
		else if(len == 7 && strncmp(tweaks, "LowCutQ", 7) == 0)
			fReverbLowCutQTweak = v;
		else if(len == 5 && strncmp(tweaks, "Cross", 5) == 0)
			fReverbCrossTweak = v;
		else{
			int f;
			for(f = 0; f < (int)ARRAY_SIZE(aReverbFields); f++)
				if(strlen(aReverbFields[f].name) == (size_t)len && strncmp(aReverbFields[f].name, tweaks, len) == 0)
					break;
			if(f == (int)ARRAY_SIZE(aReverbFields) || nReverbTweaks == (int)ARRAY_SIZE(aReverbTweaks))
				debug("verbtest: no tweak %.*s\n", len, tweaks);
			else{
				aReverbTweaks[nReverbTweaks].field = f;
				aReverbTweaks[nReverbTweaks].offset = op == '~';
				aReverbTweaks[nReverbTweaks].value = v;
				nReverbTweaks++;
			}
		}
		tweaks = end;
	}
	SetReverbRoom(room);
	_fEffectsLevel = Min(room * 0.75f, 1.0f);
}
#endif

void
cSampleManager::SetChannelReverbFlag(uint32 nChannel, bool8 nReverbFlag)
{
	ASSERT(nChannel < NUM_CHANNELS);
	if(pReverbVoice == nil || aChannel[nChannel].voice == nil)
		return;
	aChannel[nChannel].reverb = nReverbFlag != FALSE;
	ApplySend(aChannel[nChannel]);
}

bool8
cSampleManager::InitialiseChannel(uint32 nChannel, uint32 nSfx, uint8 nBank)
{
	ASSERT(nChannel < NUM_CHANNELS);
	uintptr addr;
	if(nSfx < SAMPLEBANK_MAX){
		if(!IsSampleBankLoaded(nBank))
			return FALSE;
		addr = nSampleBankMemoryStartAddress[nBank] + m_aSamples[nSfx].nOffset - m_aSamples[BankStartOffset[nBank]].nOffset;
	}
#ifdef FIX_BUGS
	else if(nSfx >= PLAYER_COMMENTS_START && nSfx <= PLAYER_COMMENTS_END){
		if(!IsMissionAudioLoaded(MISSION_AUDIO_PLAYER_COMMENT, nSfx))
			return FALSE;
		addr = (uintptr)gPlayerTalkData;
	}
#endif
	else{
		int32 slot = _GetPedCommentSlot(nSfx);
		if(slot < 0)
			return FALSE;
		addr = nSampleBankMemoryStartAddress[SFX_BANK_PED_COMMENTS] + PED_BLOCKSIZE*slot;
	}

	tXChannel &c = aChannel[nChannel];
	if(c.voice == nil)
		return FALSE;
	if(GetChannelUsedFlag(nChannel))
		StopChannel(nChannel);
	ResetChannel(nChannel);
	c.data = (uint8*)addr;
	c.size = m_aSamples[nSfx].nSize;
	c.baseFreq = m_aSamples[nSfx].nFrequency;
	c.voice->SetFrequencyRatio(Min(c.baseFreq / (float)VOICE_RATE, MAX_FREQ_RATIO));
	return TRUE;
}

void
cSampleManager::SetChannelEmittingVolume(uint32 nChannel, uint32 nVolume)
{
	ASSERT(nChannel < MAXCHANNELS);
	nChannelVolume[nChannel] = Min(nVolume, (uint32)MAX_VOLUME);
	if(MusicManager.GetMusicMode() == MUSICMODE_CUTSCENE){
		if(MusicManager.GetCurrentTrack() == STREAMED_SOUND_CUTSCENE_FINALE)
			nChannelVolume[nChannel] = 0;
		else
			nChannelVolume[nChannel] >>= 2;
	}
	aChannel[nChannel].gain = (m_nEffectsFadeVolume*nChannelVolume[nChannel]*m_nEffectsVolume >> 14) / (float)MAX_VOLUME;
	ApplyMix(aChannel[nChannel]);
}

void
cSampleManager::SetChannel3DPosition(uint32 nChannel, float fX, float fY, float fZ)
{
	ASSERT(nChannel < MAXCHANNELS);
	tXChannel &c = aChannel[nChannel];
	c.pos[0] = -fX;	// as sampman_oal.cpp hands it to OpenAL
	c.pos[1] = fY;
	c.pos[2] = fZ;
	c.is3D = true;
	ApplyMix(c);
}

void
cSampleManager::SetChannel3DDistances(uint32 nChannel, float fMax, float fMin)
{
	ASSERT(nChannel < MAXCHANNELS);
	tXChannel &c = aChannel[nChannel];
	c.maxDist = fMax;
	c.minDist = fMin;
	c.is3D = true;
	ApplyMix(c);
}

void
cSampleManager::SetChannelVolume(uint32 nChannel, uint32 nVolume)
{
	ASSERT(nChannel >= MAXCHANNELS);
	ASSERT(nChannel < NUM_CHANNELS);
	if(nChannel != CHANNEL_POLICE_RADIO)
		return;
	uint32 vol = Min(nVolume, (uint32)MAX_VOLUME);
	nChannelVolume[nChannel] = vol;
	if(MusicManager.GetMusicMode() == MUSICMODE_CUTSCENE){
		if(MusicManager.GetCurrentTrack() == STREAMED_SOUND_CUTSCENE_FINALE)
			nChannelVolume[nChannel] = 0;
		else
			nChannelVolume[nChannel] >>= 2;
	}
	aChannel[nChannel].gain = (m_nEffectsFadeVolume*vol*m_nEffectsVolume >> 14) / (float)MAX_VOLUME;
	ApplyMix(aChannel[nChannel]);
}

void
cSampleManager::SetChannelPan(uint32 nChannel, uint32 nPan)
{
	ASSERT(nChannel >= MAXCHANNELS);
	ASSERT(nChannel < NUM_CHANNELS);
	if(nChannel != CHANNEL_POLICE_RADIO)
		return;
	aChannel[nChannel].pan = (uint8)Min(nPan, (uint32)127);
	aChannel[nChannel].is3D = false;
	ApplyMix(aChannel[nChannel]);
}

void
cSampleManager::SetChannelFrequency(uint32 nChannel, uint32 nFreq)
{
	ASSERT(nChannel < NUM_CHANNELS);
	if(aChannel[nChannel].voice)
		aChannel[nChannel].voice->SetFrequencyRatio(Max(Min(nFreq / (float)VOICE_RATE, MAX_FREQ_RATIO), 0.001f));
}

void
cSampleManager::SetChannelLoopPoints(uint32 nChannel, uint32 nLoopStart, int32 nLoopEnd)
{
	ASSERT(nChannel < NUM_CHANNELS);
	aChannel[nChannel].loopStart = nLoopStart / (DIGITALBITS / 8);
	aChannel[nChannel].loopEnd = nLoopEnd / (DIGITALBITS / 8);
}

void
cSampleManager::SetChannelLoopCount(uint32 nChannel, uint32 nLoopCount)
{
	ASSERT(nChannel < NUM_CHANNELS);
	// 1 plays once; anything else loops until the game stops it, as with OpenAL
	aChannel[nChannel].loop = nLoopCount != 1;
}

bool8
cSampleManager::GetChannelUsedFlag(uint32 nChannel)
{
	ASSERT(nChannel < NUM_CHANNELS);
	tXChannel &c = aChannel[nChannel];
	if(!c.playing || c.voice == nil)
		return FALSE;
	XAUDIO2_VOICE_STATE state;
	c.voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
	return state.BuffersQueued != 0;
}

void
cSampleManager::StartChannel(uint32 nChannel)
{
	ASSERT(nChannel < NUM_CHANNELS);
	tXChannel &c = aChannel[nChannel];
	if(c.voice == nil || c.data == nil || c.size < 2)
		return;
	c.voice->Stop(0);
	c.voice->FlushSourceBuffers();

	XAUDIO2_BUFFER buffer;
	memset(&buffer, 0, sizeof(buffer));
	buffer.AudioBytes = c.size & ~1;
	buffer.pAudioData = c.data;
	if(c.loop){
		buffer.LoopCount = XAUDIO2_LOOP_INFINITE;
		// OpenAL got loop points only for a loop start past 0; otherwise the whole sample loops
		int32 frames = buffer.AudioBytes / 2;
		if(c.loopStart > 0 && c.loopStart < frames){
			buffer.LoopBegin = c.loopStart;
			if(c.loopEnd > c.loopStart && c.loopEnd < frames)
				buffer.LoopLength = c.loopEnd - c.loopStart;
		}
	}
	if(FAILED(c.voice->SubmitSourceBuffer(&buffer)))
		return;
	ApplyMix(c);
	c.voice->Start(0);
	c.playing = true;
}

void
cSampleManager::StopChannel(uint32 nChannel)
{
	ASSERT(nChannel < NUM_CHANNELS);
	tXChannel &c = aChannel[nChannel];
	if(c.voice){
		c.voice->Stop(0);
		c.voice->FlushSourceBuffers();
	}
	c.playing = false;
}

static void
_FindMP3s(void)
{
	WIN32_FIND_DATA fd;
	HANDLE hFind = FindFirstFile(MP3_DIRECTORY "*", &fd);
	if(hFind == INVALID_HANDLE_VALUE)
		return;
	DWORD t0 = GetTickCount();
	CXStream probe;
	uint32 capacity = 0;
	do{
		if(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			continue;
		char path[MAX_PATH];
		_snprintf(path, sizeof(path), MP3_DIRECTORY "%s", fd.cFileName);
		path[sizeof(path) - 1] = '\0';
		uint32 length = probe.OpenDecoder(path) ? probe.LengthMs() : 0;
		probe.Close();
		if(length == 0){
			debug("sampman: %s - NOT A VALID MP3\n", path);
			continue;	// a length of 0 would also divide by zero in the random start below
		}
		if(nNumMP3s == capacity){
			capacity = capacity ? capacity * 2 : 32;
			tMP3Entry *grown = (tMP3Entry*)realloc(aMP3Entries, capacity * sizeof(tMP3Entry));
			if(grown == nil)
				break;
			aMP3Entries = grown;
		}
		debug("sampman: %s, %d ms\n", path, length);
		strncpy(aMP3Entries[nNumMP3s].aFilename, fd.cFileName, MAX_PATH - 1);
		aMP3Entries[nNumMP3s].aFilename[MAX_PATH - 1] = '\0';
		aMP3Entries[nNumMP3s].nTrackLength = length;
		nNumMP3s++;
	}while(FindNextFile(hFind, &fd));
	FindClose(hFind);
	debug("sampman: %d MP3s in " MP3_DIRECTORY ", measured in %d ms\n", nNumMP3s, GetTickCount() - t0);
}

// Lays the files end to end and picks where the station starts, as sampman_oal.cpp does.
static void
_InitMP3Station(void)
{
	nNumMP3s = 0;
	_FindMP3s();
	_CurMP3Pos = 0;
	_bIsMp3Active = FALSE;
	if(nNumMP3s == 0)
		return;
	nStreamLength[STREAMED_SOUND_RADIO_MP3_PLAYER] = 0;
	for(uint32 i = 0; i < nNumMP3s; i++){
		aMP3Entries[i].nTrackStreamPos = nStreamLength[STREAMED_SOUND_RADIO_MP3_PLAYER];
		nStreamLength[STREAMED_SOUND_RADIO_MP3_PLAYER] += aMP3Entries[i].nTrackLength;
	}
	time_t t = time(nil);
	tm *localtm = t == -1 ? nil : localtime(&t);
	int32 randval = localtm ? localtm->tm_sec * localtm->tm_min : AudioManager.m_anRandomTable[1];
	_CurMP3Index = randval % nNumMP3s;
	uint32 length = aMP3Entries[_CurMP3Index].nTrackLength;
	if(localtm && localtm->tm_sec > 0){
		int32 s = localtm->tm_sec;
		_CurMP3Pos = s*s*s*s*s*s*s*s % length;
	}else
		_CurMP3Pos = AudioManager.m_anRandomTable[0] % length;
}

// The file a station position falls in, and the position within it; the first file from its top otherwise.
static void
_GetMP3PosFromStreamPos(uint32 *pPosition)
{
	for(_CurMP3Index = 0; _CurMP3Index < nNumMP3s; _CurMP3Index++){
		tMP3Entry &e = aMP3Entries[_CurMP3Index];
		if(*pPosition >= e.nTrackStreamPos && *pPosition < e.nTrackStreamPos + e.nTrackLength){
			*pPosition -= e.nTrackStreamPos;
			_CurMP3Pos = *pPosition;
			return;
		}
	}
	*pPosition = 0;
	_CurMP3Index = 0;
	_CurMP3Pos = 0;
}

// sampman_oal.cpp's walk: the station's first start picks up the file and place the radio position
// falls in; each start after that, while the station plays, is the next file, since a stream plays once
// and the music manager starts the station again when a file ends. A file that will not open is passed over.
static bool
_StartMP3Station(CXStream &stream, uint32 nPos)
{
	for(uint32 i = 0; i < nNumMP3s; i++){
		uint32 position = 0;
		if(!_bIsMp3Active && i == 0){
			position = nPos > nStreamLength[STREAMED_SOUND_RADIO_MP3_PLAYER] ? 0 : nPos;
			_GetMP3PosFromStreamPos(&position);
		}else{
			if(++_CurMP3Index >= nNumMP3s)
				_CurMP3Index = 0;
			_CurMP3Pos = 0;
		}
		char path[MAX_PATH];
		_snprintf(path, sizeof(path), MP3_DIRECTORY "%s", aMP3Entries[_CurMP3Index].aFilename);
		path[sizeof(path) - 1] = '\0';
		if(stream.Open(path)){
			stream.loop = false;
			if(position != 0)
				stream.SeekMs(position);
			stream.Start();
			_bIsMp3Active = TRUE;
			return true;
		}
		_bIsMp3Active = FALSE;
	}
	return false;
}

// The PC names only: PS2_AUDIO_PATHS tries .VB files first, and the PC data has none.
// A rooted path, \AUDIO\WILD.ADF for game:\AUDIO\WILD.ADF. A relative one goes by xenon_crt's
// current directory, which the main thread moves (SetDir("TEXT") for a mission's text, userfiles
// for the settings) while a stream thread opens a file.
static bool
OpenTrack(CXStream &stream, tTrack nFile)
{
	char path[64];
	_snprintf(path, sizeof(path), "\\%s", StreamedNameTable[nFile]);
	path[sizeof(path) - 1] = '\0';
	return stream.Open(path);
}

// What StartStreamedFile does, on the stream thread.
static void
StartTrack(CXStream &stream, int32 nStream, tTrack nFile, uint32 nPos, bool loop)
{
	if(nFile == STREAMED_SOUND_RADIO_MP3_PLAYER){
		if(_StartMP3Station(stream, nPos))
			return;
		// No MP3s, or none that opens: track 0 instead, as sampman_oal.cpp falls back, at the
		// position asked for only when there was no list to walk.
		nFile = 0;
		if(nNumMP3s != 0)
			nPos = 0;
	}else if(nStream == 0)
		_bIsMp3Active = FALSE;	// another station now: the next MP3 start goes by the radio position again
	if(!OpenTrack(stream, nFile))
		return;
	stream.loop = loop;
	if(nPos != 0)
		stream.SeekMs(nPos);
	stream.Start();
}

static DWORD WINAPI
StreamThread(LPVOID param)
{
	int32 i = (int32)(uintptr)param;
	while(!bStreamThreadQuit){
		// A request wakes it at once; every 10 ms keeps a playing stream's quarter-second buffers full.
		CXStream &stream = aStream[i];
		WaitForSingleObject(hStreamEvent[i], stream.IsOpen() && stream.started && !stream.paused ? 10 : INFINITE);
		tStreamControl &c = aStreamControl[i];
		EnterCriticalSection(&gStreamLock);
		tStreamControl r = c;
		c.todo = STREAM_KEEP;
		c.startPreloaded = c.stopped = c.mixChanged = false;
		LeaveCriticalSection(&gStreamLock);

		DWORD t0 = GetTickCount();
		bool wasOpen = stream.IsOpen();
		if(r.mixChanged){	// before an open, whose CreateVoice sets them
			stream.gain = r.gain;
			memcpy(stream.mix, r.mix, sizeof(stream.mix));
			stream.ApplyMix();
		}
		if(r.stopped && i == 0)
			_bIsMp3Active = FALSE;
		if(r.todo == STREAM_CLOSE)
			stream.Close();
		else if(r.todo == STREAM_PRELOAD){
			if(OpenTrack(stream, r.track))
				stream.Prime();
		}
		else if(r.todo == STREAM_START)
			StartTrack(stream, i, r.track, r.pos, r.loop);
		if(r.startPreloaded && stream.IsOpen()){
			if(!stream.primed || stream.started){
				if(stream.started)
					stream.Flush();
				stream.SeekMs(0);
			}
			stream.Start();
		}
		if(r.todo == STREAM_PRELOAD || r.todo == STREAM_START || r.startPreloaded || r.todo == STREAM_CLOSE && wasOpen)
			debug("sampman: stream %d %s in %d ms\n", i, r.todo == STREAM_CLOSE ? "closed" :
				r.todo == STREAM_PRELOAD && !r.startPreloaded ? "preloaded" : "started", GetTickCount() - t0);
		stream.SetPause(r.paused);
		stream.Update();

		// The MP3 Player's position is in the station, all its files end to end.
		uint32 pos = stream.GetPosMs();
		if(i == 0 && _bIsMp3Active && _CurMP3Index < nNumMP3s)
			pos += aMP3Entries[_CurMP3Index].nTrackStreamPos;
		EnterCriticalSection(&gStreamLock);
		c.served = r.requests;
		c.isOpen = stream.IsOpen();
		c.playing = stream.IsPlaying();
		c.posMs = pos;
		if(i == 0){
			c.mp3Active = _bIsMp3Active != FALSE;
			c.mp3NextPos = _bIsMp3Active && nNumMP3s ? aMP3Entries[(_CurMP3Index + 1) % nNumMP3s].nTrackStreamPos : 0;
		}
		LeaveCriticalSection(&gStreamLock);
	}
	return 0;
}

static void
StopStreamThreads(void)
{
	if(!bStreamThreads)
		return;
	bStreamThreadQuit = true;
	for(int32 i = 0; i < MAX_STREAMS; i++){
		if(hStreamThread[i]){
			SetEvent(hStreamEvent[i]);
			WaitForSingleObject(hStreamThread[i], INFINITE);
			CloseHandle(hStreamThread[i]);
		}
		if(hStreamEvent[i])
			CloseHandle(hStreamEvent[i]);
		hStreamThread[i] = hStreamEvent[i] = nil;
	}
	DeleteCriticalSection(&gStreamLock);
	bStreamThreads = false;
}

static bool
StartStreamThreads(void)
{
	memset(aStreamControl, 0, sizeof(aStreamControl));
	for(int32 i = 0; i < MAX_STREAMS; i++)
		aStreamControl[i].gain = aStreamControl[i].mix[0] = aStreamControl[i].mix[3] = 1.0f;
	InitializeCriticalSection(&gStreamLock);
	bStreamThreadQuit = false;
	bStreamThreads = true;	// from here StopStreamThreads undoes it all
	for(int32 i = 0; i < MAX_STREAMS; i++){
		hStreamEvent[i] = CreateEvent(nil, FALSE, FALSE, nil);
		// minimp3 decodes a frame with about 16 KB of scratch on the stack
		hStreamThread[i] = hStreamEvent[i] ? CreateThread(nil, 128*1024, StreamThread, (LPVOID)(uintptr)i, CREATE_SUSPENDED, nil) : nil;
		if(hStreamThread[i] == nil){
			StopStreamThreads();
			return false;
		}
#ifdef _XBOX
		// A new thread runs on its creator's hardware thread. The game has 0, CdStream 2, and XAudio2's
		// own processing 4 and 5 (XAUDIO2_DEFAULT_PROCESSOR); 1 would share the game's core.
		XSetThreadProcessor(hStreamThread[i], 3);
#endif
		ResumeThread(hStreamThread[i]);
	}
	return true;
}

// A request that changes what the stream plays, under gStreamLock. It plays unpaused, as a new file
// or a start of CXStream does.
static void
StreamRequest(tStreamControl &c, bool playing, uint32 pos)
{
	c.requests++;
	c.wantPlaying = playing;
	c.wantPos = pos;
	c.paused = false;
	SetEvent(hStreamEvent[&c - aStreamControl]);
}

void
cSampleManager::PreloadStreamedFile(tTrack nFile, uint8 nStream)
{
	ASSERT(nStream < MAX_STREAMS);
	if(nFile >= TOTAL_STREAMED_SOUNDS || !bStreamThreads)
		return;
	tStreamControl &c = aStreamControl[nStream];
	EnterCriticalSection(&gStreamLock);
	c.todo = STREAM_PRELOAD;
	c.track = nFile;
	c.startPreloaded = false;
	c.wantOpen = true;
	StreamRequest(c, false, 0);
	LeaveCriticalSection(&gStreamLock);
}

void
cSampleManager::PauseStream(bool8 nPauseFlag, uint8 nStream)
{
	ASSERT(nStream < MAX_STREAMS);
	if(!bStreamThreads)
		return;
	EnterCriticalSection(&gStreamLock);
	aStreamControl[nStream].paused = nPauseFlag != FALSE;
	LeaveCriticalSection(&gStreamLock);
	SetEvent(hStreamEvent[nStream]);
}

void
cSampleManager::StartPreloadedStreamedFile(uint8 nStream)
{
	ASSERT(nStream < MAX_STREAMS);
	if(!bStreamThreads)
		return;
	tStreamControl &c = aStreamControl[nStream];
	// A preloaded track starts with something on screen: cutscene music with the cutscene's clock,
	// mission speech with its subtitle. A preload the thread has not finished is waited for here,
	// where the old code waited for it in PreloadStreamedFile; else the sound would run behind.
	for(DWORD t0 = GetTickCount(); GetTickCount() - t0 < 5000; Sleep(1)){
		EnterCriticalSection(&gStreamLock);
		bool served = c.served == c.requests;
		LeaveCriticalSection(&gStreamLock);
		if(served)
			break;
	}
	EnterCriticalSection(&gStreamLock);
	bool open = c.served == c.requests ? c.isOpen : c.wantOpen;
	c.startPreloaded = true;
	StreamRequest(c, open, 0);
	LeaveCriticalSection(&gStreamLock);
}

// TRUE for any track: the file opens on the stream thread, and IsStreamPlaying turns FALSE if it
// would not. The game does not look at the result.
bool8
cSampleManager::StartStreamedFile(tTrack nFile, uint32 nPos, uint8 nStream)
{
	ASSERT(nStream < MAX_STREAMS);
	if(nFile >= TOTAL_STREAMED_SOUNDS || !bStreamThreads)
		return FALSE;
	tStreamControl &c = aStreamControl[nStream];
	EnterCriticalSection(&gStreamLock);
	// The MP3 Player station moving on to its next file: the old code answered that file's place
	// in the station right away, and a retune in the meantime saves it.
	uint32 wantPos = nPos;
	if(nFile == STREAMED_SOUND_RADIO_MP3_PLAYER && nStream == 0 && c.mp3Active && !c.stopped)
		wantPos = c.mp3NextPos;
	c.todo = STREAM_START;
	c.track = nFile;
	c.pos = nPos;
	c.loop = nStreamLoopedFlag[nStream] != FALSE;
	c.startPreloaded = false;
	c.wantOpen = true;
	StreamRequest(c, true, wantPos);
	LeaveCriticalSection(&gStreamLock);
	nStreamLoopedFlag[nStream] = TRUE;
	return TRUE;
}

void
cSampleManager::StopStreamedFile(uint8 nStream)
{
	ASSERT(nStream < MAX_STREAMS);
	if(!bStreamThreads)
		return;
	tStreamControl &c = aStreamControl[nStream];
	EnterCriticalSection(&gStreamLock);
	c.todo = STREAM_CLOSE;
	c.startPreloaded = false;
	c.stopped = true;
	c.wantOpen = false;
	StreamRequest(c, false, 0);
	LeaveCriticalSection(&gStreamLock);
}

int32
cSampleManager::GetStreamedFilePosition(uint8 nStream)
{
	ASSERT(nStream < MAX_STREAMS);
	if(!bStreamThreads)
		return 0;
	tStreamControl &c = aStreamControl[nStream];
	EnterCriticalSection(&gStreamLock);
	uint32 pos = c.served == c.requests ? c.posMs : c.wantPos;
	LeaveCriticalSection(&gStreamLock);
	return pos;
}


void
cSampleManager::SetStreamedVolumeAndPan(uint8 nVolume, uint8 nPan, bool8 nEffectFlag, uint8 nStream)
{
	ASSERT(nStream < MAX_STREAMS);
	if(nVolume > MAX_VOLUME)
		nVolume = MAX_VOLUME;
	if(nPan > MAX_VOLUME)
		nPan = MAX_VOLUME;
	float boostMult = 0.0f;	// the MP3 Player station's boost, as sampman_oal.cpp applies it
	if(MusicManager.GetRadioInCar() == USERTRACK && !MusicManager.CheckForMusicInterruptions())
		boostMult = m_nMP3BoostVolume / 64.0f;
	uint32 vol;
	if(nEffectFlag)
		vol = nStream == 1 || nStream == 2 ? 128*nVolume*m_nEffectsVolume >> 14 : m_nEffectsFadeVolume*nVolume*m_nEffectsVolume >> 14;
	else
		vol = m_nMusicFadeVolume*nVolume*(uint32)(m_nMusicVolume*boostMult + m_nMusicVolume) >> 14;
	// No upper clamp: sampman_oal.cpp passes the boosted value straight to AL_GAIN, which openal-soft
	// takes above 1.0, so the MP3 Player's boost really does make the station louder there.
	float gain = vol / (float)MAX_VOLUME;
	// sampman_oal.cpp gives a stream two sources, one per channel, and CStream::SetPan moves only the far
	// one: towards the middle, never past it. openal-soft then pans each by where it sits.
	float mix[4];
	float x = (Clamp((int)nPan - 63, 0, 63) - 63) / 64.0f;
	OpenALPan(x, 0.0f, -Sqrt(1.0f - x*x), &mix[0], &mix[1]);
	x = (Clamp((int)nPan + 64, 64, 127) - 63) / 64.0f;
	OpenALPan(x, 0.0f, -Sqrt(1.0f - x*x), &mix[2], &mix[3]);
	if(!bStreamThreads)
		return;
	tStreamControl &c = aStreamControl[nStream];
	EnterCriticalSection(&gStreamLock);
	c.gain = gain;	// the stream thread sets it within 10 ms
	memcpy(c.mix, mix, sizeof(mix));
	c.mixChanged = true;
	LeaveCriticalSection(&gStreamLock);
	SetEvent(hStreamEvent[nStream]);	// a stream that is paused or not started yet waits forever otherwise
}

int32
cSampleManager::GetStreamedFileLength(uint8 nStream)
{
	// A track id in a uint8, as in sampman_oal.cpp: ids of 256 and above wrap (upstream's).
	return nStreamLength[nStream];
}

bool8
cSampleManager::IsStreamPlaying(uint8 nStream)
{
	ASSERT(nStream < MAX_STREAMS);
	if(!bStreamThreads)
		return FALSE;
	tStreamControl &c = aStreamControl[nStream];
	EnterCriticalSection(&gStreamLock);
	bool playing = c.served == c.requests ? c.playing : c.wantPlaying;
	LeaveCriticalSection(&gStreamLock);
	return playing;
}

void
cSampleManager::SetStreamedFileLoopFlag(bool8 nLoopFlag, uint8 nStream)
{
	ASSERT(nStream < MAX_STREAMS);
	nStreamLoopedFlag[nStream] = nLoopFlag;
}

void
cSampleManager::Service(void)
{
	// the stream thread keeps the streams fed
}

bool8
cSampleManager::InitialiseSampleBanks(void)
{
	FILE *fpSampleDescHandle = fopen(SampleBankDescFilename, "rb");
	if(fpSampleDescHandle == nil){
		debug("sampman: cannot open %s\n", SampleBankDescFilename);
		return FALSE;
	}
	fpSampleDataHandle = fopen(SampleBankDataFilename, "rb");
	if(fpSampleDataHandle == nil){
		debug("sampman: cannot open %s\n", SampleBankDataFilename);
		fclose(fpSampleDescHandle);
		return FALSE;
	}
	fseek(fpSampleDataHandle, 0, SEEK_END);
	int32 nSampleDataEndOffset = ftell(fpSampleDataHandle);
	rewind(fpSampleDataHandle);
	fread(m_aSamples, sizeof(tSample), TOTAL_AUDIO_SAMPLES, fpSampleDescHandle);
	fclose(fpSampleDescHandle);
	rw::memNative32(m_aSamples, sizeof(m_aSamples));	// five 32-bit fields each

	int32 nBank = SFX_BANK_0;
	for(uint32 i = 0; i < TOTAL_AUDIO_SAMPLES && nBank < MAX_SFX_BANKS; i++)
		if(BankStartOffset[nBank] == BankStartOffset[SFX_BANK_0] + i){
			nSampleBankDiscStartOffset[nBank] = m_aSamples[i].nOffset;
			nBank++;
		}
	nSampleBankSize[SFX_BANK_0] = nSampleBankDiscStartOffset[SFX_BANK_PED_COMMENTS] - nSampleBankDiscStartOffset[SFX_BANK_0];
	nSampleBankSize[SFX_BANK_PED_COMMENTS] = nSampleDataEndOffset - nSampleBankDiscStartOffset[SFX_BANK_PED_COMMENTS];
	return TRUE;
}

#endif
