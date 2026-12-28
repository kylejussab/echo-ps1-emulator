// BootIntro.cpp
#include "app/BootIntro.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include "gfx/Renderer.h"
#include "gfx/PictureSettings.h"

// pl_mpeg is a single header: this is the one place its implementation is compiled
#define PL_MPEG_IMPLEMENTATION
#include "../thirdParty/pl_mpeg.h"

namespace {
	// finished() turns true this long before the clip ends, so the last frames play out underneath App's screen fade (ScreenFade::fadeOutSeconds)
	constexpr double endLeadSeconds = 0.8;

	// One frame never advances the clip by more than this. After a long stall the decoder would otherwise try to catch up in one go, which stalls longer.
	constexpr double maxStepSeconds = 0.25;

	// How far ahead of the clock the audio is decoded. Must be at least one audio frame (1152 samples, about 26 ms at 44.1 kHz).
	constexpr double audioLeadSeconds = 0.10;
}


struct BootIntroState {
	explicit BootIntroState(Renderer& renderer) : renderer(renderer) {}

	Renderer& renderer;

	plm_t* decoder = nullptr;
	SDL_AudioStream* audio = nullptr;
	bool audioSubsystemStarted = false; // BootIntro started SDL's audio subsystem itself and has to stop it again
	SDL_GPUTexture* texture = nullptr;
	SDL_GPUTransferBuffer* transferBuffer = nullptr;

	int width = 0;
	int height = 0;
	double duration = 0.0;

	// The newest frame the decoder handed over since the last upload. It points into the decoder's own buffers and stays valid until the next plm_decode().
	plm_frame_t* pendingFrame = nullptr;

	bool started = false;
	bool skipRequested = false;
	bool hasPicture = false;

	float audioFadeSeconds = 0.0f; // 0: no fade running
	float audioFadeElapsed = 0.0f;

	float rect[4] = {};   // left, top, right, bottom in clip space
	float uvRect[4] = { 0.0f, 0.0f, 1.0f, 1.0f };

	// Decode timing, printed on close(). The numbers that matter on the Pi.
	Uint64 decodeCalls = 0;
	Uint64 decodeTotalNs = 0;
	Uint64 decodeWorstNs = 0;
	Uint64 uploadCalls = 0;
	Uint64 uploadTotalNs = 0;
	Uint64 uploadWorstNs = 0;
};


namespace {
	void onVideoFrame(plm_t*, plm_frame_t* frame, void* user) {
		// Several frames can be due in one plm_decode() after a hitch. Only the last one is worth converting.
		static_cast<BootIntroState*>(user)->pendingFrame = frame;
	}

	void onAudioSamples(plm_t*, plm_samples_t* samples, void* user) {
		BootIntroState* state = static_cast<BootIntroState*>(user);
		if (!state->audio) return;
		// Interleaved stereo floats, which is the format the stream was opened with
		SDL_PutAudioStreamData(state->audio, samples->interleaved, static_cast<int>(samples->count * 2 * sizeof(float)));
	}
}


BootIntro::BootIntro(Renderer& renderer) : m_state(std::make_unique<BootIntroState>(renderer)) {}

BootIntro::~BootIntro() { close(); }


