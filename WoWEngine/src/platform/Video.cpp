#include "platform/Video.h"

#include <algorithm>
#include <cmath>

namespace wow
{
    Video::~Video()
    {
        if (texture) SDL_DestroyTexture(texture);
        if (renderer) SDL_DestroyRenderer(renderer);
        if (window) SDL_DestroyWindow(window);
    }

    bool Video::Open(const char* title, int w, int h, bool fullScreen, std::string& error)
    {
        width = w;
        height = h;
        SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | (fullScreen ? SDL_WINDOW_FULLSCREEN : 0);
        if (!SDL_CreateWindowAndRenderer(title, w, h, flags, &window, &renderer)) { error = SDL_GetError(); return false; }
        SDL_SetRenderVSync(renderer, 1);
        if (!SDL_SetRenderLogicalPresentation(renderer, w, h, SDL_LOGICAL_PRESENTATION_LETTERBOX)) { error = SDL_GetError(); return false; }
        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!texture) { error = SDL_GetError(); return false; }
        SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST);
        pixels.assign(size_t(w) * size_t(h), 0);
        return true;
    }

    bool Video::Resize(int w, int h)
    {
        if (w == width && h == height) return true;
        SDL_Texture* next = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!next) return false;
        if (texture) SDL_DestroyTexture(texture);
        texture = next;
        width = w;
        height = h;
        pixels.assign(size_t(w) * size_t(h), 0);
        SDL_SetRenderLogicalPresentation(renderer, w, h, stretch ? SDL_LOGICAL_PRESENTATION_STRETCH : SDL_LOGICAL_PRESENTATION_LETTERBOX);
        return true;
    }

    void Video::SetStretch(bool on)
    {
        if (on == stretch) return;
        stretch = on;
        if (renderer) SDL_SetRenderLogicalPresentation(renderer, width, height, on ? SDL_LOGICAL_PRESENTATION_STRETCH : SDL_LOGICAL_PRESENTATION_LETTERBOX);
    }

    void Video::SetFullScreen(bool on) { if (window) SDL_SetWindowFullscreen(window, on); }

    // Sharp pixels when the picture goes into the window a whole number of times, smoothed when it doesn't (pixels
    // of uneven sizes look worse than a little softness)
    void Video::Present_Filter()
    {
        int ow = 0, oh = 0;
        if (!SDL_GetCurrentRenderOutputSize(renderer, &ow, &oh) || width <= 0 || height <= 0) return;
        const bool whole = ow >= width && oh >= height && ow % width == 0 && oh % height == 0 && ow / width == oh / height;
        SDL_SetTextureScaleMode(texture, whole || (ow == width && oh == height) ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR);
    }

    void Video::ToggleFullScreen()
    {
        bool isFull = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
        SDL_SetWindowFullscreen(window, !isFull);
    }

    bool Video::ToGame(float windowX, float windowY, int& x, int& y) const
    {
        float gx = 0, gy = 0;
        if (!SDL_RenderCoordinatesFromWindow(renderer, windowX, windowY, &gx, &gy)) return false;
        x = int(gx);
        y = int(gy);
        return x >= 0 && y >= 0 && x < width && y < height;
    }

    bool Video::ToGameNearest(float windowX, float windowY, int& x, int& y) const
    {
        float gx = 0, gy = 0;
        if (width <= 0 || height <= 0 || !SDL_RenderCoordinatesFromWindow(renderer, windowX, windowY, &gx, &gy)) return false;
        x = std::clamp(int(std::floor(gx)), 0, width - 1);
        y = std::clamp(int(std::floor(gy)), 0, height - 1);
        return true;
    }

    float Video::Scale() const
    {
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        if (height <= 0 || !SDL_RenderCoordinatesToWindow(renderer, 0, 0, &x0, &y0) ||
            !SDL_RenderCoordinatesToWindow(renderer, float(width), float(height), &x1, &y1)) return 1.0f;
        return std::max(0.1f, (y1 - y0) / float(height));
    }

    // Asked for each time round: the rectangle follows the picture's size and the window's
    void Video::KeepMouse(bool on)
    {
        SDL_Rect r{};
        if (on)
        {
            float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            if (!SDL_RenderCoordinatesToWindow(renderer, 0, 0, &x0, &y0) ||
                !SDL_RenderCoordinatesToWindow(renderer, float(width), float(height), &x1, &y1)) return;
            r.x = int(std::ceil(x0));
            r.y = int(std::ceil(y0));
            r.w = int(std::floor(x1)) - r.x;
            r.h = int(std::floor(y1)) - r.y;
            if (r.w <= 0 || r.h <= 0) return;
        }
        if (on == mouseKept && r.x == mouseRect.x && r.y == mouseRect.y && r.w == mouseRect.w && r.h == mouseRect.h) return;
        mouseKept = on;
        mouseRect = r;
        SDL_SetWindowMouseRect(window, on ? &r : nullptr);
        SDL_SetWindowMouseGrab(window, on);
    }

    void Video::Present()
    {
        SDL_UpdateTexture(texture, nullptr, pixels.data(), width * int(sizeof(uint32_t)));
        PresentAgain();
    }

    void Video::PresentAgain()
    {
        Present_Filter();
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        SDL_RenderTexture(renderer, texture, nullptr, nullptr);
        SDL_RenderPresent(renderer);
    }
}
