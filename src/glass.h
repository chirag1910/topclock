// Liquid glass: Windows has no such material, so the pixels behind the notch are read back and put through a lens.
// The flat middle only softens what is behind it; towards the rim the glass curves, bending the surroundings in,
// splitting them slightly by colour and catching light along the edge.
#pragma once
#include <windows.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <vector>

// The notch silhouette in window pixels: flat against the screen edge, flared ears, rounded bottom corners.
struct Outline {
    float left, right, top, bottom, ear, radius;

    // Signed distance to the edge, negative inside. The top is the screen edge, so it never counts as an edge.
    float distance(float x, float y) const {
        float half = (right - left) / 2, cx = left + half;
        if (ear > 0 && y < top + ear) {
            float up = top + ear - (y > top ? y : top);
            half += ear - sqrtf(fmaxf(0.0f, ear * ear - up * up));
        }
        float dx = fabsf(x - cx) - half, dy = y - bottom;
        if (dx > -radius && dy > -radius) {
            float qx = dx + radius, qy = dy + radius;
            return sqrtf(qx * qx + qy * qy) - radius;
        }
        return dx > dy ? dx : dy;
    }
};

class Glass {
public:
    std::vector<uint32_t> behind; // what is on screen under the window, BGRA
    std::vector<uint32_t> pixels; // the finished material, premultiplied BGRA

    // Reads the screen under the window. Returns true when it differs from last time.
    bool capture(int x, int y, int w, int h) {
        resize(w, h);
        HDC screen = GetDC(nullptr);
        BitBlt(dc_, 0, 0, w, h, screen, x, y, SRCCOPY);
        ReleaseDC(nullptr, screen);
        GdiFlush();
        if (!memcmp(behind.data(), bits_, behind.size() * 4)) return false;
        memcpy(behind.data(), bits_, behind.size() * 4);
        return true;
    }

    void resize(int w, int h) {
        if (w == w_ && h == h_) return;
        w_ = w;
        h_ = h;
        behind.assign((size_t)w * h, 0);
        pixels.assign((size_t)w * h, 0);
        if (bitmap_) DeleteObject(bitmap_);
        if (!dc_) dc_ = CreateCompatibleDC(nullptr);
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof info.bmiHeader;
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        bitmap_ = CreateDIBSection(dc_, &info, DIB_RGB_COLORS, &bits_, nullptr, 0);
        SelectObject(dc_, bitmap_);
    }

    void shade(const Outline& o, float scale) {
        blur((int)lroundf(1.6f * scale));
        const float bezel = 13.0f * scale, bend = 17.0f * scale;

        // a bright backdrop needs a darker glass for white text to stay readable
        float light = 0;
        for (size_t i = 0; i < soft_.size(); i += 7) {
            uint32_t p = soft_[i];
            light += ((p & 255) * 0.07f + ((p >> 8) & 255) * 0.72f + ((p >> 16) & 255) * 0.21f) / 255.0f;
        }
        light /= (float)(soft_.size() / 7 + 1);
        const float dim = 0.12f + 0.40f * light;

        for (int py = 0; py < h_; ++py) {
            for (int px = 0; px < w_; ++px) {
                uint32_t& out = pixels[(size_t)py * w_ + px];
                float x = px + 0.5f, y = py + 0.5f, d = o.distance(x, y);
                float cover = fminf(1.0f, fmaxf(0.0f, 0.5f - d));
                if (cover <= 0) { out = 0; continue; }

                float nx = o.distance(x + 1, y) - o.distance(x - 1, y), ny = o.distance(x, y + 1) - o.distance(x, y - 1);
                float length = sqrtf(nx * nx + ny * ny);
                if (length > 0) { nx /= length; ny /= length; }

                float depth = fmaxf(0.0f, -d);
                float curve = fmaxf(0.0f, 1.0f - depth / bezel); // 0 in the flat middle, 1 at the rim
                float shift = bend * curve * curve;

                float rgb[3]; // red, green, blue, each bent a little differently
                const float spread[3] = { 1.14f, 1.0f, 0.86f };
                for (int c = 0; c < 3; ++c)
                    rgb[c] = sample(x + nx * shift * spread[c], y + ny * shift * spread[c], 16 - 8 * c);

                float grey = rgb[0] * 0.21f + rgb[1] * 0.72f + rgb[2] * 0.07f;
                // light from the upper left, answered faintly on the opposite side
                float facing = nx * -0.55f + ny * -0.83f;
                float glint = facing * facing * (facing > 0 ? 1.0f : 0.7f);
                float edge = fmaxf(0.0f, 1.0f - depth / (1.4f * scale));
                float shine = edge * (60 + 215 * glint) + curve * curve * curve * (10 + 55 * glint);

                uint32_t result = (uint32_t)lroundf(cover * 255) << 24;
                for (int c = 0; c < 3; ++c) {
                    float v = grey + (rgb[c] - grey) * 1.45f; // glass deepens colour
                    v = v * (1 - dim) + 6 * dim + shine;
                    v = fminf(255.0f, fmaxf(0.0f, v)) * cover;
                    result |= (uint32_t)lroundf(v) << (16 - 8 * c);
                }
                out = result;
            }
        }
    }

private:
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    void* bits_ = nullptr;
    int w_ = 0, h_ = 0;
    std::vector<uint32_t> soft_, pass_;

    // two box passes, horizontal then vertical
    void blur(int r) {
        if (r < 1) r = 1;
        pass_.resize(behind.size());
        soft_.resize(behind.size());
        auto line = [r](const uint32_t* from, uint32_t* to, int count, int step) {
            for (int i = 0; i < count; ++i) {
                unsigned b = 0, g = 0, red = 0, n = 0;
                for (int k = i - r; k <= i + r; ++k, ++n) {
                    uint32_t p = from[(k < 0 ? 0 : k >= count ? count - 1 : k) * step];
                    b += p & 255;
                    g += (p >> 8) & 255;
                    red += (p >> 16) & 255;
                }
                to[i * step] = (b / n) | (g / n) << 8 | (red / n) << 16;
            }
        };
        for (int y = 0; y < h_; ++y) line(&behind[(size_t)y * w_], &pass_[(size_t)y * w_], w_, 1);
        for (int x = 0; x < w_; ++x) line(&pass_[x], &soft_[x], h_, w_);
    }

    // bilinear read of one channel of the softened backdrop
    float sample(float x, float y, int shift) const {
        x = fminf((float)w_ - 1.001f, fmaxf(0.0f, x - 0.5f));
        y = fminf((float)h_ - 1.001f, fmaxf(0.0f, y - 0.5f));
        int ix = (int)x, iy = (int)y;
        float fx = x - ix, fy = y - iy;
        const uint32_t* p = &soft_[(size_t)iy * w_ + ix];
        auto at = [shift](uint32_t v) { return (float)((v >> shift) & 255); };
        float a = at(p[0]) + (at(p[1]) - at(p[0])) * fx, b = at(p[w_]) + (at(p[w_ + 1]) - at(p[w_])) * fx;
        return a + (b - a) * fy;
    }
};
