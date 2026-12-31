// Link with the app's Release objects (excluding main) and multivideo_client.c
// built with B1_RENDER_TEST. Pass red and blue single-frame AV1 OBUs to multivideo.py.
#ifdef NDEBUG
#undef NDEBUG
#endif
#define SDL_MAIN_HANDLED
#include "gui/appmodel.h"
#include "path.h"
#include "streaming/session.h"
#include "streaming/video/windowrouter.h"
#include <QDir>
#include <QJSEngine>
#include <QQmlEngine>
#include <QTemporaryDir>
#include <cassert>

QAtomicInt g_AsyncLoggingEnabled = 0;

class SessionVideoTest {
    static void checkDisplaySettings()
    {
        AppModel model;
        model.m_Computer = QSharedPointer<NvComputer>::create();
        model.m_Computer->uuid = "host-a";
        assert(!model.hasMultipleMonitors());
        model.m_Computer->monitors = {1, 3, 1};
        assert(model.hasMultipleMonitors() && model.availableMonitors() == QVariantList{0});
        model.m_Computer->monitors = {1, 3, 5};
        NvApp app;
        app.id = 7;
        model.m_AllApps.append(app);
        QJSEngine engine;
        QQmlEngine::setObjectOwnership(&model, QQmlEngine::CppOwnership);
        engine.globalObject().setProperty("model", engine.newQObject(&model));
        auto result = engine.evaluate(
            "model.createSessionForApp(7, [2,0], {2:{width:1400,height:1050,fps:60,bitrateKbps:40000,localDisplay:'left'},"
            "0:{bitrateKbps:350000}})");
        auto* session = qobject_cast<Session*>(result.toQObject());
        assert(session && session->m_Displays.size() == 2);
        assert(session->m_Displays[0].id == 2 && session->m_Displays[0].width == 1400);
        assert(session->m_Displays[0].localDisplay == "left");
        assert(session->m_Displays[1].id == 0 && session->m_Displays[1].bitrateKbps == 350000);
        const auto saved = model.displaySettings();
        assert(saved.size() == 2 && saved["2"].toMap() == session->m_Displays[0].settings());
        model.m_Computer->uuid = "host-b";
        assert(model.displaySettings().isEmpty());
        model.m_Computer->uuid = "host-a";
        assert(!model.createSessionForApp(7, {2, 2}, saved));
        assert(!model.createSessionForApp(7, {1}, {}));
        assert(!model.createSessionForApp(7, {0}, {{"0", QVariantMap{{"fps", 10000}}}}));
        assert(model.displaySettings() == saved);
        delete model.createSessionForApp(7, {0}, {});
        assert(model.displaySettings() == saved);
        delete model.createSessionForApp(7, {2}, {{"2", QVariantMap{}}});
        assert(!model.displaySettings().contains("2") && model.displaySettings().contains("0"));
    }

    static void checkLayout()
    {
        const QVector<VideoWindowRouter::Display> screens = {
            {"right", {0, 0, 2560, 1400}, 0}, {"left", {-1400, 0, 1400, 1010}, 2}
        };
        LI_VIDEO_TRACK modes[3] = {};
        for (auto& mode : modes) {
            mode.width = 1920;
            mode.height = 1080;
        }
        auto placement = VideoWindowRouter::place(screens, 2, {"", ""}, modes);
        assert(placement[0].display == 2 && placement[0].rect.x < 0 && !placement[0].shared);
        assert(placement[1].display == 0 && placement[1].rect.x >= 0 && !placement[1].shared);
        placement = VideoWindowRouter::place(screens, 0, {"missing", "right"}, modes);
        assert(placement[0].display == 2 && placement[1].display == 0);
        placement = VideoWindowRouter::place(screens, 0, {"left", "", "left"}, modes);
        assert(placement[0].shared && !placement[1].shared && placement[2].shared);
        assert(!SDL_HasIntersection(&placement[0].rect, &placement[2].rect));
        placement = VideoWindowRouter::place({screens[0]}, 0, {"", "left"}, modes);
        assert(placement[0].shared && placement[1].shared);
        assert(!SDL_HasIntersection(&placement[0].rect, &placement[1].rect));

        const auto local = VideoWindowRouter::displays();
        assert(!local.isEmpty());
        for (const auto& screen : local) {
            placement = VideoWindowRouter::place(local, 0, {screen.key}, modes);
            const auto& rect = placement[0].rect;
            SDL_Window* window = SDL_CreateWindow("Placement", rect.x, rect.y, rect.w, rect.h, SDL_WINDOW_HIDDEN);
            assert(window && SDL_GetWindowDisplayIndex(window) == screen.index);
            fprintf(stderr, "Verified local screen %d at %d,%d\n", screen.index, rect.x, rect.y);
            SDL_DestroyWindow(window);
        }
        for (SDL_Rect bounds : {SDL_Rect{-1920, 0, 1920, 1040}, SDL_Rect{0, -1920, 1080, 1920}}) {
            for (int count = 2; count <= LI_MAX_VIDEO_STREAMS; count++) {
                LI_VIDEO_TRACK tracks[LI_MAX_VIDEO_STREAMS] = {};
                for (int i = 0; i < count; i++) {
                    tracks[i].width = i % 2 ? 1400 : 2560;
                    tracks[i].height = i % 2 ? 1050 : 1440;
                }
                const auto tiles = VideoWindowRouter::layout(bounds, tracks, count);
                for (int i = 0; i < count; i++) {
                    SDL_Rect intersection;
                    assert(SDL_IntersectRect(&bounds, &tiles[i], &intersection));
                    assert(SDL_RectEquals(&tiles[i], &intersection));
                    for (int j = 0; j < i; j++) {
                        assert(!SDL_HasIntersection(&tiles[i], &tiles[j]));
                    }
                }
            }
        }
    }

