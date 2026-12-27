/*
 *  audio_sdl.cpp - Audio support, SDL implementation
 *
 *  Basilisk II (C) 1997-2008 Christian Bauer
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#include "sysdeps.h"
#include "cpu_emulation.h"
#include "main.h"
#include "prefs.h"
#include "user_strings.h"
#include "audio.h"
#include "audio_defs.h"

#include <SDL.h>

// SDL3 compatibility helpers
#define SDL_MIX_MAXVOLUME 128
static SDL_AudioDeviceID audio_device = 0;
static SDL_AudioStream *audio_stream = NULL;

#define DEBUG 0
#include "debug.h"

#if defined(BINCUE)
#include "bincue_unix.h"
#endif


#define MAC_MAX_VOLUME 0x0100

// The currently selected audio parameters (indices in audio_sample_rates[] etc. vectors)
static int audio_sample_rate_index = 0;
static int audio_sample_size_index = 0;
static int audio_channel_count_index = 0;

// Global variables
static uint8 silence_byte;							// Byte value to use to fill sound buffers with silence
static uint8 *audio_mix_buf = NULL;
static int audio_volume = SDL_MIX_MAXVOLUME;
static bool audio_mute = false;
static const char *audio_device_name = NULL;		// Optional audio device name (PipeWire/ALSA/PulseAudio)

// Prototypes
void AudioSetDevice(const char *device_name);


/*
 *  Initialization
 */

// Set AudioStatus to reflect current audio stream format
static void set_audio_status_format(void)
{
	AudioStatus.sample_rate = audio_sample_rates[audio_sample_rate_index];
	AudioStatus.sample_size = audio_sample_sizes[audio_sample_size_index];
	AudioStatus.channels = audio_channel_counts[audio_channel_count_index];
}

// Init SDL audio system
static bool open_sdl_audio(void)
{
	// SDL supports a variety of twisted little audio formats, all different
	if (audio_sample_sizes.empty()) {
		audio_sample_rates.push_back(11025 << 16);
		audio_sample_rates.push_back(22050 << 16);
		audio_sample_rates.push_back(44100 << 16);
		audio_sample_sizes.push_back(8);
		audio_sample_sizes.push_back(16);
		audio_channel_counts.push_back(1);
		audio_channel_counts.push_back(2);

		// Default to highest supported values
		audio_sample_rate_index = audio_sample_rates.size() - 1;
		audio_sample_size_index = audio_sample_sizes.size() - 1;
		audio_channel_count_index = audio_channel_counts.size() - 1;
	}

	static SDL_AudioSpec audio_spec;
	memset(&audio_spec, 0, sizeof(audio_spec));
	audio_spec.freq = audio_sample_rates[audio_sample_rate_index] >> 16;
	audio_spec.format = (audio_sample_sizes[audio_sample_size_index] == 8) ? SDL_AUDIO_U8 : SDL_AUDIO_S16BE;
	audio_spec.channels = audio_channel_counts[audio_channel_count_index];

	// Open the audio device, forcing the desired format
	if (audio_device_name) {
		audio_device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &audio_spec);
		if (audio_device == 0) {
			fprintf(stderr, "WARNING: Cannot open audio device '%s': %s\n", audio_device_name, SDL_GetError());
			return false;
		}
	} else {
		audio_device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &audio_spec);
		if (audio_device == 0) {
			fprintf(stderr, "WARNING: Cannot open audio: %s\n", SDL_GetError());
			return false;
		}
	}

	// Create audio stream for feeding data
	audio_stream = SDL_CreateAudioStream(&audio_spec, &audio_spec);
	if (!audio_stream) {
		fprintf(stderr, "WARNING: Cannot create audio stream: %s\n", SDL_GetError());
		SDL_CloseAudioDevice(audio_device);
		audio_device = 0;
		return false;
	}

	// Bind stream to device
	if (!SDL_BindAudioStream(audio_device, audio_stream)) {
		fprintf(stderr, "WARNING: Cannot bind audio stream: %s\n", SDL_GetError());
		SDL_DestroyAudioStream(audio_stream);
		audio_stream = NULL;
		SDL_CloseAudioDevice(audio_device);
		audio_device = 0;
		return false;
	}

#if defined(BINCUE)
	OpenAudio_bincue(audio_spec.freq, audio_spec.format, audio_spec.channels,
	0);
#endif

	const char *driver_name = SDL_GetCurrentAudioDriver();
	printf("Using SDL/%s audio output\n", driver_name ? driver_name : "");
	silence_byte = 0;
	SDL_PauseAudioDevice(audio_device);

	// Sound buffer size = 4096 frames
	audio_frames_per_block = 4096;
	audio_mix_buf = (uint8*)malloc(4096 * audio_spec.channels * SDL_AUDIO_BYTESIZE(audio_spec.format));
	return true;
}

static bool open_audio(void)
{
	// Try to open SDL audio
	if (!open_sdl_audio()) {
		WarningAlert(GetString(STR_NO_AUDIO_WARN));
		return false;
	}

	// Device opened, set AudioStatus
	set_audio_status_format();

	// Everything went fine
	audio_open = true;
	return true;
}

// Set the audio device to use (NULL for default)
void AudioSetDevice(const char *device_name)
{
	audio_device_name = device_name;
}

