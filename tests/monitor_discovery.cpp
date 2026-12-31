#ifdef NDEBUG
#undef NDEBUG
#endif
#include "backend/nvcomputer.h"
#include "settings/compatfetcher.h"

#include <cassert>
#include <cstdlib>

// Discovery must never invoke pairing, network or application launch services.
IdentityManager* IdentityManager::get() { std::abort(); }
QString IdentityManager::getUniqueId() { std::abort(); }
QSslConfiguration IdentityManager::getSslConfig() { std::abort(); }
bool CompatFetcher::isGfeVersionSupported(QString) { std::abort(); }
extern "C" const char* LiGetLaunchUrlQueryParameters() { std::abort(); }
extern "C" int LiComputeServerIdentityFromCert(const char*, const char*, uint16_t, PSERVER_IDENTITY*) { std::abort(); }
extern "C" void LiFreeServerIdentity(PSERVER_IDENTITY) { std::abort(); }

int main()
{
    NvComputer host;
    NvComputer update;
    const auto parse = [&](const QString& fields) {
        const auto modes = NvHTTP::getDisplayModeList(
            QStringLiteral("<root>") + fields +
            QStringLiteral("<SupportedDisplayMode><DisplayMode><Width>1920</Width>"
                           "<Height>1080</Height><RefreshRate>60</RefreshRate>"
                           "</DisplayMode></SupportedDisplayMode></root>"), &update.monitors);
        assert(modes.size() == 1 && modes[0].width == 1920);
    };
    const auto version = QStringLiteral("<MultiVideoVersion>1</MultiVideoVersion>");
    const auto count = QStringLiteral("<MonitorCount>3</MonitorCount>");
    const auto mask = QStringLiteral("<MonitorMask>5</MonitorMask>");
    parse(version + count + mask);
    assert(host.update(update));
    assert(!host.update(update));
    assert(host.monitors.version == 1 && host.monitors.count == 3);
    assert(!host.monitors.isAvailable(-1) && host.monitors.isAvailable(0));
    assert(!host.monitors.isAvailable(1) && host.monitors.isAvailable(2));
    assert(!host.monitors.isAvailable(3));
    STREAM_CONFIGURATION config {};
    config.width = 1920;
    config.height = 1080;
    config.fps = 60;
    config.clientRefreshRateX100 = 5994;
    config.bitrate = 18500;
    assert(!host.monitors.configureDisplays({1}, config));
    assert(host.monitors.configureDisplays({2}, config));
    const auto& track = config.videoStreams[0];
    assert(config.videoStreamCount == 1 && track.monitorId == 2);
    assert(track.width == 1920 && track.height == 1080 && track.fps == 60);
    assert(track.clientRefreshRateX100 == 5994 && track.bitrateKbps == 18500);
    assert(host.monitors.configureDisplays({0}, config) && config.videoStreamCount == 0);
    assert(!host.monitors.configureDisplays({}, config));
    assert(!host.monitors.configureDisplays({2, 2}, config));
    assert(!host.monitors.configureDisplays({2, 1}, config));
    assert(host.monitors.configureDisplays({2, 0}, config));
    assert(config.videoStreamCount == 2 && track.monitorId == 2);
    assert(config.videoStreams[1].monitorId == 0 && config.videoStreams[1].bitrateKbps == config.bitrate);

    NvDisplayRequest secondary(2);
    assert(secondary.load({{"width", 1400}, {"height", 1050}, {"fps", 60}, {"bitrateKbps", 40000}}));
    NvDisplayRequest primary(0);
    assert(primary.load({{"bitrateKbps", 350000}}));
    auto mixed = config;
    mixed.width = 2560;
    mixed.height = 1440;
    mixed.fps = 144;
    mixed.clientRefreshRateX100 = 14398;
    mixed.bitrate = 500000;
    auto original = mixed;
    assert(host.monitors.configureDisplays({secondary, primary}, mixed));
    assert(mixed.width == 1400 && mixed.height == 1050 && mixed.fps == 60 && !mixed.clientRefreshRateX100);
    assert(mixed.bitrate == 500000 && mixed.videoStreamCount == 2);
    assert(mixed.videoStreams[0].monitorId == 2 && mixed.videoStreams[0].bitrateKbps == 40000);
    const auto& inherited = mixed.videoStreams[1];
    assert(inherited.monitorId == 0 && inherited.width == 2560 && inherited.height == 1440);
    assert(inherited.fps == 144 && inherited.clientRefreshRateX100 == 14398 && inherited.bitrateKbps == 350000);
    mixed = original;
    assert(host.monitors.configureDisplays({primary, secondary}, mixed));
    assert(mixed.width == 2560 && mixed.height == 1440 && mixed.fps == 144 && mixed.clientRefreshRateX100 == 14398);
    assert(mixed.videoStreams[1].width == 1400 && mixed.videoStreams[1].height == 1050 && mixed.videoStreams[1].fps == 60);
    assert(host.monitors.configureDisplays({primary}, mixed));
    assert(!mixed.videoStreamCount && mixed.bitrate == 350000);
    assert(primary.load(secondary.settings()));
    assert(host.monitors.configureDisplays({primary}, mixed));
    assert(mixed.width == 1400 && mixed.height == 1050 && mixed.fps == 60 && mixed.bitrate == 40000);
    for (const auto& invalid : {QVariantMap{{"width", 255}}, QVariantMap{{"width", 8194}},
                                QVariantMap{{"height", 1051}}, QVariantMap{{"fps", 10000}},
                                QVariantMap{{"fps", "invalid"}}, QVariantMap{{"bitrateKbps", -1}},
                                QVariantMap{{"bitrateKbps", 500001}}}) {
        assert(!secondary.load(invalid));
        assert(!host.monitors.configureDisplays({primary, secondary}, mixed));
        assert(!mixed.videoStreamCount && mixed.bitrate == 40000);
    }
    parse(version + count + QStringLiteral("<MonitorMask>0</MonitorMask>"));
    assert(host.update(update) && host.monitors.version == 1 && host.monitors.mask == 0);
    assert(!host.monitors.configureDisplays({0}, config));
    parse(version + QStringLiteral("<MonitorCount>8</MonitorCount><MonitorMask>255</MonitorMask>"));
    assert(host.update(update) && host.monitors.isAvailable(7));
    assert(host.monitors.configureDisplays({7}, config) && track.monitorId == 7);
    parse({});
    assert(host.update(update) && host.monitors.version == 0 && host.monitors.count == 1);
    for (const auto& fields : {version + count, version + count + count + mask,
                               version + count + mask + mask, version + version + count + mask,
                               version + count + QStringLiteral("<MonitorMask>8</MonitorMask>"),
                               version + count + QStringLiteral("<MonitorMask>+5</MonitorMask>"),
                               version + count + QStringLiteral("<MonitorMask>5x</MonitorMask>"),
                               version + count + QStringLiteral("<MonitorMask>4294967296</MonitorMask>"),
                               version + QStringLiteral("<MonitorCount>9</MonitorCount>") + mask,
                               QStringLiteral("<MultiVideoVersion>2</MultiVideoVersion>") + count + mask}) {
        parse(fields);
        assert(update.monitors.version == 0 && update.monitors.mask == 1);
    }
}
