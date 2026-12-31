// Loopback test client for tests/multivideo.py. Uses real RTSP and video workers.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "Limelight-internal.h"
#include <stdatomic.h>
#include <assert.h>

static int started, stopped, cleaned;
static bool failSecond;
#ifdef B1_RENDER_TEST
void testRender(int argc, char** argv);
#endif
static PLT_THREAD serverThread;
static atomic_uint observed;
enum { START0 = 1, START1 = 2, START_B = 4, IDR1 = 8, ABS0 = 16, ABS1 = 32, REL = 64, HDR1 = 128,
       RFI0 = 256, LTR1 = 512, FEC0 = 1024, FEC1 = 2048 };

static void hdrChanged(bool enabled) {
    assert(enabled && LiGetVideoStreamIndex() == 1);
    atomic_fetch_or(&observed, HDR1);
}

static unsigned le16(const unsigned char* p) { return p[0] | (p[1] << 8); }

static void sendHdr(ENetPeer* peer) {
    unsigned char body[9 + sizeof(SS_HDR_METADATA)] = {0, 0x56, 5 + sizeof(SS_HDR_METADATA), 0, 1, 0, 0x0e, 1, 1};
    unsigned char packet[24 + sizeof(body)] = {1, 0, 20 + sizeof(body), 0, 1};
    unsigned char iv[12] = {1};
    iv[10] = 'H';
    iv[11] = 'C';
    int size = sizeof(body);
    PPLT_CRYPTO_CONTEXT ctx = PltCreateCryptoContext(0);
    assert(PltEncryptMessage(ctx, ALGORITHM_AES_GCM, 0, (unsigned char*)StreamConfig.remoteInputAesKey,
                             16, iv, sizeof(iv), packet + 8, 16, body, size, packet + 24, &size));
    PltDestroyCryptoContext(ctx);
    assert(enet_peer_send(peer, 0, enet_packet_create(packet, sizeof(packet), ENET_PACKET_FLAG_RELIABLE)) == 0);
}

static void serveControl(void* context) {
    ENetHost* server = context;
    ENetEvent event;
    PPLT_CRYPTO_CONTEXT ctx = PltCreateCryptoContext(CTRL_CHANNEL_COUNT);
    while (!PltIsThreadInterrupted(&serverThread)) {
        int rc = enet_host_service(server, &event, 10);
        assert(rc >= 0);
        if (!rc) continue;
        if (event.type == ENET_EVENT_TYPE_CONNECT) assert(event.data == 42);
        if (event.type != ENET_EVENT_TYPE_RECEIVE) continue;
        unsigned char* p = event.packet->data;
        int length = (int)event.packet->dataLength;
        assert(length >= 28 && le16(p) == 1 && le16(p + 2) == length - 4);
        unsigned char iv[12] = {0}, body[512];
        memcpy(iv, p + 4, 4);
        iv[10] = iv[11] = 'C';
        unsigned seq = le16(p + 4) | (le16(p + 6) << 16);
        int size = sizeof(body);
        assert(length - 24 <= size);
        assert(PltDecryptMessage(ctx, ALGORITHM_AES_GCM, 0, event.channelID, seq,
                                 (unsigned char*)StreamConfig.remoteInputAesKey, 16, iv, sizeof(iv),
                                 p + 8, 16, p + 24, length - 24, body, &size));
        assert(size == length - 24 && le16(body + 2) == size - 4);
        unsigned type = le16(body);
        if (type == 0x5600) {
            assert(size >= 8 && body[4] < StreamConfig.videoStreamCount && !body[5]);
            unsigned inner = le16(body + 6);
            if (inner == 0x0302) {
                assert(size == 10);
                if (event.channelID == CTRL_CHANNEL_GENERIC) {
                    atomic_fetch_or(&observed, body[4] ? START1 : START0);
                }
                else {
                    assert(body[4] == 1 && event.channelID == CTRL_CHANNEL_URGENT);
                    atomic_fetch_or(&observed, IDR1);
                }
            }
            else if (inner == 0x0301) {
                assert(size == 32 && !body[4] && le16(body + 8) == 7 && le16(body + 16) == 9);
                atomic_fetch_or(&observed, RFI0);
            }
            else if (inner == 0x0350) {
                assert(size == 16 && body[4] && le16(body + 8) == 11);
                atomic_fetch_or(&observed, LTR1);
            }
            else if (inner == SS_FRAME_FEC_PTYPE) {
                assert(size == 8 + sizeof(SS_FRAME_FEC_STATUS));
                assert(body[8] == 20 + body[4]);
                atomic_fetch_or(&observed, body[4] ? FEC1 : FEC0);
            }
            else if (inner == 0x0206) {
                assert(size >= 20 && body[12] == 5 && body[17] == 10 + body[4]);
                atomic_fetch_or(&observed, body[4] ? ABS1 : ABS0);
            }
        }
        else if (type == 0x0307) {
            atomic_fetch_or(&observed, START_B);
            if (StreamConfig.videoStreamCount == 2) sendHdr(event.peer);
        }
        else if (type == 0x0302) {
            assert(!StreamConfig.videoStreamCount);
            atomic_fetch_or(&observed, START0);
        }
        else if (type == 0x0206) {
            assert(size >= 12 && body[8] != 5);
            if (body[8] == 7) atomic_fetch_or(&observed, REL);
        }
        enet_packet_destroy(event.packet);
    }
    PltDestroyCryptoContext(ctx);
}

