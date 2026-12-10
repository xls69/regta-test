#ifdef _XBOX

// The logo and title movies win.cpp plays through DirectShow before the game starts (movies\Logo.mpg,
// then movies\GTAtitles.mpg): MPEG-1 video with MP2 sound, which vendor/pl_mpeg (MIT) decodes. The
// picture goes into a texture drawn at the movie's own shape in the middle of the screen - the PC
// stretched it over the window, which on a 4:3 monitor was the same thing - and the sound into an
// XAudio2 voice of its own: sampman only starts later, in CGame::InitialiseOnceAfterRW. A pad button
// skips, where any input does on the PC.

#define WITHWINDOWS
#include "common.h"
#include "skeleton.h"
#include "main.h"
#include "Sprite2d.h"
#include <xaudio2.h>

#define PL_MPEG_IMPLEMENTATION
#include "../../../vendor/pl_mpeg/pl_mpeg.h"

enum { MOVIE_SOUND_BUFFERS = 64 };	// more than a quarter of a second of lead time ever queues

static plm_t *plm;
static plm_frame_t *newFrame;		// decoded since the texture was last filled
static CSprite2d movieSprite;
static uint8 *movieTexels;		// the picture in the GPU's byte order, in cached memory
static IXAudio2 *movieAudio;
static IXAudio2MasteringVoice *movieMaster;
static IXAudio2SourceVoice *movieVoice;
static int16 *movieSound[MOVIE_SOUND_BUFFERS];
static int movieNextSound;
static uint32 movieLastMs;
static WORD movieButtons[4];
static uint32 movieShown, movieStartMs;	// pictures put on screen, for the log: does the decoder keep up

static void
MovieVideo(plm_t *, plm_frame_t *frame, void *)
{
	newFrame = frame;
}

static void
MovieAudio(plm_t *, plm_samples_t *samples, void *)
{
	if(movieVoice == nil)
		return;
	XAUDIO2_VOICE_STATE state;
	movieVoice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
	if(state.BuffersQueued >= MOVIE_SOUND_BUFFERS - 1)
		return;	// the oldest buffer, which this one reuses, is still queued
	int16 *out = movieSound[movieNextSound];
	for(uint32 i = 0; i < samples->count*2; i++){
		float s = samples->interleaved[i] * 32767.0f;
		out[i] = (int16)(s > 32767.0f ? 32767.0f : s < -32768.0f ? -32768.0f : s);
	}
	XAUDIO2_BUFFER buffer;
	memset(&buffer, 0, sizeof(buffer));
	buffer.AudioBytes = samples->count * 2 * sizeof(int16);
	buffer.pAudioData = (BYTE*)out;
	if(SUCCEEDED(movieVoice->SubmitSourceBuffer(&buffer)))
		movieNextSound = (movieNextSound + 1) % MOVIE_SOUND_BUFFERS;
}

static bool
OpenSound(int rate)
{
	if(FAILED(XAudio2Create(&movieAudio, 0, XAUDIO2_DEFAULT_PROCESSOR))){
		movieAudio = nil;
		return false;
	}
	if(FAILED(movieAudio->CreateMasteringVoice(&movieMaster))){
		movieMaster = nil;
		return false;
	}
	WAVEFORMATEX format;
	memset(&format, 0, sizeof(format));
	format.wFormatTag = WAVE_FORMAT_PCM;
	format.nChannels = 2;	// pl_mpeg gives two either way
	format.nSamplesPerSec = rate;
	format.wBitsPerSample = 16;
	format.nBlockAlign = 4;
	format.nAvgBytesPerSec = rate * 4;
	if(FAILED(movieAudio->CreateSourceVoice(&movieVoice, &format))){
		movieVoice = nil;
		return false;
	}
	for(int i = 0; i < MOVIE_SOUND_BUFFERS; i++)
		if((movieSound[i] = (int16*)malloc(PLM_AUDIO_SAMPLES_PER_FRAME * 2 * sizeof(int16))) == nil)
			return false;
	movieVoice->Start(0);
	return true;
}

void
XenonMovieClose(void)
{
	if(movieVoice){
		movieVoice->Stop(0);
		movieVoice->DestroyVoice();
		movieVoice = nil;
	}
	if(movieMaster){
		movieMaster->DestroyVoice();
		movieMaster = nil;
	}
	if(movieAudio){
		movieAudio->Release();
		movieAudio = nil;
	}
	for(int i = 0; i < MOVIE_SOUND_BUFFERS; i++){
		free(movieSound[i]);
		movieSound[i] = nil;
	}
	if(plm)
		debug("movie: closed at %.1f of %.1f s after %u ms, %u pictures\n", plm_get_time(plm), plm_get_duration(plm), RsTimer() - movieStartMs, movieShown);
	movieSprite.Delete();
	free(movieTexels);
	movieTexels = nil;
	if(plm){
		plm_destroy(plm);
		plm = nil;
	}
	newFrame = nil;
}

