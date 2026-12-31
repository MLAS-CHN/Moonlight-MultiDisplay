#pragma once

#include "decoder.h"

#include <array>
#include <QVector>

#define SDL_CODE_FLUSH_WINDOW_EVENT_BARRIER 100

// SDL window IDs are unrelated to either host device IDs or negotiated stream indices.
class VideoWindowRouter
{
public:
    using Tiles = std::array<SDL_Rect, LI_MAX_VIDEO_STREAMS>;

    struct Display {
        QString key;
        SDL_Rect bounds;
        int index;
    };

    static QVector<Display> displays()
    {
        QVector<Display> result;
        const int count = SDL_GetNumVideoDisplays();
        for (int i = 0; i < count; i++) {
            SDL_Rect bounds;
            if (SDL_GetDisplayBounds(i, &bounds) != 0) {
                continue;
            }
            // SDL indices can change between the picker and session startup.
            const auto name = QString::fromUtf8(SDL_GetDisplayName(i));
            const auto key = QStringLiteral("%1,%2/%3").arg(bounds.x).arg(bounds.y).arg(name);
            if (SDL_GetDisplayUsableBounds(i, &bounds) != 0) {
                SDL_GetDisplayBounds(i, &bounds);
            }
            result.append(Display{key, bounds, i});
        }
        return result;
    }

    struct Placement {
        SDL_Rect rect = {};
        int display = -1;
        bool shared = false;
    };

    using Placements = std::array<Placement, LI_MAX_VIDEO_STREAMS>;

    static Placements place(const QVector<Display>& screens, int initialDisplay,
                            const QStringList& requests, const LI_VIDEO_TRACK* tracks)
    {
        Placements result = {};
        if (screens.isEmpty() || requests.size() > LI_MAX_VIDEO_STREAMS) {
            return result;
        }
        QVector<QVector<int>> groups(screens.size());
        int first = 0;
        for (int d = 0; d < screens.size(); d++) {
            if (screens[d].index == initialDisplay) {
                first = d;
            }
        }
        // Reserve all explicit choices before assigning automatic or stale ones.
        for (int i = 0; i < requests.size(); i++) {
            for (int d = 0; d < screens.size(); d++) {
                if (requests[i] == screens[d].key) {
                    groups[d].append(i);
                    result[i].display = screens[d].index;
                    break;
                }
            }
        }
        for (int i = 0; i < requests.size(); i++) {
            if (result[i].display >= 0) {
                continue;
            }
            int target = first;
            for (int d = 0; d < screens.size(); d++) {
                if (groups[d].size() < groups[target].size()) {
                    target = d;
                }
            }
            groups[target].append(i);
            result[i].display = screens[target].index;
        }
        for (int d = 0; d < screens.size(); d++) {
            const auto& group = groups[d];
            std::array<LI_VIDEO_TRACK, LI_MAX_VIDEO_STREAMS> modes = {};
            for (int j = 0; j < group.size(); j++) {
                modes[j] = tracks[group[j]];
            }
            const auto tiles = layout(screens[d].bounds, modes.data(), int(group.size()));
            for (int j = 0; j < group.size(); j++) {
                auto& placement = result[group[j]];
                placement.rect = tiles[j];
                placement.shared = group.size() > 1;
            }
        }
        return result;
    }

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
