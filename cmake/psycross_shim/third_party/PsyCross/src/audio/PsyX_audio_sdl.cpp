/* openpete overlay of PsyCross src/audio/PsyX_audio_sdl.cpp
 * (SlickAmogus/PsyCross, MIT License, Copyright (c) 2020 REDRIVER2 Project).
 *
 * The SDL audio sink ported from SDL2 to SDL3 (cmake/psycross_public.cmake).
 * SDL2 opened a device with a pull callback that filled a byte buffer;
 * SDL3 binds an SDL_AudioStream to the device and calls back with the number
 * of bytes the stream wants, which the callback renders and pushes with
 * SDL_PutAudioStreamData. The rate choice, the S16 stereo format, the render
 * pump and the lead target are the original's. SDL3 has no per-device buffer
 * size to request or report, so the latency target sizes the lead instead of
 * the obtained buffer. SDL3's init calls return true on success where SDL2's
 * returned 0. Devices are enumerated by ID and opened by matching name.
 * stop() leaves SDL alone once SDL_Quit has shut audio down (exit order). */
#include "PsyX_audio_internal.h"
#include "PsyX_audio_sink.h"

#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <vector>

namespace psyx::audio
{

namespace
{

/* The playback device whose name is name, or the default device. */
SDL_AudioDeviceID findPlaybackDevice(const char* name)
{
	if (!name || !name[0])
		return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
	int count = 0;
	SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&count);
	SDL_AudioDeviceID found = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
	for (int i = 0; ids && i < count; ++i)
	{
		const char* n = SDL_GetAudioDeviceName(ids[i]);
		if (n && std::strcmp(n, name) == 0)
		{
			found = ids[i];
			break;
		}
	}
	SDL_free(ids);
	return found;
}

} // namespace

class SdlSink final : public AudioSink
{
public:
	~SdlSink() override
	{
		stop();
	}

	PsyXAudioResult start(const SinkStartParams& params) override
	{
		uint32_t outputRate = 0;
		const uint32_t rates[] = {352800u, 176400u, 88200u, 44100u};
		for (uint32_t rate : rates)
			if ((params.config.allowed_rate_mask & rateMaskFor(rate)) != 0 &&
				rate <= params.sourceRate && params.sourceRate % rate == 0)
			{
				outputRate = rate;
				break;
			}
		if (outputRate == 0 ||
			(params.config.allowed_container_mask & PSYX_AUDIO_CONTAINER_S16) == 0)
		{
			params.shared->setFailure(
				PSYX_AUDIO_ERROR_UNSUPPORTED_FORMAT,
				0,
				"SDL requires a supported 44.1kHz-family signed 16-bit format");
			return PSYX_AUDIO_ERROR_UNSUPPORTED_FORMAT;
		}

		shared_ = params.shared;
		renderCallback_ = params.renderCallback;
		renderCallbackFloat64_ = params.renderCallbackFloat64;
		renderUser_ = params.renderUser;
		sourceRate_ = params.sourceRate;
		dither_ = params.dither;
		outputRate_ = outputRate;

		if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0)
		{
			if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
			{
				shared_->setFailure(PSYX_AUDIO_ERROR_BACKEND, 0, SDL_GetError());
				return PSYX_AUDIO_ERROR_BACKEND;
			}
			ownsAudioSubsystem_ = true;
		}

		SDL_AudioSpec spec{};
		spec.freq = static_cast<int>(outputRate_);
		spec.format = SDL_AUDIO_S16;
		spec.channels = 2;

		const char* deviceName =
			params.config.device_id_utf8 && params.config.device_id_utf8[0]
				? params.config.device_id_utf8
				: nullptr;

		/* The original sized SDL2's buffer from the latency target and kept at
		 * least two buffers in the ring; the same figure sizes the lead here. */
		const uint32_t samples = chooseSamples(outputRate_, params.config.target_latency_ms);
		const uint32_t effectiveRingFrames =
			std::max<uint32_t>(params.config.ring_capacity_frames, samples * 2u + 1u);
		pump_ = std::make_unique<RenderPump>(
			effectiveRingFrames,
			renderCallback_,
			renderCallbackFloat64_,
			renderUser_,
			sourceRate_,
			*shared_);
		packer_ = std::make_unique<OutputPacker>(
			*pump_, PackedFormat::S16, outputRate_, dither_);
		targetLeadFrames_ = std::min<uint32_t>(
			effectiveRingFrames / 2,
			std::max<uint32_t>(samples, 256u));
		stopping_.store(false, std::memory_order_release);

		/* The stream converts nothing: its source format is the device's
		 * requested format. It is opened paused. */
		stream_ = SDL_OpenAudioDeviceStream(
			findPlaybackDevice(deviceName), &spec, &SdlSink::audioCallback, this);
		if (!stream_)
		{
			const char* error = SDL_GetError();
			shared_->setFailure(PSYX_AUDIO_ERROR_NO_DEVICE, 0, error);
			packer_.reset();
			pump_.reset();
			releaseSubsystem();
			return PSYX_AUDIO_ERROR_NO_DEVICE;
		}