bool
XenonMovieOpen(const char *path)
{
	XenonMovieClose();
	plm = plm_create_with_filename(path);
	if(plm == nil || !plm_has_headers(plm) || plm_get_num_video_streams(plm) == 0){
		debug("movie: %s is not there or not MPEG-1\n", path);
		XenonMovieClose();
		return false;
	}
	int w = plm_get_width(plm), h = plm_get_height(plm);
	movieTexels = (uint8*)malloc(w * h * 4);
	RwRaster *raster = RwRasterCreate(w, h, 32, rwRASTERTYPETEXTURE | rwRASTERFORMAT8888);
	if(movieTexels == nil || raster == nil){
		debug("movie: no memory for a %dx%d picture\n", w, h);
		if(raster)
			RwRasterDestroy(raster);
		XenonMovieClose();
		return false;
	}
	memset(movieTexels, 0xFF, w * h * 4);	// the conversion writes colour only, so alpha stays opaque
	movieSprite.m_pTexture = RwTextureCreate(raster);

	plm_set_loop(plm, FALSE);
	plm_set_video_decode_callback(plm, MovieVideo, nil);
	if(plm_get_num_audio_streams(plm) > 0 && OpenSound(plm_get_samplerate(plm))){
		plm_set_audio_decode_callback(plm, MovieAudio, nil);
		// Decoded this far ahead of the picture. The voice plays what it is given straight away, so this
		// is only how much sound stays queued between two frames, not a delay against the picture.
		plm_set_audio_lead_time(plm, 0.25);
	}else
		plm_set_audio_enabled(plm, FALSE);

	XINPUT_STATE pad;
	for(int i = 0; i < 4; i++)	// a button already held when the movie starts does not skip it
		movieButtons[i] = XInputGetState(i, &pad) == ERROR_SUCCESS ? pad.Gamepad.wButtons : 0;
	movieLastMs = movieStartMs = RsTimer();
	movieShown = 0;
	debug("movie: %s, %dx%d at %.0f fps, sound %d Hz\n", path, w, h, plm_get_framerate(plm), movieVoice ? plm_get_samplerate(plm) : 0);
	return true;
}

// Steps the movie on by the time that has passed and draws its latest picture. False once it has ended
// or a button was pressed: the caller moves on, as win.cpp does on EC_COMPLETE or any input.
// ponytail: paced by the wall clock, not by the sound played; a stall long enough to empty the voice's
// queue would leave the sound behind the picture from then on.
// The blade opens over whatever is on the screen, and a movie kept playing under it with its sound.
// Freeze it instead: the voice stops, and the clock restarts from the resume, or plm_decode would
// have to catch up on every second the player spent in the guide, in one burst.
void
XenonMoviePause(bool pause)
{
	static bool paused;
	if(plm == nil || pause == paused)
		return;
	paused = pause;
	if(movieVoice)
		pause ? movieVoice->Stop(0) : movieVoice->Start(0);
	if(!pause)
		movieLastMs = RsTimer();
}

bool
XenonMovieUpdate(void)
{
	if(plm == nil)
		return false;

	bool skip = false;
	XINPUT_STATE pad;
	for(int i = 0; i < 4; i++){
		WORD buttons = XInputGetState(i, &pad) == ERROR_SUCCESS ? pad.Gamepad.wButtons : 0;
		if(buttons & ~movieButtons[i])
			skip = true;
		movieButtons[i] = buttons;
	}

	uint32 now = RsTimer();
	plm_decode(plm, (now - movieLastMs) / 1000.0);
	movieLastMs = now;

	if(newFrame){
		plm_frame_to_argb(newFrame, movieTexels, newFrame->width * 4);	// A,R,G,B bytes: a big-endian A8R8G8B8 texel
		rw::Raster *raster = (rw::Raster*)RwTextureGetRaster(movieSprite.m_pTexture);
		uint8 *level = raster->lock(0, rw::Raster::LOCKWRITE | rw::Raster::LOCKNOFETCH | rw::Raster::LOCKSWAPPED);
		if(level){
			for(uint32 y = 0; y < newFrame->height; y++)
				XMemCpyStreaming_WriteCombined(level + y * raster->stride, movieTexels + y * newFrame->width * 4, newFrame->width * 4);
			raster->unlock(0);
		}
		newFrame = nil;
		movieShown++;
	}

	RwRGBA black = { 0, 0, 0, 255 };
	RwCameraClear(Scene.camera, &black, rwCAMERACLEARIMAGE | rwCAMERACLEARZ);
	if(RsCameraBeginUpdate(Scene.camera)){
		CSprite2d::SetRecipNearClip();
		CSprite2d::InitPerFrame();
		RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void*)FALSE);
		RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void*)FALSE);
		RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void*)FALSE);
		RwRenderStateSet(rwRENDERSTATETEXTUREFILTER, (void*)rwFILTERLINEAR);
		float w = SCREEN_HEIGHT * plm_get_width(plm) / plm_get_height(plm);
		movieSprite.Draw(CRect((SCREEN_WIDTH - w) / 2.0f, 0.0f, (SCREEN_WIDTH + w) / 2.0f, SCREEN_HEIGHT), CRGBA(255, 255, 255, 255));
		RwCameraEndUpdate(Scene.camera);
		RsCameraShowRaster(Scene.camera);
	}

	return !skip && !plm_has_ended(plm);
}

#endif
