#include "gfx/PicturePreview.h"
#include <cstdlib>
#include <cstring>
#include "gfx/Renderer.h"

namespace {

constexpr int cardWidth = 640;
constexpr int cardHeight = 480;

struct Color { Uint8 red, green, blue; };

void fill(Uint8* pixels, int left, int top, int right, int bottom, Color color) {
	for (int y = top; y < bottom; ++y) {
		for (int x = left; x < right; ++x) {
			Uint8* out = pixels + (static_cast<size_t>(y) * cardWidth + x) * 4;
			out[0] = color.red;
			out[1] = color.green;
			out[2] = color.blue;
			out[3] = 255;
		}
	}
}

Color grey(int level) { return Color{ static_cast<Uint8>(level), static_cast<Uint8>(level), static_cast<Uint8>(level) }; }

void paintTestCard(Uint8* pixels) {
	// Top: the seven color bars at 75%, as on a broadcast test card
	const Color bars[7] = { { 191, 191, 191 }, { 191, 191, 0 }, { 0, 191, 191 }, { 0, 191, 0 }, { 191, 0, 191 }, { 191, 0, 0 }, { 0, 0, 191 } };
	for (int bar = 0; bar < 7; ++bar) fill(pixels, bar * cardWidth / 7, 0, (bar + 1) * cardWidth / 7, 270, bars[bar]);

	// Middle: sixteen steps of grey from black to white
	for (int step = 0; step < 16; ++step) fill(pixels, step * 40, 270, (step + 1) * 40, 350, grey(step * 255 / 15));

	// Bottom left: three skin tones, light to dark
	const Color skin[3] = { { 241, 194, 160 }, { 198, 134, 98 }, { 110, 70, 50 } };
	for (int tone = 0; tone < 3; ++tone) fill(pixels, tone * 80, 350, (tone + 1) * 80, cardHeight, skin[tone]);

	// Bottom middle: near-black steps. The first one that can be told from its neighbor shows where brightness has put black.
	const int dark[5] = { 0, 8, 16, 24, 32 };
	for (int step = 0; step < 5; ++step) fill(pixels, 240 + step * 40, 350, 240 + (step + 1) * 40, cardHeight, grey(dark[step]));

	// Bottom right: near-white steps, the same for white
	const int light[5] = { 223, 231, 239, 247, 255 };
	for (int step = 0; step < 5; ++step) fill(pixels, 440 + step * 40, 350, 440 + (step + 1) * 40, cardHeight, grey(light[step]));
}

} // namespace


bool PicturePreview::build() {
	release();

	SDL_GPUDevice* device = m_renderer.device();
	if (!device) return false;

	SDL_GPUTextureCreateInfo textureInfo{};
	textureInfo.type = SDL_GPU_TEXTURETYPE_2D;
	textureInfo.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
	textureInfo.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
	textureInfo.width = cardWidth;
	textureInfo.height = cardHeight;
	textureInfo.layer_count_or_depth = 1;
	textureInfo.num_levels = 1;
	m_texture = SDL_CreateGPUTexture(device, &textureInfo);

	SDL_GPUTransferBufferCreateInfo transferInfo{};
	transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
	transferInfo.size = static_cast<Uint32>(cardWidth * cardHeight * 4);
	SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device, &transferInfo);

	Uint8* mapped = (m_texture && transfer) ? static_cast<Uint8*>(SDL_MapGPUTransferBuffer(device, transfer, false)) : nullptr;
	if (!mapped) {
		if (transfer) SDL_ReleaseGPUTransferBuffer(device, transfer);
		release();
		return false;
	}

	paintTestCard(mapped);
	SDL_UnmapGPUTransferBuffer(device, transfer);

	const bool uploaded = m_renderer.uploadNow([this, transfer](SDL_GPUDevice*, SDL_GPUCommandBuffer* uploadCmd) {
		SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(uploadCmd);

		SDL_GPUTextureTransferInfo source{};
		source.transfer_buffer = transfer;
		source.pixels_per_row = cardWidth;
		source.rows_per_layer = cardHeight;

		SDL_GPUTextureRegion destination{};
		destination.texture = m_texture;
		destination.w = cardWidth;
		destination.h = cardHeight;
		destination.d = 1;

		SDL_UploadToGPUTexture(copyPass, &source, &destination, false);
		SDL_EndGPUCopyPass(copyPass);
	});

	// SDL keeps a resource that a submitted command buffer still uses alive until the GPU is done with it
	SDL_ReleaseGPUTransferBuffer(device, transfer);

	if (!uploaded) release();
	return uploaded;
}


void PicturePreview::release() {
	if (m_texture && m_renderer.device()) SDL_ReleaseGPUTexture(m_renderer.device(), m_texture);
	m_texture = nullptr;
}


void PicturePreview::draw(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, float x, float y, float width, float height) {
	if (!m_texture || !m_renderer.gamePipeline() || !m_renderer.pixelSampler()) return;

	SDL_BindGPUGraphicsPipeline(pass, m_renderer.gamePipeline());

	// The same two uniform blocks GameView::draw pushes. The viewport here is the 16:9 area, so the rectangle is in design units.
	struct VertexUniforms {
		float rect[4];
		float uvRect[4];
	} vertex;
	vertex.rect[0] = x / Renderer::designWidth * 2.0f - 1.0f;
	vertex.rect[1] = 1.0f - y / Renderer::designHeight * 2.0f;
	vertex.rect[2] = (x + width) / Renderer::designWidth * 2.0f - 1.0f;
	vertex.rect[3] = 1.0f - (y + height) / Renderer::designHeight * 2.0f;
	vertex.uvRect[0] = 0.0f;
	vertex.uvRect[1] = 0.0f;
	vertex.uvRect[2] = 1.0f;
	vertex.uvRect[3] = 1.0f;
	SDL_PushGPUVertexUniformData(cmd, 0, &vertex, sizeof(vertex));

	const PictureSettings::ShaderUniforms fragment = m_picture.uniforms();
	SDL_PushGPUFragmentUniformData(cmd, 0, &fragment, sizeof(fragment));

	SDL_GPUTextureSamplerBinding binding{};
	binding.texture = m_texture;
	binding.sampler = m_renderer.pixelSampler(); // crisp patches, so the edges between steps stay clear
	SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);

	SDL_DrawGPUPrimitives(pass, 6, 1, 0, 0);
}