void AudioInit(void)
{
	// Init audio status and feature flags
	AudioStatus.sample_rate = 44100 << 16;
	AudioStatus.sample_size = 16;
	AudioStatus.channels = 2;
	AudioStatus.mixer = 0;
	AudioStatus.num_sources = 0;
	audio_component_flags = cmpWantsRegisterMessage | kStereoOut | k16BitOut;

	// Sound disabled in prefs? Then do nothing
	if (PrefsFindBool("nosound"))
		return;

	// Initialize SDL audio subsystem (lazy, avoids PulseAudio crash during SDL_Init)
	if (SDL_InitSubSystem(SDL_INIT_AUDIO) == -1) {
		fprintf(stderr, "Could not initialize SDL audio: %s\n", SDL_GetError());
		return;
	}

	// Open and initialize audio device
	open_audio();
}


/*
 *  Deinitialization
 */

static void close_audio(void)
{
	// Close audio device
	if (audio_stream) {
		SDL_UnbindAudioStream(audio_stream);
		SDL_DestroyAudioStream(audio_stream);
		audio_stream = NULL;
	}
	if (audio_device) {
		SDL_CloseAudioDevice(audio_device);
		audio_device = 0;
	}
	free(audio_mix_buf);
	audio_mix_buf = NULL;
	audio_open = false;
}

void AudioExit(void)
{
	// Close audio device
	close_audio();
}


/*
 *  First source added, start audio stream
 */

void audio_enter_stream()
{
}


/*
 *  Last source removed, stop audio stream
 */

void audio_exit_stream()
{
}


/*
 *  Streaming function
 *
 *  SDL3 uses SDL_AudioStream: we feed data via SDL_PutAudioStreamData
 *  instead of a callback. This function is called from AudioInterrupt.
 */

static void feed_audio_stream(void)
{
	if (!audio_stream || !audio_open)
		return;

	if (AudioStatus.num_sources) {
		// Get size of audio data
		uint32 apple_stream_info = ReadMacInt32(audio_data + adatStreamInfo);
		if (apple_stream_info && !audio_mute) {
			int work_size = ReadMacInt32(apple_stream_info + scd_sampleCount) * (AudioStatus.sample_size >> 3) * AudioStatus.channels;
			D(bug("stream: work_size %d\n", work_size));
			int max_size = 4096 * AudioStatus.channels * (AudioStatus.sample_size >> 3);
			if (work_size > max_size)
				work_size = max_size;
			if (work_size == 0)
				return;

			// Copy data to mix buffer and feed to stream
			Mac2Host_memcpy(audio_mix_buf, ReadMacInt32(apple_stream_info + scd_buffer), work_size);
			SDL_PutAudioStreamData(audio_stream, audio_mix_buf, work_size);
			D(bug("stream: data fed\n"));
		}
	}
}


/*
 *  MacOS audio interrupt, read next data block
 */

void AudioInterrupt(void)
{
	D(bug("AudioInterrupt\n"));

	// Get data from apple mixer
	if (AudioStatus.mixer) {
		M68kRegisters r;
		r.a[0] = audio_data + adatStreamInfo;
		r.a[1] = AudioStatus.mixer;
		Execute68k(audio_data + adatGetSourceData, &r);
		D(bug(" GetSourceData() returns %08lx\n", r.d[0]));
	} else
		WriteMacInt32(audio_data + adatStreamInfo, 0);

	// Feed audio data to stream
	feed_audio_stream();
	D(bug("AudioInterrupt done\n"));
}


/*
 *  Set sampling parameters
 *  "index" is an index into the audio_sample_rates[] etc. vectors
 *  It is guaranteed that AudioStatus.num_sources == 0
 */

bool audio_set_sample_rate(int index)
{
	close_audio();
	audio_sample_rate_index = index;
	return open_audio();
}

bool audio_set_sample_size(int index)
{
	close_audio();
	audio_sample_size_index = index;
	return open_audio();
}

bool audio_set_channels(int index)
{
	close_audio();
	audio_channel_count_index = index;
	return open_audio();
}


/*
 *  Get/set volume controls (volume values received/returned have the left channel
 *  volume in the upper 16 bits and the right channel volume in the lower 16 bits;
 *  both volumes are 8.8 fixed point values with 0x0100 meaning "maximum volume"))
 */

bool audio_get_main_mute(void)
{
	return audio_mute;
}

uint32 audio_get_main_volume(void)
{
	uint32 chan = (audio_volume * MAC_MAX_VOLUME / SDL_MIX_MAXVOLUME);
	return (chan << 16) + chan;
}

bool audio_get_speaker_mute(void)
{
	return audio_mute;
}

uint32 audio_get_speaker_volume(void)
{
	return audio_get_main_volume();
}

void audio_set_main_mute(bool mute)
{
	audio_mute = mute;
}

void audio_set_main_volume(uint32 vol)
{
	// We only have one-channel volume right now.
	uint32 avg = ((vol >> 16) + (vol & 0xffff)) / 2;
	if (avg > MAC_MAX_VOLUME)
		avg = MAC_MAX_VOLUME;
	audio_volume = avg * SDL_MIX_MAXVOLUME / MAC_MAX_VOLUME;
}

void audio_set_speaker_mute(bool mute)
{
}

void audio_set_speaker_volume(uint32 vol)
{
}
