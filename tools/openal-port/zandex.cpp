/*
 * OpenAL Soft backend for Zandex: playback through audio-manager
 * (<instantos/audio.h>), one ia_open stream per device. audio-manager
 * resamples and mixes, so the device keeps the rate OpenAL asks for; the
 * samples are float (or 16-bit when asked), mono or stereo (OpenAL Soft mixes
 * anything wider down to stereo for us, HRTF included). The mixer thread
 * renders one update at a time and blocks in ia_write while the ring is full,
 * which paces it. No capture.
 *
 * Copied into OpenAL Soft's alc/backends by tools/build-openal.sh.
 */
#include "config.h"

#ifdef __INSTANTOS__

#include "zandex.h"

#include <atomic>
#include <cstring>
#include <exception>
#include <string>
#include <thread>
#include <vector>

#include <instantos/audio.h>

#include "althrd_setname.h"
#include "core/device.h"
#include "core/helpers.h"

namespace {

using namespace std::string_view_literals;

[[nodiscard]] constexpr auto GetDeviceName() noexcept { return "Zandex Audio"sv; }

struct ZandexBackend final : BackendBase {
    explicit ZandexBackend(gsl::not_null<DeviceBase*> const device) noexcept : BackendBase{device}
    { }
    ~ZandexBackend() override;

    void mixerProc();

    void open(std::string_view name) override;
    auto reset() -> bool override;
    void start() override;
    void stop() override;

    void closeStream();

    ia_stream mStream{};
    bool mOpen{false};
    std::vector<std::byte> mMixData;
    std::atomic<bool> mKillNow{true};
    std::thread mThread;
};

ZandexBackend::~ZandexBackend()
{
    closeStream();
}

void ZandexBackend::closeStream()
{
    if(mOpen)
    {
        ia_close(&mStream);
        mOpen = false;
    }
}

void ZandexBackend::mixerProc()
{
    SetRTPriority();
    althrd_setname(GetMixerThreadName());

    const auto frame_step = std::size_t{mDevice->channelsFromFmt()};
    const auto frame_size = std::size_t{mDevice->frameSizeFromFmt()};
    const auto frames = static_cast<uint32_t>(mMixData.size() / frame_size);

    while(!mKillNow.load(std::memory_order_acquire)
        && mDevice->Connected.load(std::memory_order_acquire))
    {
        mDevice->renderSamples(mMixData.data(), frames, frame_step);
        if(ia_write(&mStream, mMixData.data(), frames, 1) < 0)
        {
            mDevice->handleDisconnect("audio-manager closed the stream");
            break;
        }
    }
}

void ZandexBackend::open(std::string_view name)
{
    if(name.empty())
        name = GetDeviceName();
    else if(name != GetDeviceName())
        throw al::backend_exception{al::backend_error::NoDevice, "Device name \"{}\" not found",
            name};
    mDeviceName = name;
}

auto ZandexBackend::reset() -> bool
{
    closeStream();

    auto format = uint32_t{IA_FORMAT_F32};
    switch(mDevice->FmtType)
    {
    case DevFmtByte:
    case DevFmtUByte:
    case DevFmtShort:
    case DevFmtUShort:
        mDevice->FmtType = DevFmtShort;
        format = IA_FORMAT_S16;
        break;
    case DevFmtInt:
    case DevFmtUInt:
    case DevFmtFloat:
        mDevice->FmtType = DevFmtFloat;
        break;
    }
    if(mDevice->FmtChans != DevFmtMono)
        mDevice->FmtChans = DevFmtStereo;
    auto rate = mDevice->mSampleRate;
    if(rate < 8000) rate = 8000;
    if(rate > 192000) rate = 192000;
    mDevice->mSampleRate = rate;

    /* The ring holds the whole buffer, at least 100 ms; updates of 10 ms or
     * what OpenAL asked for. */
    auto update = mDevice->mUpdateSize;
    if(update == 0) update = rate / 100;
    auto buffer = std::max(mDevice->mBufferSize, update * 3u);
    buffer = std::max(buffer, rate / 10u);
    const auto status = ia_open(&mStream, rate, mDevice->channelsFromFmt(), format, buffer);
    if(status != IA_OK)
        throw al::backend_exception{al::backend_error::DeviceError,
            "audio-manager refused the stream ({})", status};
    mOpen = true;
    mDevice->mUpdateSize = update;
    mDevice->mBufferSize = buffer;

    setDefaultWFXChannelOrder();
    mMixData.resize(std::size_t{update} * mDevice->frameSizeFromFmt());
    return true;
}

void ZandexBackend::start()
{
    try {
        mKillNow.store(false, std::memory_order_release);
        mThread = std::thread{&ZandexBackend::mixerProc, this};
    }
    catch(std::exception& e) {
        throw al::backend_exception{al::backend_error::DeviceError,
            "Failed to start mixing thread: {}", e.what()};
    }
}

void ZandexBackend::stop()
{
    if(mKillNow.exchange(true, std::memory_order_acq_rel) || !mThread.joinable())
        return;
    mThread.join();
}

} // namespace


auto ZandexBackendFactory::init() -> bool
{ return true; }

auto ZandexBackendFactory::querySupport(BackendType const type) -> bool
{ return (type == BackendType::Playback); }

auto ZandexBackendFactory::enumerate(BackendType const type) -> std::vector<std::string>
{
    if(type == BackendType::Playback)
        return std::vector{std::string{GetDeviceName()}};
    return {};
}

auto ZandexBackendFactory::createBackend(gsl::not_null<DeviceBase*> const device,
    BackendType const type) -> BackendPtr
{
    if(type == BackendType::Playback)
        return BackendPtr{new ZandexBackend{device}};
    return nullptr;
}

auto ZandexBackendFactory::getFactory() -> BackendFactory&
{
    static ZandexBackendFactory factory{};
    return factory;
}

#endif /* __INSTANTOS__ */
