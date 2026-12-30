// MODERN (the HUD scale, docs/MODERN.md): the panels drawn at another size than the picture they lie on.
// The picture is scaled into a buffer of the panels' size, the panels are drawn on that as they are drawn in the
// game (so their see-through parts mix with what is under them), and every pixel the panels changed is put back
// on the picture, scaled; the rest of the picture is left as it was, untouched by the scaling.
#pragma once
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace wow
{
    namespace scaling
    {
        // where a target's column or row comes from: the two of the source it lies between and the second's share of
        // 256 (16.16 steps through the source, sampled at the pixels' middles)
        struct Step { int first, second; uint32_t weight; };
        struct Steps
        {
            std::vector<Step> at;
            Steps(int source, int target) : at(size_t(std::max(0, target)))
            {
                const int64_t step = (int64_t(source) << 16) / std::max(1, target);
                for (int i = 0; i < target; i++)
                {
                    int64_t f = step * i + step / 2 - 0x8000;
                    if (f < 0) f = 0;
                    const int first = std::min(source - 1, int(f >> 16));
                    at[size_t(i)] = { first, std::min(source - 1, first + 1), uint32_t(f & 0xFFFF) >> 8 };
                }
            }
        };

        // four pixels mixed, red and blue together in one 64-bit sum (24 bits each is all a channel comes to)
        inline uint32_t Mix(const uint32_t* r0, const uint32_t* r1, const Step& h, uint32_t wy)
        {
            const uint32_t a = r0[h.first], b = r0[h.second], c = r1[h.first], d = r1[h.second];
            const uint64_t wx = h.weight, ux = 256 - wx, uy = 256 - wy;
            auto apart = [](uint32_t p) { return uint64_t(p & 0xFF) | uint64_t(p & 0xFF0000) << 16; };
            const uint64_t rb = (apart(a) * ux + apart(b) * wx) * uy + (apart(c) * ux + apart(d) * wx) * wy;
            const uint32_t g = uint32_t((((a >> 8) & 0xFF) * ux + ((b >> 8) & 0xFF) * wx) * uy + (((c >> 8) & 0xFF) * ux + ((d >> 8) & 0xFF) * wx) * wy);
            return 0xFF000000u | (uint32_t(rb >> 32) & 0xFF0000u) | ((g >> 8) & 0xFF00u) | (uint32_t(rb >> 16) & 0xFFu);
        }

        // the rows of a large picture shared between a few threads that wait for the next one (one caller at a time:
        // any other does its own rows itself)
        class Pool
        {
        public:
            static Pool& Get() { static Pool pool; return pool; }
            void Run(int rows, const std::function<void(int, int)>& work)
            {
                std::unique_lock<std::mutex> only(callers, std::try_to_lock);
                if (!only.owns_lock() || threads.empty() || rows < 128) { work(0, rows); return; }
                {
                    std::lock_guard<std::mutex> l(lock);
                    job = &work;
                    total = rows;
                    left = int(threads.size());
                    turn++;
                }
                wake.notify_all();
                Part(int(threads.size()), work, rows);
                std::unique_lock<std::mutex> l(lock);
                done.wait(l, [&] { return left == 0; });
                job = nullptr;
            }

        private:
            Pool()
            {
                const int most = std::clamp(int(std::thread::hardware_concurrency()) - 1, 0, 5);
                for (int i = 0; i < most; i++) threads.emplace_back([this, i] { Wait(i); });
            }
            ~Pool()
            {
                { std::lock_guard<std::mutex> l(lock); closing = true; }
                wake.notify_all();
                for (std::thread& t : threads) t.join();
            }
            void Part(int i, const std::function<void(int, int)>& work, int rows) const
            {
                const int parts = int(threads.size()) + 1;
                work(int(int64_t(rows) * i / parts), int(int64_t(rows) * (i + 1) / parts));
            }
            void Wait(int i)
            {
                uint64_t seen = 0;
                std::unique_lock<std::mutex> l(lock);
                for (;;)
                {
                    wake.wait(l, [&] { return closing || turn != seen; });
                    if (closing) return;
                    seen = turn;
                    const std::function<void(int, int)>* work = job;
                    const int rows = total;
                    l.unlock();
                    Part(i, *work, rows);
                    l.lock();
                    if (--left == 0) done.notify_one();
                }
            }
            std::mutex callers, lock;
            std::condition_variable wake, done;
            std::vector<std::thread> threads;
            const std::function<void(int, int)>* job = nullptr;
            int total = 0, left = 0;
            uint64_t turn = 0;
            bool closing = false;
        };
        inline void Rows(int rows, const std::function<void(int, int)>& work) { Pool::Get().Run(rows, work); }
    }

    // one picture into another of a different size: each pixel the nearest when the target is a whole number of
    // times the source, else the four around it mixed
    inline void ScaleInto(const uint32_t* src, int sw, int sh, uint32_t* dst, int dw, int dh)
    {
        if (sw == dw && sh == dh) { std::copy(src, src + size_t(sw) * size_t(sh), dst); return; }
        if (dw % sw == 0 && dh % sh == 0 && dw / sw == dh / sh)
        {
            const int n = dw / sw;
            for (int y = 0; y < dh; y++)
            {
                const uint32_t* in = src + size_t(y / n) * size_t(sw);
                uint32_t* out = dst + size_t(y) * size_t(dw);
                for (int x = 0; x < dw; x++) out[x] = in[x / n];
            }
            return;
        }
        const scaling::Steps across(sw, dw), down(sh, dh);
        scaling::Rows(dh, [&](int from, int to) {
            for (int y = from; y < to; y++)
            {
                const scaling::Step& v = down.at[size_t(y)];
                const uint32_t* r0 = src + size_t(v.first) * size_t(sw);
                const uint32_t* r1 = src + size_t(v.second) * size_t(sw);
                uint32_t* out = dst + size_t(y) * size_t(dw);
                for (int x = 0; x < dw; x++) out[x] = scaling::Mix(r0, r1, across.at[size_t(x)], v.weight);
            }
        });
    }

    // picture: pw x ph, already holding what lies under the panels. draw(pixels, w, h) draws the panels on a
    // w x h picture. under / over are buffers kept between frames.
    template <typename DrawPanels>
    void LayPanels(uint32_t* picture, int pw, int ph, int panelW, int panelH, std::vector<uint32_t>& under, std::vector<uint32_t>& over, DrawPanels draw)
    {
        if (panelW == pw && panelH == ph) { draw(picture, pw, ph); return; }
        const size_t count = size_t(panelW) * size_t(panelH);
        under.resize(count);
        ScaleInto(picture, pw, ph, under.data(), panelW, panelH);
        over = under;
        draw(over.data(), panelW, panelH);
        // which of the panels' pixels changed, widened by one so a scaled edge takes its neighbours with it
        std::vector<uint8_t> changed(count, 0);
        bool any = false;
        std::vector<uint8_t> rowChanged(size_t(panelH), 0);
        for (int y = 0; y < panelH; y++)
        {
            const size_t row = size_t(y) * size_t(panelW);
            if (std::memcmp(over.data() + row, under.data() + row, size_t(panelW) * sizeof(uint32_t)) == 0) continue;
            for (int j = std::max(0, y - 1); j <= std::min(panelH - 1, y + 1); j++) rowChanged[size_t(j)] = 1;
            for (int x = 0; x < panelW; x++)
                if (over[size_t(y) * size_t(panelW) + size_t(x)] != under[size_t(y) * size_t(panelW) + size_t(x)])
                {
                    any = true;
                    for (int j = std::max(0, y - 1); j <= std::min(panelH - 1, y + 1); j++)
                        for (int i = std::max(0, x - 1); i <= std::min(panelW - 1, x + 1); i++) changed[size_t(j) * size_t(panelW) + size_t(i)] = 1;
                }
        }
        if (!any) return;
        // the panels put back on the picture, scaled: only the pixels they changed are worked out (the whole picture
        // was, twice a frame, which took longer than the rest of the drawing at 1920 x 1080)
        const bool whole = pw % panelW == 0 && ph % panelH == 0 && pw / panelW == ph / panelH;     // (as ScaleInto)
        const scaling::Steps across(panelW, pw), down(panelH, ph);
        std::vector<int> column(static_cast<size_t>(pw));
        for (int x = 0; x < pw; x++) column[size_t(x)] = int(int64_t(x) * panelW / pw);
        for (int y = 0; y < ph; y++)
        {
            const int hy = int(int64_t(y) * panelH / ph);
            if (!rowChanged[size_t(hy)]) continue;
            const uint8_t* marks = changed.data() + size_t(hy) * size_t(panelW);
            const uint32_t* same = over.data() + size_t(hy) * size_t(panelW);
            const scaling::Step& v = down.at[size_t(y)];
            const uint32_t* r0 = over.data() + size_t(v.first) * size_t(panelW);
            const uint32_t* r1 = over.data() + size_t(v.second) * size_t(panelW);
            uint32_t* out = picture + size_t(y) * size_t(pw);
            for (int x = 0; x < pw; x++)
                if (marks[column[size_t(x)]]) out[x] = whole ? same[column[size_t(x)]] : scaling::Mix(r0, r1, across.at[size_t(x)], v.weight);
        }
    }
}
