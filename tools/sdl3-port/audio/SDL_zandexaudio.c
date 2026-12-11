/*
 * SDL3 audio driver for Zandex: one audio-manager stream per opened playback
 * device (<instantos/audio.h>). audio-manager resamples and mixes, so SDL gets
 * the rate it asks for; the format is s16 or f32 (SDL converts anything else)
 * and at most two channels. PlayDevice blocks in ia_write while the ring is
 * full, which paces SDL's audio thread. Playback only.
 *
 * Copied into SDL's src/audio/zandex by tools/build-sdl3.sh.
 */
#include "SDL_internal.h"

#if defined(__INSTANTOS__)

#include "../SDL_sysaudio.h"

#include <instantos/audio.h>

struct SDL_PrivateAudioData
{
    ia_stream stream;
    bool open;
    Uint8 *mixbuf;
    Uint32 frame_bytes;
};

static bool ZXAUDIO_WaitDevice(SDL_AudioDevice *device)
{
    return true; /* PlayDevice waits for room */
}

static bool ZXAUDIO_PlayDevice(SDL_AudioDevice *device, const Uint8 *buffer, int buflen)
{
    struct SDL_PrivateAudioData *h = device->hidden;
    const Uint32 frames = (Uint32)buflen / h->frame_bytes;
    return ia_write(&h->stream, buffer, frames, 1) >= 0;
}

static Uint8 *ZXAUDIO_GetDeviceBuf(SDL_AudioDevice *device, int *buffer_size)
{
    return device->hidden->mixbuf;
}

static void ZXAUDIO_CloseDevice(SDL_AudioDevice *device)
{
    struct SDL_PrivateAudioData *h = device->hidden;
    if (!h) return;
    if (h->open) {
        ia_drain(&h->stream, 500);
        ia_close(&h->stream);
    }
    SDL_free(h->mixbuf);
    SDL_free(h);
    device->hidden = NULL;
}

static bool ZXAUDIO_OpenDevice(SDL_AudioDevice *device)
{
    struct SDL_PrivateAudioData *h;
    Uint32 format, frames, least;

    if (device->recording) {
        return SDL_SetError("zandex: no audio capture");
    }
    h = (struct SDL_PrivateAudioData *)SDL_calloc(1, sizeof(*h));
    if (!h) {
        return false;
    }
    device->hidden = h;

    if (SDL_AUDIO_ISFLOAT(device->spec.format)) {
        device->spec.format = SDL_AUDIO_F32LE;
        format = IA_FORMAT_F32;
    } else {
        device->spec.format = SDL_AUDIO_S16LE;
        format = IA_FORMAT_S16;
    }
    if (device->spec.channels > 2) device->spec.channels = 2;
    if (device->spec.channels < 1) device->spec.channels = 1;
    if (device->spec.freq < 8000) device->spec.freq = 8000;
    if (device->spec.freq > 192000) device->spec.freq = 192000;
    SDL_UpdatedAudioDeviceFormat(device);

    h->frame_bytes = (Uint32)SDL_AUDIO_FRAMESIZE(device->spec);
    /* A ring of four of SDL's buffers, at least 100 ms. */
    frames = (Uint32)device->sample_frames * 4;
    least = (Uint32)device->spec.freq / 10;
    if (frames < least) frames = least;
    if (ia_open(&h->stream, (uint32_t)device->spec.freq, device->spec.channels, format, frames) != IA_OK) {
        return SDL_SetError("zandex: audio-manager refused the stream");
    }
    h->open = true;
    h->mixbuf = (Uint8 *)SDL_malloc(device->buffer_size);
    if (!h->mixbuf) {
        return false;
    }
    SDL_memset(h->mixbuf, device->silence_value, device->buffer_size);
    return true;
}

static bool ZXAUDIO_Init(SDL_AudioDriverImpl *impl)
{
    impl->OpenDevice = ZXAUDIO_OpenDevice;
    impl->WaitDevice = ZXAUDIO_WaitDevice;
    impl->PlayDevice = ZXAUDIO_PlayDevice;
    impl->GetDeviceBuf = ZXAUDIO_GetDeviceBuf;
    impl->CloseDevice = ZXAUDIO_CloseDevice;
    impl->OnlyHasDefaultPlaybackDevice = true;
    return true;
}

AudioBootStrap ZANDEXAUDIO_bootstrap = {
    "zandex", "Zandex audio-manager", ZXAUDIO_Init, false, false
};

#endif /* __INSTANTOS__ */