    static void createDecoder(Session& session)
    {
        auto& view = session.view();
        assert(session.chooseDecoder(StreamingPreferences::VDS_FORCE_SOFTWARE,
                                     StreamingPreferences::RS_AUTO, view.window, view.format,
                                     view.width, view.height, view.fps, false, false, false, view.decoder));
    }

public:
    static void run()
    {
        checkDisplaySettings();
        NvApp app;
        Session session({}, app, nullptr, {2, 0});
        Session::s_ActiveSession = &session;
        VideoWindowRouter router;
        checkLayout();
        for (int i = 0; i < 2; i++) {
            assert(LiSelectVideoStream(i));
            auto& output = session.view();
            output.window = SDL_CreateWindow("B1", 0, 0, 320, 180, SDL_WINDOW_HIDDEN);
            assert(output.window);
            router.add(output.window);
            SDL_Event motion = {};
            motion.type = SDL_MOUSEMOTION;
            motion.motion.windowID = SDL_GetWindowID(output.window);
            assert(router.streamFor(motion) == i);
            assert(Session::drSetup(VIDEO_FORMAT_AV1_MAIN8, 1280 - 640 * i, 720 - 240 * i,
                                    60 - 30 * i, nullptr, 0) == 0);
            createDecoder(session);
        }
        int seen = 0;
        bool rebuilt = false;
        const auto deadline = SDL_GetTicks64() + 5000;
        while (seen != 3) {
            assert(SDL_GetTicks64() < deadline);
            SDL_Event event;
            if (!SDL_WaitEventTimeout(&event, 50) || event.type != SDL_USEREVENT ||
                    event.user.code != SDL_CODE_FRAME_READY) {
                continue;
            }
            const int i = router.streamFor(event);
            assert(i >= 0 && i < 2 && LiSelectVideoStream(i));
            auto& output = session.view();
            output.decoder->renderFrameOnMainThread();
            SDL_Rect center = {160, 90, 1, 1};
            Uint8 pixel[4];
            assert(SDL_RenderReadPixels(SDL_GetRenderer(output.window), &center, SDL_PIXELFORMAT_RGBA32, pixel, 4) == 0);
            fprintf(stderr, "stream %d: RGB %d %d %d\n", i, pixel[0], pixel[1], pixel[2]);
            assert(pixel[2*i] > 180 && pixel[2-2*i] < 70 && pixel[1] < 70);
            seen |= 1 << i;
            if (seen == 3 && !rebuilt) {
                assert(LiSelectVideoStream(1));
                auto& secondary = session.view();
                delete secondary.decoder;
                secondary.decoder = nullptr;
                createDecoder(session);
                rebuilt = true;
                seen = 0;
                puts("secondary-ready");
                fflush(stdout);
            }
        }
        for (int i = 1; i >= 0; i--) {
            assert(LiSelectVideoStream(i));
            delete session.view().decoder;
            SDL_DestroyWindow(session.view().window);
        }
        Session::s_ActiveSession = nullptr;
    }
};

extern "C" void testRender(int argc, char** argv)
{
    QTemporaryDir settingsDir;
    const auto cwd = QDir::currentPath();
    assert(settingsDir.isValid() && QDir::setCurrent(settingsDir.path()));
    Path::initialize(true);
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName("MoonlightTests");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    SDL_SetMainReady();
    // This test waits for main-thread frame events and reads back SDL pixels.
    // Direct3D normally presents on a separate thread without those events.
    SDL_setenv("SDL_RENDER_DRIVER", "software", 1);
    assert(SDL_Init(SDL_INIT_VIDEO) == 0);
    SessionVideoTest::run();
    SDL_Quit();
    assert(QDir::setCurrent(cwd));
}