bool BootIntro::open(const std::string& path) {
	close();
	BootIntroState& state = *m_state;

	SDL_GPUDevice* device = state.renderer.device();
	if (!device) return false;

	// No file is the normal case (the remaster is never committed), so say nothing
	if (!SDL_GetPathInfo(path.c_str(), nullptr)) return false;

	state.decoder = plm_create_with_filename(path.c_str());
	if (!state.decoder) {
		std::fprintf(stderr, "BootIntro: could not open %s\n", path.c_str());
		return false;
	}

	state.width = plm_get_width(state.decoder);
	state.height = plm_get_height(state.decoder);
	if (plm_get_num_video_streams(state.decoder) < 1 || state.width <= 0 || state.height <= 0) {
		std::fprintf(stderr, "BootIntro: %s has no readable video stream (it must be MPEG-1 video in an MPEG-PS file)\n", path.c_str());
		close();
		return false;
	}

	state.duration = plm_get_duration(state.decoder);
	plm_set_loop(state.decoder, FALSE);
	plm_set_video_decode_callback(state.decoder, onVideoFrame, &state);

	// Audio is optional: a clip with no sound track, or a machine with no audio device, still plays as a silent intro
	bool audioOpen = false;
	if (plm_get_num_audio_streams(state.decoder) > 0) {
		SDL_AudioSpec spec{};
		spec.format = SDL_AUDIO_F32;
		spec.channels = 2;
		spec.freq = plm_get_samplerate(state.decoder);

		// SdlRuntime doesn't start the audio subsystem (the game's audio starts it when a game does). SDL counts these calls, so starting
		// it here is harmless if something else has too, and close() stops it again.
		state.audioSubsystemStarted = SDL_InitSubSystem(SDL_INIT_AUDIO);

		if (state.audioSubsystemStarted) state.audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
		if (state.audio) {
			plm_set_audio_lead_time(state.decoder, audioLeadSeconds);
			plm_set_audio_decode_callback(state.decoder, onAudioSamples, &state);
			audioOpen = true;
		}
		else {
			std::fprintf(stderr, "BootIntro: no audio device, playing silent (%s)\n", SDL_GetError());
		}
	}
	if (!audioOpen) plm_set_audio_enabled(state.decoder, FALSE);

	// One RGBA texture the size of the clip, and a transfer buffer to convert each frame into
	SDL_GPUTextureCreateInfo textureInfo{};
	textureInfo.type = SDL_GPU_TEXTURETYPE_2D;
	textureInfo.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
	textureInfo.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
	textureInfo.width = static_cast<Uint32>(state.width);
	textureInfo.height = static_cast<Uint32>(state.height);
	textureInfo.layer_count_or_depth = 1;
	textureInfo.num_levels = 1;
	state.texture = SDL_CreateGPUTexture(device, &textureInfo);

	SDL_GPUTransferBufferCreateInfo transferInfo{};
	transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
	transferInfo.size = static_cast<Uint32>(state.width * state.height * 4);
	state.transferBuffer = SDL_CreateGPUTransferBuffer(device, &transferInfo);

	if (!state.texture || !state.transferBuffer) {
		std::fprintf(stderr, "BootIntro: could not create the GPU texture (%s)\n", SDL_GetError());
		close();
		return false;
	}

	// Fit the clip inside the 1920x1080 design space, keeping its shape. A 16:9 clip fills it exactly; anything else gets bars.
	const float scale = std::min(Renderer::designWidth / state.width, Renderer::designHeight / state.height);
	const float drawWidth = state.width * scale;
	const float drawHeight = state.height * scale;
	const float left = (Renderer::designWidth - drawWidth) * 0.5f;
	const float top = (Renderer::designHeight - drawHeight) * 0.5f;
	state.rect[0] = left / Renderer::designWidth * 2.0f - 1.0f;
	state.rect[1] = 1.0f - top / Renderer::designHeight * 2.0f;
	state.rect[2] = (left + drawWidth) / Renderer::designWidth * 2.0f - 1.0f;
	state.rect[3] = 1.0f - (top + drawHeight) / Renderer::designHeight * 2.0f;

	return true;
}


void BootIntro::skip() {
	m_state->skipRequested = true;
}


void BootIntro::update(double elapsedSeconds) {
	BootIntroState& state = *m_state;
	if (!state.decoder) return;

	// The first call only starts the clock. The time before it (opening the file, building the window) is not part of the clip.
	double step = 0.0;
	if (!state.started) {
		state.started = true;
		if (state.audio) SDL_ResumeAudioStreamDevice(state.audio);
	}
	else {
		step = std::min(elapsedSeconds, maxStepSeconds);
	}

	if (!plm_has_ended(state.decoder)) {
		const Uint64 before = SDL_GetTicksNS();
		plm_decode(state.decoder, step);
		const Uint64 took = SDL_GetTicksNS() - before;

		state.decodeCalls++;
		state.decodeTotalNs += took;
		state.decodeWorstNs = std::max(state.decodeWorstNs, took);
	}

	if (state.audio && state.audioFadeSeconds > 0.0f) {
		state.audioFadeElapsed += static_cast<float>(elapsedSeconds);
		const float gain = std::max(0.0f, 1.0f - state.audioFadeElapsed / state.audioFadeSeconds);
		SDL_SetAudioStreamGain(state.audio, gain);
	}
}


