#include "SkyImage.h"
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QtZlib/zlib.h>
#define TINYEXR_USE_MINIZ 0
#define TINYEXR_USE_THREAD 0
#define TINYEXR_IMPLEMENTATION
#include "../third_party/tinyexr.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 16384
#include "../third_party/stb_image.h"
#include <cmath>
#include <cstdlib>
#include <memory>
namespace wb {
QImage loadSkyImage(const QString &path, QString &error) {
    error.clear();
    if (path.isEmpty())
        return {};
    QFile f(path);
    if (f.size() > 256 * 1024 * 1024 || !f.open(QIODevice::ReadOnly)) {
        error = "天空图不可读或超过256MiB";
        return {};
    }
    const auto bytes = f.readAll();
    const auto *data = reinterpret_cast<const unsigned char *>(bytes.constData());
    float *pixels = nullptr;
    int w = 0, h = 0, channels = 0;
    const bool exr = QFileInfo(path).suffix().compare("exr", Qt::CaseInsensitive) == 0;
    if (exr) {
        EXRVersion version;
        EXRHeader header;
        InitEXRHeader(&header);
        const char *msg = nullptr;
        if (ParseEXRVersionFromMemory(&version, data, bytes.size()) != 0 || version.multipart ||
            version.non_image || ParseEXRHeaderFromMemory(&header, &version, data, bytes.size(), &msg) != 0) {
            error = msg ? QString::fromUtf8(msg) : "不支持的EXR（需单部分RGB/RGBA，非Deep）";
            if (msg)
                FreeEXRErrorMessage(msg);
            FreeEXRHeader(&header);
            return {};
        }
        const qint64 width = qint64(header.data_window.max_x) - header.data_window.min_x + 1;
        const qint64 height = qint64(header.data_window.max_y) - header.data_window.min_y + 1;
        const int channelCount = header.num_channels;
        FreeEXRHeader(&header);
        if (width < 1 || height < 1 || width > 16384 || height > 8192 ||
            width * height > 32 * 1024 * 1024 || channelCount < 1 || channelCount > 64 ||
            width * height * channelCount > 128 * 1024 * 1024) {
            error = "天空图超出32M像素或512MiB解码通道预算";
            return {};
        }
        if (width != 2 * height) {
            error = "天空图需要2:1经纬度投影";
            return {};
        }
        w = int(width);
        h = int(height);
        if (LoadEXRFromMemory(&pixels, &w, &h, data, bytes.size(), &msg) != 0) {
            error = msg ? QString::fromUtf8(msg) : "EXR解码失败";
            if (msg)
                FreeEXRErrorMessage(msg);
            return {};
        }
    } else {
        if (stbi_info_from_memory(data, int(bytes.size()), &w, &h, &channels) && w > 0 && h > 0 &&
            qint64(w) * h <= 32 * 1024 * 1024) {
            if (w != 2 * qint64(h)) {
                error = "天空图需要2:1经纬度投影";
                return {};
            }
            pixels = stbi_loadf_from_memory(data, int(bytes.size()), &w, &h, &channels, 4);
        }
    }
    if (pixels) {
        // The decoders return tightly packed RGBA floats. Sanitize them in place
        // and hand ownership to QImage instead of allocating a second 512 MiB sky.
        const auto release = +[](void *p) { std::free(p); };
        std::unique_ptr<float, void (*)(void *)> buffer(pixels, release);
        if (w != 2 * qint64(h)) {
            error = "天空图需要2:1经纬度投影";
            return {};
        }
        for (qint64 i = 0; i < qint64(w) * h * 4; ++i)
            pixels[i] = i % 4 == 3 ? 1.f :
                (std::isfinite(pixels[i]) ? std::clamp(pixels[i], 0.f, 65504.f) : 0.f);
        QImage image(reinterpret_cast<uchar *>(pixels), w, h, QImage::Format_RGBA32FPx4, release, pixels);
        if (image.isNull()) {
            error = "内存不足，无法创建天空图";
            return {};
        }
        buffer.release(); // Last shared image releases the decoder allocation.
        return image;
    }
    QImageReader reader(path);
    const auto size = reader.size();
    if (!size.isValid() || qint64(size.width()) * size.height() > 32 * 1024 * 1024 ||
        size.width() != size.height() * 2) {
        error = "不支持的天空格式/尺寸；支持HDR、EXR、PNG、JPG、TGA、BMP";
        return {};
    }
    auto image = reader.read().convertToFormat(QImage::Format_RGBA32FPx4);
    if (image.isNull())
        error = reader.errorString();
    return image;
}
} // namespace wb