		shared_->setOpened(
			PSYX_AUDIO_BACKEND_SDL,
			PSYX_AUDIO_MODE_SHARED,
			PSYX_AUDIO_FORMAT_S16,
			outputRate_,
			16,
			16,
			renderCallbackFloat64_ ? sourceRate_ / outputRate_ : outputRate_ / sourceRate_,
			false,
			true,
			deviceName ? deviceName : "",
			deviceName ? deviceName : "SDL default output");
		shared_->setState(PSYX_AUDIO_STATE_PRIMING);
		pump_->fillTo(targetLeadFrames_);
		shared_->setState(PSYX_AUDIO_STATE_RUNNING);
		SDL_ResumeAudioStreamDevice(stream_);
		return PSYX_AUDIO_OK;
	}

	void stop() override
	{
		/* openpete: at process exit this runs from a static destructor,
		 * after SDL_Quit has already shut the audio subsystem down and
		 * freed every stream with it; touching stream_ then crashes. With
		 * the subsystem gone, only forget the stream. */
		if (stream_ && !SDL_WasInit(SDL_INIT_AUDIO))
		{
			stopping_.store(true, std::memory_order_release);
			stream_ = nullptr;
			ownsAudioSubsystem_ = false;
		}
		if (stream_)
		{
			stopping_.store(true, std::memory_order_release);
			SDL_PauseAudioStreamDevice(stream_);
			/* Destroying a device stream also closes its device. */
			SDL_DestroyAudioStream(stream_);
			stream_ = nullptr;
		}
		packer_.reset();
		pump_.reset();
		releaseSubsystem();
	}

private:
	static uint32_t chooseSamples(uint32_t rate, uint32_t latencyMs)
	{
		const uint32_t requested = std::clamp(
			static_cast<uint32_t>((static_cast<uint64_t>(rate) * latencyMs) / 1000ull),
			256u,
			4096u);
		uint32_t samples = 256;
		while (samples < requested)
			samples <<= 1;
		return samples;
	}

	/* SDL3 asks for additionalAmount more bytes of the stream's format. */
	static void SDLCALL audioCallback(void* userdata, SDL_AudioStream* stream,
	                                  int additionalAmount, int /*totalAmount*/)
	{
		if (additionalAmount > 0)
			static_cast<SdlSink*>(userdata)->render(stream, additionalAmount);
	}

	void render(SDL_AudioStream* stream, int length)
	{
		/* Whole S16 stereo frames only. */
		length &= ~3;
		if (length <= 0)
			return;
		if (scratch_.size() < static_cast<size_t>(length))
			scratch_.resize(static_cast<size_t>(length));
		Uint8* out = scratch_.data();

		if (stopping_.load(std::memory_order_acquire) || !pump_ || !packer_)
		{
			std::memset(out, 0, static_cast<size_t>(length));
			SDL_PutAudioStreamData(stream, out, length);
			return;
		}

		const uint32_t frames = static_cast<uint32_t>(length) / 4u;
		const uint64_t target =
			pump_->consumedFrames() +
			packer_->sourceFramesNeeded(frames + targetLeadFrames_);
		pump_->fillTo(target);
		packer_->pack(out, frames);
		SDL_PutAudioStreamData(stream, out, length);
		shared_->deviceFramesSubmitted.fetch_add(frames, std::memory_order_relaxed);
	}

	void releaseSubsystem()
	{
		if (ownsAudioSubsystem_)
		{
			SDL_QuitSubSystem(SDL_INIT_AUDIO);
			ownsAudioSubsystem_ = false;
		}
	}

	SDL_AudioStream* stream_ = nullptr;
	bool ownsAudioSubsystem_ = false;
	std::atomic<bool> stopping_{false};
	AudioSharedState* shared_ = nullptr;
	PsyXAudioRenderCallback renderCallback_ = nullptr;
	PsyXAudioRenderCallbackFloat64 renderCallbackFloat64_ = nullptr;
	void* renderUser_ = nullptr;
	uint32_t sourceRate_ = 44100;
	uint32_t outputRate_ = 44100;
	PsyXAudioDither dither_ = PSYX_AUDIO_DITHER_NONE;
	uint32_t targetLeadFrames_ = 0;
	std::unique_ptr<RenderPump> pump_;
	std::unique_ptr<OutputPacker> packer_;
	std::vector<Uint8> scratch_; /* touched only on SDL's audio thread */
};

std::unique_ptr<AudioSink> createSdlSink()
{
	return std::make_unique<SdlSink>();
}

PsyXAudioResult enumerateSdlDevices(std::vector<PsyXAudioDeviceInfo>& devices)
{
	const bool ownsAudioSubsystem = (SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0;
	if (ownsAudioSubsystem && !SDL_InitSubSystem(SDL_INIT_AUDIO))
		return PSYX_AUDIO_ERROR_BACKEND;

	int count = 0;
	SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&count);
	if (!ids)
	{
		if (ownsAudioSubsystem)
			SDL_QuitSubSystem(SDL_INIT_AUDIO);
		return PSYX_AUDIO_ERROR_BACKEND;
	}

	for (int i = 0; i < count; ++i)
	{
		const char* name = SDL_GetAudioDeviceName(ids[i]);
		if (!name)
			continue;
		PsyXAudioDeviceInfo info{};
		info.backend = PSYX_AUDIO_BACKEND_SDL;
		info.is_default = i == 0 ? 1u : 0u;
		info.state = 1;
		copyText(info.id_utf8, sizeof(info.id_utf8), name);
		copyText(info.name_utf8, sizeof(info.name_utf8), name);
		devices.push_back(info);
	}
	SDL_free(ids);

	if (ownsAudioSubsystem)
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
	return devices.empty() ? PSYX_AUDIO_ERROR_NO_DEVICE : PSYX_AUDIO_OK;
}

} // namespace psyx::audio
