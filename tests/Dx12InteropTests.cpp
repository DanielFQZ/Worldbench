#include "Dx12Interop.h"
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QThread>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>
#include <stdexcept>
#include <wrl/client.h>

using namespace wb;

static void check(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}
static MeshPtr triangle(float center, float r, float g, float b, bool indexed, float z = 0.f) {
    auto mesh = std::make_shared<ChunkMesh>();
    for (const auto p : {QPointF(-.4, -.5), QPointF(0, .5), QPointF(.4, -.5)})
        mesh->opaque.push_back({center + float(p.x()), float(p.y()), z, -.45f, .85f, .3f, r, g, b, 1, 0, 0});
    if (indexed)
        mesh->opaqueIndices = {0, 1, 2};
    return mesh;
}
static QImage readback(QRhi *rhi, QRhiTexture *texture) {
    check(texture != nullptr, "missing consumer texture");
    QRhiCommandBuffer *cb = nullptr;
    QRhiReadbackResult result;
    check(rhi->beginOffscreenFrame(&cb) == QRhi::FrameOpSuccess, "begin QRhi readback");
    auto *updates = rhi->nextResourceUpdateBatch();
    updates->readBackTexture(QRhiReadbackDescription(texture), &result);
    cb->resourceUpdate(updates);
    check(rhi->endOffscreenFrame() == QRhi::FrameOpSuccess, "end QRhi readback");
    const auto size = texture->pixelSize();
    check(result.data.size() == size.width() * size.height() * 4, "wrong QRhi byte count");
    return QImage(reinterpret_cast<const uchar *>(result.data.constData()), size.width(), size.height(),
                  QImage::Format_RGBA8888)
        .copy();
}
static std::shared_ptr<ChunkMesh> face(float alpha, float z = 0) {
    auto mesh = std::make_shared<ChunkMesh>(*triangle(0, 1, 1, 1, true, z));
    mesh->center = QVector3D(0, 0, z);
    for (auto &v : mesh->opaque) {
        v.u = .5f + v.x * 1.2f;
        v.v = .5f - v.y * .95f;
        v.a = alpha;
    }
    return mesh;
}
static void expect(QColor pixel, int r, int g, int b, const char *message, int tolerance = 2) {
    if (std::abs(pixel.red() - r) > tolerance || std::abs(pixel.green() - g) > tolerance ||
        std::abs(pixel.blue() - b) > tolerance || pixel.alpha() != 255) {
        std::fprintf(stderr, "Expected RGB %d %d %d, got RGBA %d %d %d %d\n", r, g, b, pixel.red(),
                     pixel.green(), pixel.blue(), pixel.alpha());
        throw std::runtime_error(message);
    }
}
int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    try {
        const bool gpuValidation = app.arguments().contains("--gpu-validation") ||
                                   qEnvironmentVariableIntValue("WB_DX12_VALIDATION") == 2;
        if (gpuValidation || app.arguments().contains("--validation") ||
            qEnvironmentVariableIntValue("WB_DX12_VALIDATION")) {
            Microsoft::WRL::ComPtr<ID3D12Debug> debug;
            check(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))), "D3D12 debug layer unavailable");
            debug->EnableDebugLayer();
            if (gpuValidation) {
                Microsoft::WRL::ComPtr<ID3D12Debug1> validation;
                check(SUCCEEDED(debug.As(&validation)), "D3D12 GPU validation unavailable");
                validation->SetEnableGPUBasedValidation(TRUE);
            }
            qputenv("WB_DX12_VALIDATION", "1");
        }
        QRhiD3D11InitParams init;
        std::unique_ptr<QRhi> qt(QRhi::create(QRhi::D3D11, &init));
        check(qt != nullptr, "Qt D3D11 unavailable");
        std::vector<MeshPtr> visible{triangle(-.5, 1, 0, 0, false), triangle(.5, 0, 1, 0, true),
                                     triangle(.5, 1, 1, 0, false, .25f)};
        QMatrix4x4 view;
        qunsetenv("WB_DX12_INTEROP");
        Dx12Interop disabled;
        disabled.probe(qt.get(), visible, view);
        check(!disabled.available() && !disabled.output(), "disabled path created graphics resources");
        // Instrumenting a new PSO for GPU-based validation can itself take
        // several seconds on its very first submission. Keep the production
        // timeout independent and record any slow validation steps.
        const int timeout = gpuValidation ? 30000 : 5000;
        const bool wicked = app.arguments().contains("--wicked");
        qputenv("WB_DX12_INTEROP", wicked ? "2" : "1");
        if (app.arguments().contains("--dxr")) qputenv("WB_DX12_RAYTRACING", "1");
        Dx12Interop bridge;
        std::vector<double> cpu;
        std::vector<Dx12Interop::Draw> draws;
        QImage atlas, sky;
        std::array<float, SceneFloats> scene{};
        std::array<float, 24> post{};
        std::vector<Vertex> lines;
        std::shared_ptr<const SeaExclusion> sea;
        uint64_t token = 100;
        double firstProbeUs = 0;
        auto frame = [&] {
            QElapsedTimer timer;
            timer.start();
            const auto submitted = bridge.stats().frames;
            ++token;
            while (bridge.stats().frames == submitted && timer.elapsed() < timeout) {
                QElapsedTimer call;
                call.start();
                bridge.probe(qt.get(), visible, view, draws, &atlas, scene, sea, &sky, token, post, lines);
                const auto us = double(call.nsecsElapsed()) / 1000.;
                if (firstProbeUs == 0)
                    firstProbeUs = us;
                check(bridge.available(), "D3D12 bridge unavailable");
                if (bridge.stats().frames != submitted)
                    cpu.push_back(us);
                else
                    QThread::yieldCurrentThread();
            }
            while (bridge.stats().copies == submitted && timer.elapsed() < timeout) {
                bridge.poll();
                check(bridge.available(), "DX12 validation failed during copy");
                QThread::yieldCurrentThread();
            }
            if (timer.elapsed() >= 500)
                std::fprintf(stderr, "Submission %llu took %lld ms. frames %llu copies %llu\n", submitted + 1,
                             timer.elapsed(), bridge.stats().frames, bridge.stats().copies);
            check(bridge.stats().copies == submitted + 1, "shared fence timeout");
            check(bridge.outputToken() == token, "stale consumer token");
            check(bridge.stats().frameUploadBytes <= Dx12Interop::FrameBytes, "upload budget exceeded");
        };
        frame();
        check(bridge.stats().wicked == wicked, "wrong producer");
        std::fprintf(stderr, "Wicked device %d, DXR support %d, first probe %.2f ms\n", int(wicked),
                     int(bridge.stats().raytracing), firstProbeUs / 1000.);
        const auto first = readback(qt.get(), bridge.output());
        check(first.pixelColor(128, 144) == Qt::red && first.pixelColor(384, 144) == Qt::green,
              "incorrect geometry, color, or occlusion");
        const auto initial = bridge.stats().uploadBytes;
        check(ChunkMesh::shortIndices(65536) && !ChunkMesh::shortIndices(65537) &&
              visible[1]->gpuIndexBytes() == 6, "index width for small and large vertex ranges");
        frame();
        check(bridge.stats().uploadBytes == initial, "unchanged frame reuploaded geometry");
        visible[0] = triangle(-.5, 0, 0, 1, false);
        frame();
        const auto edit = readback(qt.get(), bridge.output());
        check(edit.pixelColor(128, 144) == Qt::blue && edit.pixelColor(384, 144) == Qt::green,
              "incremental upload missed an edit");
        check(bridge.stats().uploadBytes == initial + 3 * sizeof(Vertex), "unchanged neighbour reuploaded");
        visible[1].reset();
        frame();
        check(readback(qt.get(), bridge.output()).pixelColor(384, 144) == Qt::yellow,
              "removed mesh still occludes background");
        for (int i = 0; i < 180; ++i) {
            view.setToIdentity();
            view.translate(.001f * i, 0, 0);
            if (!(i % 10))
                visible[0] = triangle(-.5, 0, 0, 1, false);
            frame();
        }
        std::sort(cpu.begin(), cpu.end());
        const auto s = bridge.stats();
        check(s.uploads == 22 && s.frames == 184 && s.copies == 184, "unexpected transfer count");
        std::fprintf(stderr,
                     "D3D12-D3D11 QRhi shared texture passed, %llu frames, %llu uploads, %llu reused, "
                     "%llu bytes, CPU submission p50 %.2f us p95 %.2f us\n",
                     s.frames, s.uploads, s.reuses, s.uploadBytes, cpu[cpu.size() / 2],
                     cpu[cpu.size() * 95 / 100]);
        view.setToIdentity();
        visible = {triangle(0, 1, 1, 1, true), nullptr, nullptr};
        const std::array<std::array<float, 3>, 2> offsets{{{0, 0, 0}, {1, 0, 0}}};
        draws.resize(1);
        draws[0].transform.translate(-.5f, 0, 0);
        draws[0].offsets = offsets;
        atlas = QImage(32, 32, QImage::Format_RGBA8888);
        for (auto color : {Qt::cyan, Qt::magenta}) {
            atlas.fill(color);
            frame();
            const auto image = readback(qt.get(), bridge.output());
            check(image.pixelColor(128, 144) == color && image.pixelColor(384, 144) == color &&
                      image.pixelColor(256, 144) != color,
                  "bad transform, instance offsets or atlas replacement");
        }
        check(bridge.stats().instanceDraws == s.instanceDraws + 4, "instance count mismatch");
        check(bridge.stats().uploads == s.uploads + 1, "atlas change reuploaded geometry");
        check(bridge.outputComplete(), "small scene never completed");
        const auto beforeInstances = bridge.stats();
        draws[0].transform.setToIdentity();
        const std::array<std::array<float, 3>, 2> instanced{{{-.5f, 0, 0}, {.5f, 0, 0}}};
        draws[0].offsets = instanced;
        frame();
        const auto batch = readback(qt.get(), bridge.output());
        check(batch.pixelColor(128, 144) == Qt::magenta && batch.pixelColor(384, 144) == Qt::magenta &&
                  bridge.stats().drawCalls == beforeInstances.drawCalls + 1,
              "GPU instance batch");
        draws.clear();
        const auto twoTone = [](QImage &image, QColor left, QColor right) {
            image.fill(left);
            for (int i = 0; i < image.height(); ++i)
                for (int j = image.width() / 2; j < image.width(); ++j)
                    image.setPixelColor(j, i, right);
        };
        twoTone(atlas, Qt::red, Qt::green);
        visible = {face(1)};
        frame();
        const auto detail = readback(qt.get(), bridge.output());
        expect(detail.pixelColor(230, 144), 255, 0, 0, "atlas left texel");
        expect(detail.pixelColor(282, 144), 0, 255, 0, "atlas right texel");
        auto bg = face(1, .5f);
        for (auto &v : bg->opaque) {
            v.u = v.v = -1;
            v.r = v.g = 0;
        }
        twoTone(atlas, QColor(255, 0, 0, 80), Qt::green);
        visible = {face(-1), bg};
        frame();
        auto image = readback(qt.get(), bridge.output());
        expect(image.pixelColor(230, 144), 0, 0, 255, "discarded leaf wrote depth");
        expect(image.pixelColor(282, 144), 0, 255, 0, "covered leaf missed depth");
        auto page = face(Vertex::SurfacePage);
        page->surfaceGeometry = std::make_shared<const char>(0);
        page->surfaceColors = QImage(17, 7, QImage::Format_RGBA8888);
        twoTone(page->surfaceColors, QColor(255, 0, 0, 0), Qt::blue);
        visible = {page};
        frame();
        image = readback(qt.get(), bridge.output());
        expect(image.pixelColor(230, 144), 255, 0, 0, "open lava lost coverage");
        expect(image.pixelColor(282, 144), 0, 0, 255, "far surface UV");
        const auto beforePaint = bridge.stats();
        auto paint = std::make_shared<ChunkMesh>(*page);
        twoTone(paint->surfaceColors, Qt::cyan, Qt::green);
        visible = {paint};
        frame();
        image = readback(qt.get(), bridge.output());
        expect(image.pixelColor(230, 144), 0, 255, 255, "far paint replacement");
        check(bridge.stats().uploads == beforePaint.uploads &&
                  bridge.stats().textureUploads == beforePaint.textureUploads + 1 &&
                  bridge.stats().mipDispatches > beforePaint.mipDispatches,
              "color-only paint reuploaded topology");
        atlas = {};
        auto transparent = [](float z, QColor color) {
            auto mesh = face(.5f, z);
            mesh->transparent = std::move(mesh->opaque);
            mesh->opaqueIndices.clear();
            for (auto &v : mesh->transparent) {
                v.u = v.v = -1;
                v.r = color.redF();
                v.g = color.greenF();
                v.b = color.blueF();
            }
            return mesh;
        };
        scene[18] = -2;
        visible = {transparent(-.25f, Qt::red), transparent(.25f, Qt::green), bg,
                   transparent(.75f, Qt::white)};
        frame();
        expect(readback(qt.get(), bridge.output()).pixelColor(256, 144), 128, 64, 64,
               "back-to-front blending, occlusion or preserved window alpha");
        std::reverse(visible.begin(), visible.end());
        frame();
        expect(readback(qt.get(), bridge.output()).pixelColor(256, 144), 128, 64, 64,
               "translucency depends on insertion order");
        auto water = face(.4f, .02f);
        water->water = std::move(water->opaque);
        water->opaqueIndices.clear();
        for (auto &v : water->water) {
            v.nx = 0;
            v.ny = 1;
            v.nz = 0;
        }
        scene = {};
        scene[17] = 5;
        scene[152] = 1;
        visible = {water, bg};
        frame();
        expect(readback(qt.get(), bridge.output()).pixelColor(256, 144), 46, 0, 204, "water depth blending");
        auto line = [&](int y, float z) {
            for (float x : {-.6f, .6f})
                lines.push_back({x, 1.f - (float(y) + .5f) / 144.f, z, 0, 1, 0, 0, 1, 0, .5f, -1, -1});
        };
        line(142, .75f);  // Back edge, behind terrain.
        line(146, -.25f); // Front edge, before the translucent pass.
        const auto priorLines = bridge.stats();
        for (float gi : {0.f, 1.f}) {
            post[3] = gi;
            frame();
            image = readback(qt.get(), bridge.output());
            expect(image.pixelColor(256, 142), 46, 0, 204, "rear PCG line leaked through terrain");
            expect(image.pixelColor(256, 146), 46, 102, 102, "front PCG line or water compositing order");
            check(bridge.outputComplete(), "bounds incorrectly made a frame incomplete");
        }
        check(bridge.stats().lineDraws == priorLines.lineDraws + 2, "line submission missing");
        post = {};
        lines.pop_back();
        frame();
        check(!bridge.outputComplete() && bridge.stats().frameDropped == 1, "unpaired line endpoint");
        lines.clear();
        draws.resize(1);
        draws[0].water = false;
        frame();
        expect(readback(qt.get(), bridge.output()).pixelColor(256, 144), 0, 0, 255,
               "hidden water still visible");
        draws.clear();
        auto basin = std::make_shared<SeaExclusion>();
        basin->width = 2;
        basin->depth = 1;
        basin->originX = -1;
        basin->stride = 4;
        basin->bits = QByteArray(4, 0);
        basin->bits[0] = 1;
        scene[151] = -1;
        scene[163] = 1;
        sea = basin;
        frame();
        image = readback(qt.get(), bridge.output());
        expect(image.pixelColor(230, 144), 0, 0, 255, "excluded sea column");
        expect(image.pixelColor(282, 144), 46, 0, 204, "adjacent sea column");
        sea.reset();
        scene[163] = 0;
        scene[51] = scene[56] = scene[59] = scene[47] = 1;
        scene[40] = scene[41] = scene[42] = scene[43] = 1;
        scene[140] = 1;
        sky = QImage(16, 8, QImage::Format_RGBA32FPx4);
        sky.fill(Qt::magenta);
        QMatrix4x4 ray;
        ray.translate(0, 0, 1);
        std::memcpy(scene.data() + 60, ray.constData(), 64);
        QMatrix4x4 projected;
        projected.translate(.5f, .5f, .5f);
        projected.scale(.5f, -.5f, .5f);
        for (const int pos : {76, 92, 108})
            std::memcpy(scene.data() + pos, projected.constData(), 64);
        scene[126] = scene[128] = 1;
        scene[129] = scene[164] = 1.f / 256;
        scene[156] = scene[157] = scene[158] = 1;
        const auto beforeEffects = bridge.stats();
        frame();
        image = readback(qt.get(), bridge.output());
        expect(image.pixelColor(32, 32), 186, 0, 186, "sky sampling or tonemapping");
        check(bridge.stats().shadowDraws == beforeEffects.shadowDraws + 2 &&
                  bridge.stats().reflectionDraws == beforeEffects.reflectionDraws + 1 &&
                  bridge.stats().skyDraws == beforeEffects.skyDraws + 2 &&
                  bridge.stats().waterDraws == beforeEffects.waterDraws + 1,
              "missing sky, reflection or shadow pass");
        check(bridge.outputComplete(), "effects left an incomplete frame");
        // A caster inside the mathematical main frustum must still be invisible
        // if the host supplied it solely for reflection or shadow rendering.
        scene[51] = 0;
        scene[140] = 0;
        auto red = triangle(.6f, 1, 0, 0, false, -.2f);
        auto green = triangle(-.6f, 0, 1, 0, true, -.2f);
        visible = {water, bg, red, green, green};
        draws.resize(visible.size());
        draws[0].passes = draws[1].passes = Dx12Interop::MainPass;
        draws[2].passes = Dx12Interop::ReflectionPass;
        draws[3].passes = Dx12Interop::NearShadowPass;
        draws[4].passes = Dx12Interop::FarShadowPass;
        const auto beforeMasked = bridge.stats();
        frame();
        image = readback(qt.get(), bridge.output());
        expect(image.pixelColor(410, 144), 32, 44, 59, "reflection mesh leaked into main pass");
        expect(image.pixelColor(102, 144), 32, 44, 59, "shadow mesh leaked into main pass");
        check(bridge.stats().shadowDraws == beforeMasked.shadowDraws + 2 &&
                  bridge.stats().reflectionDraws == beforeMasked.reflectionDraws + 1 &&
                  bridge.stats().drawnMeshes == 2 && bridge.stats().drawnEffectMeshes == 3 &&
                  bridge.outputComplete(),
              "pass-specific submissions");
        // Move the same indexed terrain tile from shadow to reflection to the
        // main frustum. Neither the shadow nor its reflection consumes water.
        {
            auto tile = std::make_shared<ChunkMesh>(*bg);
            tile->water = water->water;
            tile->surfaceColors = QImage(17, 7, QImage::Format_RGBA8888);
            tile->surfaceColors.fill(Qt::blue);
            const auto solidBytes = tile->opaque.size() * sizeof(Vertex) + tile->gpuIndexBytes();
            const auto waterBytes = tile->water.size() * sizeof(Vertex);
            const auto before = bridge.stats();
            visible = {water, tile};
            draws.resize(2);
            draws[1].passes = Dx12Interop::FarShadowPass;
            frame();
            check(bridge.outputComplete() && bridge.stats().frameUploadBytes == solidBytes &&
                      bridge.stats().textureUploads == before.textureUploads &&
                      bridge.stats().shadowDraws == before.shadowDraws + 1,
                  "far caster uploaded its water or color page");
            draws[1].passes = Dx12Interop::ReflectionPass;
            frame();
            check(bridge.outputComplete() && bridge.stats().uploads == before.uploads + 1 &&
                      bridge.stats().textureUploads == before.textureUploads + 1 &&
                      bridge.stats().reflectionDraws == before.reflectionDraws + 1,
                  "reflection reuploaded terrain, loaded water or missed its color page");
            scene[126] = scene[128] = 0;
            visible = {tile};
            draws.resize(1);
            frame();
            check(bridge.outputComplete() && bridge.stats().frameUploadBytes == waterBytes,
                  "water should stream independently of cached indexed terrain");
            expect(readback(qt.get(), bridge.output()).pixelColor(256, 144), 46, 0, 204,
                   "incorrect water or compact terrain index offset");
            draws[0].water = false;
            frame();
            expect(readback(qt.get(), bridge.output()).pixelColor(256, 144), 0, 0, 255,
                   "cached water rendered while disabled");
            draws[0].water = true;
            frame();
            check(bridge.outputComplete() && !bridge.stats().frameUploadBytes,
                  "brief visibility change reuploaded terrain or water");
            const auto hotBytes = bridge.stats().residentBytes;
            scene[128] = 1;
            draws[0].passes = Dx12Interop::FarShadowPass;
            for (int i = 0; i < 17; ++i) frame();
            check(bridge.outputComplete() && bridge.stats().residentBytes < hotBytes,
                  "offscreen water retained indefinitely by far shadows");
        }
        draws.clear();
        scene = {};
        sky = {};
        // Directional blur must pick up only the projected neighbour along X.
        atlas = QImage(32, 32, QImage::Format_RGBA8888);
        twoTone(atlas, Qt::red, Qt::green);
        visible = {face(1)};
        frame();
        const auto sharp = readback(qt.get(), bridge.output());
        const auto beforePost = bridge.stats();
        post[0] = 1;
        post[1] = -1;
        post[2] = 16;
        post[3] = 1;
        QMatrix4x4 previous;
        previous.translate(.06f, 0.f, 0.f);
        std::memcpy(post.data() + 8, previous.constData(), 64);
        frame();
        const auto motion = readback(qt.get(), bridge.output());
        check(motion.pixelColor(253, 144).green() > sharp.pixelColor(253, 144).green() + 50 &&
                  motion.pixelColor(260, 144).red() < 3 &&
                  bridge.stats().postDraws == beforePost.postDraws + 1,
              "directional post effect missing or reversed");
        post[0] = 0;
        frame();
        expect(readback(qt.get(), bridge.output()).pixelColor(253, 144), 255, 0, 0,
               "blur survived zero shutter");
        atlas = {};
        // Build a dark receiver with two closer bright green strips. At the
        // tested point only the green channel should gain indirect light.
        auto plane = [](float left, float right, float depth, float red, float green, float blue) {
            auto mesh = std::make_shared<ChunkMesh>();
            for (auto p : {QPointF(left, -1), QPointF(left, 1), QPointF(right, 1), QPointF(right, -1)}) {
                const float unit = .57735027f * depth;
                mesh->opaque.push_back({float(p.x() / 256. - 1.) * unit * 512.f / 288.f, float(p.y()) * unit,
                                        -depth, -.45f, .85f, .3f, red, green, blue, 1, -1, -1});
            }
            mesh->opaqueIndices = {0, 1, 2, 0, 2, 3};
            return mesh;
        };
        view.perspective(60, 512.f / 288.f, .1f, 100.f);
        visible = {plane(0, 512, 4, .25f, .25f, .25f), plane(164, 199, 3, 0, 1, 0),
                   plane(313, 348, 3, 0, 1, 0)};
        post[3] = 0;
        frame();
        const auto unlit = readback(qt.get(), bridge.output()).pixelColor(256, 144);
        post[3] = 1;
        frame();
        const auto indirect = readback(qt.get(), bridge.output()).pixelColor(256, 144);
        std::fprintf(stderr, "GI receiver RGB %d,%d,%d -> %d,%d,%d\n", unlit.red(), unlit.green(),
                     unlit.blue(), indirect.red(), indirect.green(), indirect.blue());
        check(indirect.green() > unlit.green() + 1 && std::abs(indirect.red() - unlit.red()) <= 1 &&
                  std::abs(indirect.blue() - unlit.blue()) <= 1,
              "missing colored indirect illumination");
        view.setToIdentity();
        post = {};
        auto huge = face(1);
        huge->opaque.resize(Dx12Interop::FrameBytes / sizeof(Vertex) + 1024);
        visible = {huge};
        const auto startLarge = bridge.stats();
        frame();
        check(!bridge.outputComplete() && bridge.stats().pending && !bridge.stats().frameDropped &&
                  bridge.stats().drawnMeshes == 0,
              "partial mesh drawn or dropped");
        frame();
        check(bridge.outputComplete() && bridge.stats().uploads == startLarge.uploads + 1,
              "large mesh did not finish streaming");
        expect(readback(qt.get(), bridge.output()).pixelColor(256, 144), 255, 255, 255, "large indexed mesh");
        atlas = QImage(2048, 2048, QImage::Format_RGBA8888);
        atlas.fill(Qt::green);
        frame();
        check(!bridge.outputComplete() && bridge.stats().pending, "oversized atlas not streamed");
        atlas.fill(Qt::yellow);
        frame();
        check(!bridge.outputComplete() && bridge.stats().pending, "old partial atlas was reused");
        frame();
        check(bridge.outputComplete() && bridge.stats().uploads == startLarge.uploads + 1,
              "atlas replacement missed convergence");
        expect(readback(qt.get(), bridge.output()).pixelColor(256, 144), 255, 255, 0,
               "stale atlas after replacement");
        atlas = {};
        visible.assign(Dx12Interop::MaxMeshes + 1, nullptr);
        visible.back() = huge;
        frame();
        check(!bridge.outputComplete() && bridge.stats().frameDropped == 1, "mesh limit not reported");
        check(!bridge.stats().residentBytes, "evicted geometry stayed allocated");
        visible = {huge};
        frame();
        check(bridge.stats().pending, "missing in-flight geometry");
        visible = {triangle(0, 1, 0, 0, true)};
        frame();
        check(bridge.outputComplete(), "stale partial mesh blocked edit");
        expect(readback(qt.get(), bridge.output()).pixelColor(256, 144), 255, 0, 0,
               "canceled geometry reappeared");
        std::vector<std::array<float, 3>> excessive(Dx12Interop::MaxInstances + 1);
        draws.resize(1);
        draws[0].offsets = excessive;
        frame();
        check(!bridge.outputComplete() && bridge.stats().frameDropped == 1, "instance limit not reported");
        draws.clear();
        visible.clear();
        for (int i = 0; i < 600; ++i)
            visible.push_back(triangle(0, 0, 1, 0, false));
        const auto many = bridge.stats();
        for (int i = 0; i < 16; ++i) {
            frame();
            if (bridge.outputComplete())
                break;
        }
        const auto done = bridge.stats();
        check(bridge.outputComplete() && done.drawnMeshes == 600 && done.uploads == many.uploads + 600,
              "large scene failed to converge");
        expect(readback(qt.get(), bridge.output()).pixelColor(256, 144), 0, 255, 0, "large draw set");
        std::fprintf(
            stderr,
            "Per-pixel checks passed, %llu copied, %llu complete, %llu mip dispatches, "
            "%llu blended, %llu water, %llu shadows, %llu reflections, 600 meshes in %llu submissions\n",
            done.copies, done.completeCopies, done.mipDispatches, done.transparentDraws, done.waterDraws,
            done.shadowDraws, done.reflectionDraws, done.frames - many.frames);
        check(!bridge.setOutputSize({-1, 1024}) && !bridge.setOutputSize({4096, 4096}) &&
                  bridge.outputComplete(), "invalid resize disturbed valid frame");
        for (auto size : {QSize(811, 507), QSize(1920, 1080), QSize(512, 288)}) {
            check(bridge.setOutputSize(size) && !bridge.outputComplete() && !bridge.output(),
                  "old frame exposed while resizing");
            frame();
            const auto resized = readback(qt.get(), bridge.output());
            check(resized.size() == size && bridge.outputComplete() &&
                      bridge.stats().uploads == done.uploads, "resize evicted geometry");
            expect(resized.pixelColor(size.width()/2, size.height()/2), 0, 255, 0, "resize changed content");
        }
        visible.resize(1);
        {
            Dx12Interop second(QSize(641, 361));
            second.probe(qt.get(), visible, view, draws, &atlas);
            check(second.available() && second.stats().wicked == wicked, "second viewport failed");
            QElapsedTimer timer;
            timer.start();
            while (!second.output() && timer.elapsed() < timeout) {
                if (second.stats().frames)
                    second.poll();
                else
                    second.probe(qt.get(), visible, view, draws, &atlas);
                QThread::yieldCurrentThread();
            }
            auto resized = readback(qt.get(), second.output());
            check(resized.size() == QSize(641, 361), "wrong viewport size");
            expect(resized.pixelColor(320, 180), 0, 255, 0, "resized projection");
        }
        {
            Dx12Interop closing;
            closing.probe(qt.get(), visible, view);
            check(closing.available(), "device recreation failed");
            QElapsedTimer timer;
            timer.start();
            while (!closing.stats().frames && closing.available() && timer.elapsed() < timeout) {
                closing.probe(qt.get(), visible, view);
                QThread::yieldCurrentThread();
            }
            check(closing.stats().frames == 1 && !closing.output(), "missing in-flight producer");
            // Destroy before a consumer copy, while the producer may still be busy.
        }
        {
            Dx12Interop startup;
            startup.probe(qt.get(), visible, view);
            check(startup.available(), "early shutdown setup failed");
            // Destroy while the background pipeline creation may be running.
        }
        if (app.arguments().contains("--dxr")) {
            // The colored wall is only in the ray list. No screen-space or planar
            // reflection can reproduce its color, relocation or removal.
            auto quad = [](float x, float z, float width, float a, float r, float g, float b, bool glass) {
                auto m = std::make_shared<ChunkMesh>();
                const std::array<std::array<float,2>,4> uv{{{-1,-1},{1,-1},{1,1},{-1,1}}};
                auto point = [&](int i) {
                    return Vertex{x+width*uv[i][0], width*uv[i][1], z, 0,0,1, r,g,b,a, -1,-1};
                };
                m->center = {x,0,z};
                m->lower = {x-width,-width,z};
                m->upper = {x+width,width,z};
                if (glass) {
                    for (int i : {0,1,2,0,2,3}) m->transparent.push_back(point(i));
                } else {
                    for (int i=0;i<4;++i) m->opaque.push_back(point(i));
                    m->opaqueIndices = {0,1,2,0,2,3};
                }
                return m;
            };
            check(bridge.stats().dxrReady, "DXR pipeline unavailable");
            bridge.setAntialias(true);
            draws.resize(2);
            draws[0].passes = Dx12Interop::MainPass;
            draws[1].passes = Dx12Interop::RayPass;
            scene = {};
            post = {};
            atlas = sky = QImage();
            sea.reset();
            lines.clear();
            auto camera = [&](float x, float z) {
                scene[16] = x;
                scene[18] = z;
                view.setToIdentity();
                view.perspective(42, 512.f/288, .1f, 400);
                view.lookAt({x,0,z}, {0,0,0}, {0,1,0});
            };
            auto pixel = [&](const char *label) {
                frame();
                const auto stats = bridge.stats();
                check(bridge.outputComplete() && stats.dxrPresented && stats.rayInstances &&
                      stats.rayTriangles && stats.rayBytes, "missing traced output");
                auto result = readback(qt.get(),bridge.output());
                const auto center = result.pixelColor(256,144);
                std::fprintf(stderr,"DXR %s: %d %d %d, instances %llu, triangles %llu, builds %llu, reuses %llu\n",
                             label,center.red(),center.green(),center.blue(),stats.rayInstances,
                             stats.rayTriangles,stats.rayBuilt,stats.rayReused);
                const auto folder = qEnvironmentVariable("WB_DXR_EVIDENCE");
                if (!folder.isEmpty()) check(result.save(folder+"/"+label+".png"),"save DXR evidence");
                return center;
            };
            camera(4,1);
            for (float tag : {Vertex::GlassSurface,Vertex::IceSurface}) {
                bool ice = tag == Vertex::IceSurface;
                visible = {quad(0,0,5,tag,.24f,.35f,.45f,true),quad(-4,1,1.75f,1,1,0,0,false)};
                const auto red = pixel(ice ? "ice-red" : "glass-red");
                check(red.red()>red.blue(),"offscreen red wall not reflected");
                const auto builds = bridge.stats().rayBuilt;
                draws[1].transform.translate(0,5,0);
                const auto away = pixel(ice ? "ice-away" : "glass-away");
                check(away.green()>red.green()+12 && bridge.stats().rayBuilt==builds,
                      "stale pose or unnecessary geometry build");
                draws[1].transform.setToIdentity();
                visible[1] = quad(-4,1,1.75f,1,0,1,0,false);
                const auto green = pixel(ice ? "ice-green" : "glass-green");
                check(green.green()>red.green()+30 && green.red()+30<red.red() &&
                      std::abs(red.blue()-green.blue())<=2,"reflected color did not follow the offscreen wall");
            }
            // A lowered horizontal lava pool below a vertical dielectric
            // must remain bright after the near-normal Fresnel blend. A
            // dark, identical quad distinguishes emission from orange tint.
            for (float tag : {Vertex::GlassSurface,Vertex::IceSurface}) {
                const bool ice = tag==Vertex::IceSurface;
                camera(0,5);
                scene[17]=2.f;
                view.setToIdentity();
                view.perspective(42,512.f/288,.1f,400);
                view.lookAt({0,2,5},{0,0,0},{0,1,0});
                scene[51]=scene[47]=1;
                scene[43]=.02f;
                visible[0]=quad(0,0,5,tag,.24f,.35f,.45f,true);
                auto floor=[&](float material) {
                    auto m=quad(0,0,3,material,1,.34f,.04f,false);
                    for (auto &v:m->opaque) {
                        v.z=5+v.y; v.y=-2.125f;
                        v.ny=1; v.nz=0;
                    }
                    m->center={0,-2.125f,5};
                    m->lower={-3,-2.125f,2}; m->upper={3,-2.125f,8};
                    return m;
                };
                visible[1]=floor(1);
                auto dark=pixel(ice ? "ice-cold" : "glass-cold");
                // Only the reflected segment comes close to this red light.
                scene[58]=scene[200]=1;
                scene[205]=-1.65f; scene[206]=4.2f; scene[207]=127;
                scene[55]=1;
                scene[200]=0;
                const auto clear=pixel(ice ? "ice-clear" : "glass-clear");
                scene[200]=1;
                scene[55]=.5f;
                const auto mist=pixel(ice ? "ice-mist" : "glass-mist");
                scene[55]=1;
                const auto fog=pixel(ice ? "ice-fog" : "glass-fog");
                check(fog.red()>mist.red()+2 && mist.red()>clear.red()+1 &&
                      fog.green()<=clear.green()+2, "reflected haze must preserve lamp tint and density");
                scene[205]=-4.5f; scene[206]=11.f;
                const auto blocked=pixel(ice ? "ice-blocked" : "glass-blocked");
                check(std::abs(blocked.red()-clear.red())<=1,"haze behind an opaque reflection hit");
                scene[58]=scene[200]=scene[55]=scene[205]=scene[206]=scene[207]=0;
                visible[1]=floor(Vertex::ExposedLava);
                auto hot=pixel(ice ? "ice-lava" : "glass-lava");
                check(hot.red()>dark.red()+25 && hot.red()>hot.blue()+16,
                      "emissive lava lost in near-normal reflection");
                visible[1]=floor(2);
                auto placed=pixel(ice ? "ice-placed" : "glass-placed");
                check(std::abs(placed.red()-hot.red())<=2,"placed and exposed lava radiance differ");
            }
            scene={};
            camera(4,1);
            visible[0]=quad(0,0,5,Vertex::IceSurface,.24f,.35f,.45f,true);
            // Same allocation class, different vertices and bounds. A stale
            // acceleration structure would still intersect the old green wall.
            auto beforeRecycle = bridge.stats();
            visible[1] = quad(-4,6,1.75f,1,0,1,0,false);
            auto recycled = pixel("ice-recycled");
            check(recycled.red()>50 && bridge.stats().rayBuilt>beforeRecycle.rayBuilt &&
                  bridge.stats().recycled>beforeRecycle.recycled,"stale geometry after buffer recycling");
            auto leaf = quad(-4,1,1.75f,-1,1,1,1,false);
            for (auto &v : leaf->opaque) v.u=v.v=.5f;
            visible[1] = leaf;
            atlas = QImage(32,32,QImage::Format_RGBA8888);
            atlas.fill(Qt::transparent);
            auto hole = pixel("cutout");
            atlas.fill(Qt::red);
            check(pixel("solid-atlas").green()+10 < hole.green(),"ray cutout alpha not respected");
            // A pure blended mesh sits between the mirror and an indexed
            // blue backing. It is absent from every raster pass. Varying the
            // atlas tests both the color in the reflection and transmission.
            auto pane = [&](float tag) {
                auto m = quad(-4,1,1.75f,tag,1,1,1,true);
                for (auto &v : m->transparent) {
                    v.nz = -1;
                    v.u = v.v = .75f;
                }
                return m;
            };
            atlas = QImage(64,64,QImage::Format_RGBA8888);
            atlas.fill(Qt::red);
            draws.push_back(draws[1]);
            for (float tag : {Vertex::GlassSurface, Vertex::IceSurface}) {
                const bool ice = tag == Vertex::IceSurface;
                auto target = pane(ice ? Vertex::GlassSurface : Vertex::IceSurface);
                auto backing = quad(-8,2,3,1,0,0,1,false);
                visible = {quad(0,0,5,tag,.24f,.35f,.45f,true),target,backing};
                atlas.fill(Qt::red);
                const auto reflectedRed = pixel(ice ? "glass-in-ice" : "ice-in-glass");
                const auto built = bridge.stats().rayBuilt;
                atlas.fill(Qt::green);
                const auto reflectedGreen = pixel(ice ? "green-glass-in-ice" : "green-ice-in-glass");
                check(reflectedRed.red() > reflectedGreen.red()+6 &&
                      reflectedGreen.green() > reflectedRed.green()+6 &&
                      bridge.stats().rayBuilt == built, "opposed transparent reflection lost its atlas");
                visible[2] = quad(-8,2,3,1,0,0,0,false);
                const auto dark = pixel(ice ? "glass-backing" : "ice-backing");
                check(reflectedGreen.blue()>dark.blue()+4,"reflected pane blocked its backing");
                // Both streams in one BLAS. The transparent primitive offset
                // must bypass the opaque index buffer. Reversed faces must
                // not double the coverage of a closed glass or ice volume.
                auto mixed = quad(-8,2,3,1,0,0,1,false);
                mixed->transparent = target->transparent;
                // A raster-only water stream larger than a GPU allocation
                // page must not shift DXR's index offset or enter the BLAS.
                mixed->water.resize(2049, water->water.front());
                mixed->lower.setZ(1);
                mixed->upper.setX(-2);
                for (auto v : target->transparent) {
                    v.nz = 1;
                    v.z += .1f;
                    mixed->transparent.push_back(v);
                }
                visible = {visible[0],mixed};
                const auto both = pixel(ice ? "mixed-glass" : "mixed-ice");
                expect(both,reflectedGreen.red(),reflectedGreen.green(),reflectedGreen.blue(),
                       "mixed stream or exit face error");
            }
            // At 2:1 incidence the straight ray meets x=-4 at z=2.
            // An entering dielectric shifts it toward the normal by ~.43.
            camera(2,1);
            for (float tag : {Vertex::GlassSurface, Vertex::IceSurface}) {
                const bool ice = tag == Vertex::IceSurface;
                auto target = pane(tag);
                draws[1].transform.translate(2,0,0);
                visible = {quad(0,0,5,Vertex::GlassSurface,.24f,.35f,.45f,true),target,
                           quad(-3.57f,2,.16f,1,0,0,1,false)};
                const auto shifted = pixel(ice ? "refract-ice" : "refract-glass");
                visible[2] = quad(-3.57f,2,.16f,1,0,0,0,false);
                const auto black = pixel(ice ? "refract-ice-black" : "refract-glass-black");
                check(shifted.blue()>black.blue()+2,"refracted ray missed the offset backing");
                draws[1].transform.setToIdentity();
            }
            camera(4,1);
            // Rotate the mirror onto the horizontal XZ plane and keep the
            // target out of ReflectionPass. Only DXR can put its color here.
            draws.resize(2);
            auto pool = quad(0,0,5,1,1,1,1,true);
            pool->water.swap(pool->transparent);
            for (auto &v : pool->water) {
                v.z = -v.y;
                v.y = 0;
                v.ny = 1;
                v.nz = 0;
            }
            pool->lower = {-5,0,-5};
            pool->upper = {5,0,5};
            scene[17]=1;
            scene[18]=0;
            view.setToIdentity();
            view.perspective(42,512.f/288,.1f,400);
            view.lookAt({4,1,0},{0,0,0},{0,1,0});
            scene[108]=scene[113]=scene[118]=scene[123]=1;
            scene[126]=scene[156]=scene[157]=scene[158]=1;
            for (float tag : {Vertex::GlassSurface, Vertex::IceSurface}) {
                const bool ice = tag == Vertex::IceSurface;
                auto target = pane(tag);
                for (auto &v : target->transparent) {
                    v.z = -v.y;
                    v.y = 1;
                    v.ny = -1;
                    v.nz = 0;
                }
                target->lower = {-5.75f,1,-1.75f};
                target->upper = {-2.25f,1,1.75f};
                auto backing = quad(-8,2,3,1,0,0,1,false);
                for (auto &v : backing->opaque) {
                    v.z = -v.y;
                    v.y = 2;
                    v.ny = -1;
                    v.nz = 0;
                }
                backing->lower = {-11,2,-3};
                backing->upper = {-5,2,3};
                visible = {pool,target,backing};
                draws.resize(3);
                draws[2].passes = Dx12Interop::RayPass;
                atlas.fill(Qt::red);
                const auto reflectedRed = pixel(ice ? "ice-in-water" : "glass-in-water");
                atlas.fill(Qt::green);
                const auto reflectedGreen = pixel(ice ? "green-ice-in-water" : "green-glass-in-water");
                check(reflectedRed.red()>reflectedGreen.red()+4 && reflectedGreen.green()>reflectedRed.green()+4,
                      "water did not reflect the blended mesh");
                scene[47]=scene[51]=scene[55]=scene[58]=1;
                const auto clear=pixel(ice ? "water-ice-clear" : "water-glass-clear");
                scene[200]=1;
                scene[204]=-4; scene[205]=1; scene[207]=127;
                const auto fog=pixel(ice ? "water-ice-fog" : "water-glass-fog");
                check(fog.red()>clear.red()+8 && std::abs(fog.green()-clear.green())<=1,
                      "water missing local scattered light");
                scene[47]=scene[51]=scene[55]=scene[58]=scene[200]=scene[204]=scene[205]=scene[207]=0;
            }
            draws.resize(2);
            scene = {};
            atlas = {};
            camera(0,3);
            visible = {quad(0,0,2,1,.82f,.82f,.82f,false),quad(1,1,.6f,1,1,0,0,false)};
            scene[36]=scene[38]=.70710678f;
            scene[39]=scene[44+3]=scene[48]=scene[49]=scene[50]=scene[51]=scene[128]=1;
            scene[129]=scene[164]=1.f/64;
            scene[40]=scene[41]=scene[42]=scene[44]=scene[45]=scene[46]=.3f;
            scene[43]=.55f;
            QMatrix4x4 identity;
            std::copy_n(identity.constData(),16,scene.data()+76);
            std::copy_n(identity.constData(),16,scene.data()+92);
            auto shadow = pixel("shadow");
            visible.resize(1);
            auto light = pixel("sun");
            check(light.red()>shadow.red()+70 && bridge.stats().rayInstances==1,"shadow survives deletion");
            auto transmissive = quad(1,1,.6f,Vertex::GlassSurface,1,1,1,true);
            for (auto &v : transmissive->transparent) v.nz = -1;
            visible.push_back(transmissive);
            const auto transmitted = pixel("sun-through-glass");
            expect(transmitted,light.red(),light.green(),light.blue(),"glass casts a solid shadow");
            visible.resize(1);
            scene[128]=scene[39]=0;
            const auto rayCount=bridge.stats().rayFrames;
            frame();
            check(!bridge.stats().dxrPresented && rayCount==bridge.stats().rayFrames,
                  "lighting disabled but reported traced opaque draws");
            post[3]=1;
            auto neutral = pixel("bounce-neutral");
            visible.push_back(quad(0,1,4,2,1,0,0,false));
            auto indirect = pixel("bounce-emitter");
            check(indirect.red()>neutral.red()+20 && indirect.red()>indirect.green()+20,
                  "offscreen emission missing from indirect light");
            // A nearer dark surface occludes the emissive quad in every direction.
            visible.push_back(quad(0,.5f,5,1,0,0,0,false));
            draws.push_back(draws[1]);
            auto blocked = pixel("bounce-shielded");
            check(blocked.red()+30<indirect.red() && std::abs(blocked.red()-blocked.blue())<=3,
                  "secondary rays leaked through an opaque surface");
            check(bridge.stats().raySkipped==0 && !bridge.stats().rayPending, "unexpected trace fallback");
            std::fprintf(stderr, "DXR color, alpha, shadow, bounce, instancing and removal passed\n");
        }
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "FAIL %s\n", e.what());
        return 1;
    }
}