void BootIntro::upload() {
	BootIntroState& state = *m_state;
	if (!state.decoder || !state.texture || !state.transferBuffer || !state.pendingFrame) return;

	plm_frame_t* frame = state.pendingFrame;
	state.pendingFrame = nullptr;

	// The clip's size can't change mid-stream, but never write past the buffer if a damaged file says otherwise
	if (static_cast<int>(frame->width) != state.width || static_cast<int>(frame->height) != state.height) return;

	const Uint64 before = SDL_GetTicksNS();
	SDL_GPUDevice* device = state.renderer.device();

	// cycle = true: if last frame's draw is still reading the buffer, hand out a fresh one instead of waiting
	Uint8* mapped = static_cast<Uint8*>(SDL_MapGPUTransferBuffer(device, state.transferBuffer, true));
	if (!mapped) return;

	// YUV to RGBA, written straight into the upload buffer
	plm_frame_to_rgba(frame, mapped, state.width * 4);
	SDL_UnmapGPUTransferBuffer(device, state.transferBuffer);

	// Its own command buffer, submitted before the frame's render command buffer, so the pixels are there when the frame draws
	SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
	if (!cmd) return;

	SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(cmd);

	SDL_GPUTextureTransferInfo source{};
	source.transfer_buffer = state.transferBuffer;
	source.offset = 0;
	source.pixels_per_row = static_cast<Uint32>(state.width);
	source.rows_per_layer = static_cast<Uint32>(state.height);

	SDL_GPUTextureRegion destination{};
	destination.texture = state.texture;
	destination.w = static_cast<Uint32>(state.width);
	destination.h = static_cast<Uint32>(state.height);
	destination.d = 1;

	SDL_UploadToGPUTexture(copyPass, &source, &destination, true);
	SDL_EndGPUCopyPass(copyPass);
	SDL_SubmitGPUCommandBuffer(cmd);

	state.hasPicture = true;

	const Uint64 took = SDL_GetTicksNS() - before;
	state.uploadCalls++;
	state.uploadTotalNs += took;
	state.uploadWorstNs = std::max(state.uploadWorstNs, took);
}


void BootIntro::draw(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass) {
	BootIntroState& state = *m_state;
	Renderer& renderer = state.renderer;
	if (!state.hasPicture || !state.texture || !renderer.gamePipeline() || !renderer.sampler()) return;

	// The game pipeline takes a rectangle and a UV rectangle as vertex uniforms and one texture: exactly what a video frame needs
	SDL_BindGPUGraphicsPipeline(pass, renderer.gamePipeline());

	struct Uniforms {
		float rect[4];
		float uvRect[4];
	} uniforms;
	std::memcpy(uniforms.rect, state.rect, sizeof(uniforms.rect));
	std::memcpy(uniforms.uvRect, state.uvRect, sizeof(uniforms.uvRect));
	SDL_PushGPUVertexUniformData(cmd, 0, &uniforms, sizeof(uniforms));

	const PictureSettings::ShaderUniforms neutral = PictureSettings{}.uniforms();
	SDL_PushGPUFragmentUniformData(cmd, 0, &neutral, sizeof(neutral));

	// The smooth sampler: a video is scaled, unlike the emulator's pixel-exact picture
	SDL_GPUTextureSamplerBinding binding{};
	binding.texture = state.texture;
	binding.sampler = renderer.sampler();
	SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);

	SDL_DrawGPUPrimitives(pass, 6, 1, 0, 0);
}


bool BootIntro::isOpen() const {
	return m_state->decoder != nullptr;
}


bool BootIntro::finished() const {
	const BootIntroState& state = *m_state;
	if (!state.decoder) return true;
	if (state.skipRequested || plm_has_ended(state.decoder)) return true;
	return state.duration > 0.0 && plm_get_time(state.decoder) >= state.duration - endLeadSeconds;
}


void BootIntro::fadeOutAudio(float seconds) {
	BootIntroState& state = *m_state;
	if (state.audioFadeSeconds > 0.0f || seconds <= 0.0f) return; // already fading
	state.audioFadeSeconds = seconds;
	state.audioFadeElapsed = 0.0f;
}


void BootIntro::close() {
	Renderer& renderer = m_state->renderer;
	BootIntroState& state = *m_state;

	// The audio stream goes first: its device callback must not run against a decoder that is being freed
	if (state.audio) SDL_DestroyAudioStream(state.audio);
	if (state.audioSubsystemStarted) SDL_QuitSubSystem(SDL_INIT_AUDIO);
	if (state.decoder) plm_destroy(state.decoder);

	// SDL defers freeing a GPU resource until the command buffers using it have finished, so this is safe mid-fade
	SDL_GPUDevice* device = renderer.device();
	if (device) {
		if (state.texture) SDL_ReleaseGPUTexture(device, state.texture);
		if (state.transferBuffer) SDL_ReleaseGPUTransferBuffer(device, state.transferBuffer);
	}

	m_state = std::make_unique<BootIntroState>(renderer);
}
