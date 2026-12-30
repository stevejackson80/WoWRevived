// The game's cursor carried by the system's own pointer ([WoW Engine] "Hardware Cursor"). Drawn into the picture, the
// cursor moves only as often as a whole picture is drawn and shown, and always a frame or more behind the hand; the
// system's pointer moves with the mouse itself, whatever the game is busy with.
#pragma once
#include "frontend/Canvas.h"
#include "frontend/FrontEnd.h"
#include "frontend/Resources.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace wow
{
    class PointerImages
    {
    public:
        explicit PointerImages(Resources& r) : res(r) {}
        PointerImages(const PointerImages&) = delete;
        PointerImages& operator=(const PointerImages&) = delete;
        ~PointerImages()
        {
            Reset();
            for (auto& [key, cursor] : made) SDL_DestroyCursor(cursor);
        }

        // the system's own arrow again
        void Reset()
        {
            if (current) SDL_SetCursor(SDL_GetDefaultCursor());
            current = nullptr;
        }

        // the cursor as the front end would have drawn it, at the scale the picture is shown at
        // (false if the system won't take it: it's then drawn into the picture as before)
        bool Show(const FrontEnd::Pointer& p, float scale)
        {
            if (!p.shown) { SDL_HideCursor(); return true; }
            SDL_Cursor* next = Cursor(p, scale);
            if (!next) { SDL_HideCursor(); return false; }
            if (next != current) { SDL_SetCursor(next); current = next; }
            SDL_ShowCursor();
            return true;
        }

        // The cursor's picture: 0xAARRGGBB, its point at hotX, hotY. False when there's nothing to see.
        // It's drawn over black and over white with the game's own drawing, so its palette, PNG overrides and
        // see-through parts come out as they do on the picture; what differs between the two is what shows through.
        bool Picture(const FrontEnd::Pointer& p, float scale, std::vector<uint32_t>& out, int& w, int& h, int& hotX, int& hotY)
        {
            std::vector<uint32_t> dark(size_t(Size) * Size, 0u), light(size_t(Size) * Size, 0xFFFFFFu);
            for (auto* under : { &dark, &light })
            {
                Canvas canvas(under->data(), Size, Size, res);
                canvas.DrawSprite(p.gtype, p.frame, Middle + p.dx, Middle + p.dy);
            }
            struct Px { float a, r, g, b; };        // (the colours already times the alpha)
            std::vector<Px> px(dark.size());
            int left = Middle, top = Middle, right = Middle, bottom = Middle;      // (the point is always in it)
            bool any = false;
            for (int y = 0; y < Size; y++)
                for (int x = 0; x < Size; x++)
                {
                    const uint32_t d = dark[size_t(y) * Size + size_t(x)], l = light[size_t(y) * Size + size_t(x)];
                    const int through = int((l >> 8) & 0xFF) - int((d >> 8) & 0xFF);
                    const float a = float(255 - std::clamp(through, 0, 255));
                    if (a <= 0) continue;
                    px[size_t(y) * Size + size_t(x)] = { a, float((d >> 16) & 0xFF), float((d >> 8) & 0xFF), float(d & 0xFF) };
                    any = true;
                    left = std::min(left, x); right = std::max(right, x);
                    top = std::min(top, y); bottom = std::max(bottom, y);
                }
            if (!any) return false;
            scale = std::clamp(scale, 0.25f, 6.0f);
            const int cw = right - left + 1, ch = bottom - top + 1;
            w = std::max(1, int(std::lround(cw * scale)));
            h = std::max(1, int(std::lround(ch * scale)));
            hotX = std::clamp(int(float(Middle - left) * scale), 0, w - 1);
            hotY = std::clamp(int(float(Middle - top) * scale), 0, h - 1);
            auto at = [&](int x, int y) -> Px {
                if (x < 0 || y < 0 || x >= cw || y >= ch) return {};
                return px[size_t(top + y) * Size + size_t(left + x)];
            };
            const bool whole = std::abs(scale - std::round(scale)) < 0.01f;        // (as Video::Present_Filter)
            out.assign(size_t(w) * size_t(h), 0u);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                {
                    Px s;
                    if (whole) s = at(int((x + 0.5f) / scale), int((y + 0.5f) / scale));
                    else
                    {
                        const float fx = (x + 0.5f) / scale - 0.5f, fy = (y + 0.5f) / scale - 0.5f;
                        const int ix = int(std::floor(fx)), iy = int(std::floor(fy));
                        const float tx = fx - ix, ty = fy - iy;
                        const Px a = at(ix, iy), b = at(ix + 1, iy), c = at(ix, iy + 1), d = at(ix + 1, iy + 1);
                        auto mix = [&](float Px::*m) { return (a.*m * (1 - tx) + b.*m * tx) * (1 - ty) + (c.*m * (1 - tx) + d.*m * tx) * ty; };
                        s = { mix(&Px::a), mix(&Px::r), mix(&Px::g), mix(&Px::b) };
                    }
                    if (s.a < 0.5f) continue;
                    auto straight = [&](float v) { return uint32_t(std::clamp(int(v * 255.0f / s.a + 0.5f), 0, 255)); };
                    out[size_t(y) * size_t(w) + size_t(x)] = uint32_t(std::clamp(int(s.a + 0.5f), 0, 255)) << 24 | straight(s.r) << 16 | straight(s.g) << 8 | straight(s.b);
                }
            return true;
        }

    private:
        static constexpr int Size = 192, Middle = Size / 2;
        Resources& res;
        SDL_Cursor* current = nullptr;
        std::map<uint64_t, SDL_Cursor*> made;

        SDL_Cursor* Cursor(const FrontEnd::Pointer& p, float scale)
        {
            std::vector<uint32_t> picture;
            int w = 0, h = 0, hotX = 0, hotY = 0;
            if (!Picture(p, scale, picture, w, h, hotX, hotY)) return nullptr;
            // (known by what it looks like, so a change of side, palette or assets makes another)
            uint64_t key = 1469598103934665603ull;
            auto add = [&](uint32_t v) { key = (key ^ v) * 1099511628211ull; };
            for (int v : { w, h, hotX, hotY }) add(uint32_t(v));
            for (uint32_t v : picture) add(v);
            if (auto it = made.find(key); it != made.end()) return it->second;
            SDL_Surface* surface = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_ARGB8888, picture.data(), w * int(sizeof(uint32_t)));
            SDL_Cursor* cursor = surface ? SDL_CreateColorCursor(surface, hotX, hotY) : nullptr;
            if (surface) SDL_DestroySurface(surface);
            if (!cursor) SDL_Log("Pointer: %s", SDL_GetError());
            made[key] = cursor;
            return cursor;
        }
    };
}
