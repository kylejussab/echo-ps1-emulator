#pragma once

#include <SDL3/SDL.h>
#include <memory>
#include <string>

class Renderer;
struct BootIntroState;

// The start-up clip: plays a pre-encoded MPEG-1 file (video + audio) fullscreen. Each frame is decoded with pl_mpeg, converted to RGBA
// straight into a GPU upload buffer, and drawn as one rectangle through the Renderer's game pipeline (the same way GameView draws).
//
// It does not fade itself. When finished() turns true, App starts its ScreenFade and closes the clip at the fade's black point,
// which is also where it switches to the dashboard.
//
// Everything that needs pl_mpeg lives in the .cpp, so pl_mpeg.h (a single header that has to be compiled into exactly one file)
// never reaches the rest of the app.
class BootIntro {
    public:
        explicit BootIntro(Renderer& renderer);
        ~BootIntro();

        BootIntro(const BootIntro&) = delete;
        BootIntro& operator=(const BootIntro&) = delete;

        // Opens the clip, its audio and the GPU texture. Returns false, holding nothing, if the file is missing or can't be decoded.
        // A missing file is the normal case on a machine without the remaster, so it is silent; the caller just shows the dashboard.
        bool open(const std::string& path);

        // A button was pressed: finished() turns true now instead of near the end of the clip.
        void skip();

        // Once per frame. elapsedSeconds is the real gap since the last frame: the clip follows real time, not the capped animation delta.
        // Decodes what is due, keeps the audio topped up and moves the audio fade.
        void update(double elapsedSeconds);

        // Copies the newest decoded frame to the GPU. This is its own copy pass, so call it before Renderer::beginFrame (like GameView::upload).
        void upload();

        // Draws the video, letterboxed inside the 1920x1080 design space. Called through Renderer::Frame::draw(BootIntro&).
        void draw(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass);

        // True while a clip is open
        bool isOpen() const;

        // True once the clip is about to end (or skip() was called), and also when nothing is open. That is the moment to start the screen fade.
        bool finished() const;

        // Ramps the audio down to silence over this many seconds. Match it to the screen fade so the sound dies with the picture.
        void fadeOutAudio(float seconds);

        // Stops the audio, frees the decoder and the GPU resources. Safe to call twice, and safe to call with nothing open.
        void close();

        // Same as close(). Named like GameView::release(): it must run before the Renderer shuts down.
        void release() { close(); }

    private:
        std::unique_ptr<BootIntroState> m_state;
};
