/* Host-only NativePBR 0.50 P2 regression. Includes the actual implementation
 * so inline policy and atomic reset are tested without reading game memory. */
#include "../src/DynamicProbe.cpp"
#include <cassert>
#include <thread>

namespace NativePbr
{
    // Settings stubs for linking unused render entrypoints in this host-only test.
    bool MaterialTraceEnabled() { return false; }
    bool DynamicProbeRequested() { return false; }
    unsigned ProbeTransitionMilliseconds() { return 0; }
    unsigned ProbeCaptureMilliseconds() { return 0; }
    bool ProbeReprojectionEnabled() { return false; }
    bool MaterialPreviewBypassed() { return false; }
}

int main()
{
    using namespace NativePbr;
    int state1 = 0, state2 = 0;
    const CameraPose initial{&state1, {1, 0, 0, 0, 1, 0, 0, 0, 1}, {0, 0, 0}};
    auto comparePose = initial;
    assert(!IsCameraCut({}, initial));
    assert(!IsCameraCut(initial, comparePose));
    comparePose.state = &state2;
    assert(IsCameraCut(initial, comparePose));
    assert(IsCameraCut(initial, {}));
    comparePose = initial;
    comparePose.position = {100, 10, 0};
    assert(!IsCameraCut(initial, comparePose));
    comparePose.position = {161, 0, 0};
    assert(IsCameraCut(initial, comparePose));
    comparePose = initial;
    const auto turn = [&](float degrees) {
        const float angle = degrees * 0.01745329252f;
        const float c = std::cos(angle), s = std::sin(angle);
        comparePose.basis = {c, -s, 0, s, c, 0, 0, 0, 1};
        return IsCameraCut(initial, comparePose);
    };
    assert(!turn(20.f));
    assert(!turn(90.f));
    assert(!turn(104.f));
    assert(turn(106.f));
    assert(turn(180.f));

    probe.previousCamera = initial;
    probe.comparedCameraThisFrame = true;
    probe.pending.nextMip = 3;
    probe.publishedScene.cell = &state1;
    probe.updated = 400;
    probe.firstPublication = 300;
    probe.nextUpdate = 500;
    probe.historyOrigin = {1, 2, 3};
    probe.previousCaptureTime = 399;
    probe.switchAmount = 0.5f;
    probe.published = 1;
    std::thread loader([] { RequestDynamicProbeHistoryReset(); RequestDynamicProbeHistoryReset(); });
    loader.join();
    assert(probe.pending.nextMip == 3 && probe.updated == 400);  // loader did not touch renderer
    ConsumeRequestedHistoryReset();
    assert(probe.historyEpoch == 2 && probe.pending.nextMip == 0 && probe.updated == 0);
    assert(!probe.publishedScene.cell && probe.firstPublication == 0 && probe.nextUpdate == 0);
    assert(probe.historyOrigin == Position{} && probe.previousCaptureTime == 0);
    assert(!probe.previousCamera.state && !probe.comparedCameraThisFrame);
    assert(probe.switchAmount == 0.5f && probe.published == 1);
    probe.updated = 1000;
    ConsumeRequestedHistoryReset();
    assert(probe.updated == 1000);  // no repeated clear without a new request
    std::puts("P2 camera cut and deferred load-history reset regression passed");
}
