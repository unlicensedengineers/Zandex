/*
 * SDL2 audio driver for Zandex: one audio-manager stream per opened device
 * (<instantos/audio.h>). audio-manager resamples and mixes, so SDL gets the
 * rate it asks for; the format is s16 or f32 (SDL converts anything else) and
 * at most two channels. PlayDevice blocks in ia_write while the ring is full,
 * which paces SDL's audio thread. Output only.
 *
 * Copied into SDL's src/audio/zandex by tools/build-sdl2.sh.
 */
#include "../../SDL_internal.h"

#if defined(__INSTANTOS__)

#include "SDL_audio.h"
#include "SDL_timer.h"
#include "../SDL_audio_c.h"
#include "../SDL_sysaudio.h"

#include <instantos/audio.h>

#define _THIS SDL_AudioDevice *_this

struct SDL_PrivateAudioData
{
    ia_stream stream;
    Uint8 *mixbuf;
    Uint32 frame_bytes;
};

static void ZXAUDIO_WaitDevice(_THIS)
{
    /* PlayDevice waits for room. */
}

static void ZXAUDIO_PlayDevice(_THIS)
{
    struct SDL_PrivateAudioData *h = _this->hidden;
    const Uint32 frames = _this->spec.size / h->frame_bytes;
    long done = ia_write(&h->stream, h->mixbuf, frames, 1);
    if (done < 0) {
        SDL_OpenedAudioDeviceDisconnected(_this);
    }
}

static Uint8 *ZXAUDIO_GetDeviceBuf(_THIS)
{
    return _this->hidden->mixbuf;
}

static void ZXAUDIO_CloseDevice(_THIS)
{
    struct SDL_PrivateAudioData *h = _this->hidden;
    if (h->stream.ring) {
        ia_close(&h->stream);
    }
    SDL_free(h->mixbuf);
    SDL_free(h);
}

static int ZXAUDIO_OpenDevice(_THIS, const char *devname)
{
    struct SDL_PrivateAudioData *h;
    Uint32 format;
    int status;

    (void)devname;
    if (_this->iscapture) {
        return SDL_SetError("zandex: no audio capture");
    }
    h = (struct SDL_PrivateAudioData *)SDL_calloc(1, sizeof(*h));
    if (!h) {
        return SDL_OutOfMemory();
    }
    _this->hidden = h;

    if (SDL_AUDIO_ISFLOAT(_this->spec.format)) {
        _this->spec.format = AUDIO_F32LSB;
        format = IA_FORMAT_F32;
    } else {
        _this->spec.format = AUDIO_S16LSB;
        format = IA_FORMAT_S16;
    }
    if (_this->spec.channels > 2) _this->spec.channels = 2;
    if (_this->spec.channels < 1) _this->spec.channels = 1;
    if (_this->spec.freq < 8000) _this->spec.freq = 8000;
    if (_this->spec.freq > 192000) _this->spec.freq = 192000;
    SDL_CalculateAudioSpec(&_this->spec);

    h->frame_bytes = (SDL_AUDIO_BITSIZE(_this->spec.format) / 8) * _this->spec.channels;
    /* A ring of four of SDL's buffers, at least 100 ms. */
    {
        Uint32 frames = (Uint32)_this->spec.samples * 4;
        const Uint32 least = (Uint32)_this->spec.freq / 10;
        if (frames < least) frames = least;
        status = ia_open(&h->stream, (uint32_t)_this->spec.freq, _this->spec.channels, format, frames);
    }
    if (status != IA_OK) {
        h->stream.ring = NULL;
        return SDL_SetError("zandex: audio-manager refused the stream (%d)", status);
    }
    h->mixbuf = (Uint8 *)SDL_malloc(_this->spec.size);
    if (!h->mixbuf) {
        return SDL_OutOfMemory();
    }
    SDL_memset(h->mixbuf, _this->spec.silence, _this->spec.size);
    return 0;
}

static SDL_bool ZXAUDIO_Init(SDL_AudioDriverImpl *impl)
{
    impl->OpenDevice = ZXAUDIO_OpenDevice;
    impl->WaitDevice = ZXAUDIO_WaitDevice;
    impl->PlayDevice = ZXAUDIO_PlayDevice;
    impl->GetDeviceBuf = ZXAUDIO_GetDeviceBuf;
    impl->CloseDevice = ZXAUDIO_CloseDevice;
    impl->OnlyHasDefaultOutputDevice = SDL_TRUE;
    return SDL_TRUE;
}

AudioBootStrap ZANDEXAUDIO_bootstrap = {
    "zandex", "Zandex audio-manager", ZXAUDIO_Init, SDL_FALSE
};

#endif /* __INSTANTOS__ */