static int setup(int format, int width, int height, int fps, void* context, int flags) {
    int i = LiGetVideoStreamIndex();
    assert(format == VIDEO_FORMAT_AV1_MAIN8);
    assert(width == 1280 - i * 640 && height == 720 - i * 240 && fps == 60 - i * 30);
    assert(context == &StreamConfig.videoStreams[i]);
    return failSecond && i == 1 ? -42 : 0;
}

static void start(void) { started |= 1 << LiGetVideoStreamIndex(); }
static void stop(void) { stopped |= 1 << LiGetVideoStreamIndex(); }
static void cleanup(void) { cleaned |= 1 << LiGetVideoStreamIndex(); }
static void terminated(int code) { fprintf(stderr, "Unexpected termination: %d\n", code); abort(); }

int main(int argc, char** argv) {
    assert(argc == 3);
    assert(initializePlatform() == 0);
    RemoteAddr.ss_family = LocalAddr.ss_family = AF_INET;
    ((struct sockaddr_in*)&RemoteAddr)->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    LocalAddr = RemoteAddr;
    AddrLen = sizeof(struct sockaddr_in);
    AppVersionQuad[0] = 7;
    AppVersionQuad[1] = 1;
    AppVersionQuad[2] = 450;
    AppVersionQuad[3] = -1;
    RtspPortNumber = (uint16_t)atoi(argv[1]);
    bool recovery = !strcmp(argv[2], "fec-recovery");
    bool failure = !strcmp(argv[2], "fec-failure");
    bool legacy = recovery || failure || !strcmp(argv[2], "legacy");
    bool single = !strcmp(argv[2], "single-secondary");
    bool deferred = !strcmp(argv[2], "deferred");
    failSecond = !strcmp(argv[2], "rollback");
    StreamConfig.videoStreamCount = legacy ? 0 : single ? 1 : 2;
    StreamConfig.videoStreams[0] = (LI_VIDEO_TRACK){2, 1280, 720, 60, 5994, 30000, &StreamConfig.videoStreams[0]};
    StreamConfig.videoStreams[1] = (LI_VIDEO_TRACK){0, 640, 480, 30, 0, 10000, &StreamConfig.videoStreams[1]};
    StreamConfig.width = 1280;
    StreamConfig.height = 720;
    StreamConfig.fps = 60;
    StreamConfig.clientRefreshRateX100 = 5994;
    StreamConfig.bitrate = 25000;
    StreamConfig.packetSize = 1024;
    StreamConfig.streamingRemotely = STREAM_CFG_LOCAL;
    StreamConfig.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
    StreamConfig.supportedVideoFormats = VIDEO_FORMAT_AV1_MAIN8;
    SERVER_INFORMATION host = {0};
    host.serverCodecModeSupport = SCM_AV1_MAIN8;
    VideoCallbacks.capabilities = CAPABILITY_PULL_RENDERER;
    if (deferred || failSecond || single) VideoCallbacks.capabilities |= CAPABILITY_DEFER_VIDEO_PING;
    if (!legacy) VideoCallbacks.capabilities |= CAPABILITY_REFERENCE_FRAME_INVALIDATION_AV1;
    VideoCallbacks.setup = setup;
    VideoCallbacks.start = start;
    VideoCallbacks.stop = stop;
    VideoCallbacks.cleanup = cleanup;
    ListenerCallbacks.connectionTerminated = terminated;
    ListenerCallbacks.setHdrMode = hdrChanged;
    ENetAddress addr;
    enet_address_set_address(&addr, (struct sockaddr*)&LocalAddr, AddrLen);
    ENetHost* server = enet_host_create(AF_INET, &addr, 1, CTRL_CHANNEL_COUNT, 0, 0);
    assert(server && enet_socket_get_address(server->socket, &addr) == 0);
    printf("%u\n", ntohs(((struct sockaddr_in*)&addr.address)->sin_port));
    fflush(stdout);
    assert(initializeAudioStream() == 0);
    int rc = performRtspHandshake(&host);
    if (!strcmp(argv[2], "reject")) {
        assert(rc != 0 && !VideoEndpoints[0].port && !VideoEndpoints[1].port);
    }
    else {
        assert(rc == 0);
        assert(!LiSelectVideoStream(-1) && !LiSelectVideoStream(videoStreamCount()));
        assert(initializeControlStream() == 0);
        assert(EncryptionFeaturesEnabled & SS_ENC_CONTROL_V2);
        assert(PltCreateThread("TestHost", serveControl, server, &serverThread) == 0);
        assert(startControlStream() == 0);
        if (videoStreamCount() == 2) {
            assert(initializeInputStream() == 0 && startInputStream() == 0);
            assert(LiSendMousePositionEvent(10, 20, 1280, 720) == 0);
            connectionDetectedFrameLoss(7, 9);
            assert(LiSelectVideoStream(1));
            assert(LiSendMousePositionEvent(11, 20, 640, 480) == 0);
            assert(LiSendMouseMoveEvent(1, 2) == 0);
            LiRequestIdrFrame();
            connectionReceivedCompleteFrame(11, true);
            assert(LiSelectVideoStream(0));
            SS_FRAME_FEC_STATUS status = {0};
            status.frameIndex = 20;
            connectionSendFrameFecStatus(&status);
            assert(LiSelectVideoStream(1));
            status.frameIndex = 21;
            connectionSendFrameFecStatus(&status);
            assert(LiSelectVideoStream(0));
        }
        uint64_t timeout = PltGetMillis() + 3000;
        unsigned expected = videoStreamCount() == 1 ? START0 | START_B :
            START0 | START1 | START_B | IDR1 | ABS0 | ABS1 | REL | HDR1 | RFI0 | LTR1 | FEC0 | FEC1;
        while (atomic_load(&observed) != expected) {
            if (PltGetMillis() > timeout) {
                fprintf(stderr, "Control events received: %x\n", atomic_load(&observed));
                abort();
            }
            PltSleepMs(1);
        }
        assert(!LiGetCurrentHostDisplayHdrMode());
        if (videoStreamCount() == 2) {
            assert(LiSelectVideoStream(1) && LiGetCurrentHostDisplayHdrMode());
            assert(LiSelectVideoStream(0));
            stopInputStream();
            destroyInputStream();
        }
        initializeVideoStream();
        rc = startVideoStream(&StreamConfig.videoStreams[0], 0);
        if (deferred) {
            assert(rc == 0);
            puts("waiting-for-renderers");
            fflush(stdout);
            assert(getchar() == 'R');
            LiNotifyVideoRenderersReady();
        }
        if (failSecond) {
            assert(rc == -42 && started == 1 && stopped == 1 && cleaned == 1);
        }
        else {
            assert(rc == 0);
#ifdef B1_RENDER_TEST
            testRender(argc, argv);
#else
            for (int i = videoStreamCount() - 1; i >= 0; i--) {
                assert(LiSelectVideoStream(i));
                VIDEO_FRAME_HANDLE handle;
                PDECODE_UNIT unit;
                uint64_t deadline = PltGetMillis() + 3000;
                while (!LiPollNextVideoFrame(&handle, &unit)) {
                    assert(PltGetMillis() < deadline);
                    PltSleepMs(1);
                }
                assert(unit->frameNumber == (failure ? 2 : 1) && unit->frameType == FRAME_TYPE_IDR);
                assert(unit->fullLength == (legacy ? 4 : 2012));
                int offset = 0;
                for (PLENTRY entry = unit->bufferList; entry; entry = entry->next) {
                    for (int j = 0; j < entry->length; j++, offset++) {
                        int part = offset < 1000 ? 0 : offset < 2008 ? 1 : 2;
                        assert(entry->data[j] == 'A' + i + 2 * part);
                    }
                }
                assert(offset == unit->fullLength);
                if (deferred && i == 0) {
                    while (LiGetPendingVideoFrames() < 20) {
                        assert(PltGetMillis() < deadline);
                        PltSleepMs(1);
                    }
                    LiCompleteVideoFrame(handle, DR_OK);
                    for (int number = 2; number <= 21; number++) {
                        assert(LiPollNextVideoFrame(&handle, &unit));
                        assert(unit->frameNumber == number);
                        LiCompleteVideoFrame(handle, DR_OK);
                    }
                    continue;
                }
                LiCompleteVideoFrame(handle, DR_OK);
                RTP_VIDEO_STATS stats;
                LiGetRTPVideoStats(&stats);
                assert(stats.packetCountVideo == (failure ? 4 : legacy ? 1 : 3));
                assert(stats.packetCountFecRecovered == (recovery ? 1 : 0));
                assert(stats.packetCountFecFailed == (failure ? 2 : 0));
                assert(stats.byteCountReceived == (failure ? 2 : stats.packetCountVideo) * 1040);
            }
#endif
            stopVideoStream();
            assert(started == (videoStreamCount() == 1 ? 1 : 3) && stopped == started && cleaned == started);
        }
        destroyVideoStream();
        stopControlStream();
        PltInterruptThread(&serverThread);
        PltJoinThread(&serverThread);
        destroyControlStream();
    }
    destroyAudioStream();
    enet_host_destroy(server);
    cleanupPlatform();
    return 0;
}
