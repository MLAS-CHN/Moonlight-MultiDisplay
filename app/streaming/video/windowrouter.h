#pragma once

#include "decoder.h"

#include <array>

#define SDL_CODE_FLUSH_WINDOW_EVENT_BARRIER 100

// SDL window IDs are unrelated to either host device IDs or negotiated stream indices.
class VideoWindowRouter
{
public:
    using Tiles = std::array<SDL_Rect, LI_MAX_VIDEO_STREAMS>;

    // All windows must share one grid even when their aspect ratios differ.
    static Tiles layout(SDL_Rect bounds, const LI_VIDEO_TRACK* tracks, int count)
    {
        Tiles best = {};
        qint64 bestArea = 0;
        for (int columns = 1; columns <= count; columns++) {
            const int rows = (count + columns - 1) / columns;
            const int cellWidth = bounds.w / columns;
            const int cellHeight = bounds.h / rows;
            if (cellWidth <= 24 || cellHeight <= 64) {
                continue;
            }
            Tiles candidate = {};
            qint64 area = 0;
            for (int i = 0; i < count; i++) {
                const int width = tracks[i].width;
                const int height = tracks[i].height;
                const double scale = qMin(1.0, qMin((cellWidth - 24.0) / width, (cellHeight - 64.0) / height));
                const int w = int(width * scale) & ~1;
                const int h = int(height * scale) & ~1;
                candidate[i] = {bounds.x + (i % columns) * cellWidth + (cellWidth - w) / 2,
                                bounds.y + (i / columns) * cellHeight + (cellHeight - h) / 2 + 16, w, h};
                area += qint64(w) * h;
            }
            if (area > bestArea) {
                bestArea = area;
                best = candidate;
            }
        }
        return best;
    }

    void add(SDL_Window* window)
    {
        SDL_assert(m_Count < LI_MAX_VIDEO_STREAMS);
        m_Ids[m_Count++] = SDL_GetWindowID(window);
    }

    int streamFor(const SDL_Event& event) const
    {
        Uint32 id = 0;
        switch (event.type) {
        case SDL_USEREVENT:
            if (event.user.code == SDL_CODE_FRAME_READY || event.user.code == SDL_CODE_VIDEO_RESET ||
                    event.user.code == SDL_CODE_FLUSH_WINDOW_EVENT_BARRIER) {
                auto index = reinterpret_cast<uintptr_t>(event.user.data1);
                return index < static_cast<uintptr_t>(m_Count) ? int(index) : -1;
            }
            break;
        case SDL_WINDOWEVENT:
            id = event.window.windowID;
            break;
        case SDL_KEYUP:
        case SDL_KEYDOWN:
            id = event.key.windowID;
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            id = event.button.windowID;
            break;
        case SDL_MOUSEMOTION:
            id = event.motion.windowID;
            break;
        case SDL_MOUSEWHEEL:
            id = event.wheel.windowID;
            break;
#if SDL_VERSION_ATLEAST(2, 0, 12)
        case SDL_FINGERDOWN:
        case SDL_FINGERMOTION:
        case SDL_FINGERUP:
            id = event.tfinger.windowID;
            break;
#endif
        }
        if (!id) {
            return 0;
        }
        for (int i = 0; i < m_Count; i++) {
            if (id == m_Ids[i]) {
                return i;
            }
        }
        return -1;
    }

private:
    int m_Count = 0;
    Uint32 m_Ids[LI_MAX_VIDEO_STREAMS] = {};
};
