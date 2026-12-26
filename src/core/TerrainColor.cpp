#include "TerrainColor.h"
#include <QFileInfo>
#include <QDateTime>
#include <QFile>
#include <QBuffer>
#include <QImageReader>
#include <QSettings>
#include <QUuid>
#include <mutex>

namespace wb::terrain {
namespace {
QString localPath(const QString &token) {
    return QSettings().value("TerrainBitmaps/"+token).toString();
}
QString fileStamp(const QString &path) {
    const QFileInfo file(path);
    if (path.isEmpty() || !file.isFile()) return {};
    return QString::number(file.size()) + '/' + QString::number(file.lastModified().toMSecsSinceEpoch()) +
           '/' + QString::number(file.metadataChangeTime().toMSecsSinceEpoch()) + '/' + path;
}
struct BitmapCache {
    QString key, revision;
    QImage image;
    std::mutex mutex, decoder;
    std::atomic_uint64_t generation = 0;
    QImage read(const QString &token,QString &error,uint64_t expectedGeneration,
                const std::atomic_bool *stop=nullptr) {
        const auto cancelled=[&] { return stop && stop->load(std::memory_order_relaxed); };
        if (cancelled()) return {};
        if(!validBitmap(token)){error="图像引用无效，请重新选择 PNG";return {};}
        // Serialize peak decoder memory, but never make cache clearance wait
        // for a slow file or PNG decompression. An in-flight reader keeps
        // its own image even if the scene releases the cached reference.
        std::lock_guard decodeLock(decoder);
        if (cancelled()) return {};
        const bool embedded=token.startsWith("png:");
        const QString path=embedded ? QString{} : localPath(token);
        const QString stamp=embedded ? QString{} : fileStamp(path);
        if (cancelled()) return {};
        if (!embedded && stamp.isEmpty()) {
            error="找不到节点的图像，请重新选择 PNG";return {};
        }
        {
            std::lock_guard lock(mutex);
            if(token==key && revision==stamp)return image;
        }
        QBuffer bytes;
        QImageReader reader;
        if(embedded) {
            auto raw=QByteArray::fromBase64(token.mid(4).toLatin1(),QByteArray::AbortOnBase64DecodingErrors);
            if(raw.isEmpty() || raw.size()>MaxEmbeddedPng) {error="嵌入的 PNG 无效";return {};}
            bytes.setData(raw);
            bytes.open(QIODevice::ReadOnly);
            reader.setDevice(&bytes);
        } else {
            reader.setFileName(path);
        }
        reader.setFormat("png");
        reader.setAutoDetectImageFormat(false);
        auto size=reader.size();
        if(!size.isValid()||size.isEmpty()||size.width()>8192||size.height()>8192||
           qint64(size.width())*size.height()>16777216) {
            error="图像须为有效 PNG，最多 1677 万像素，最长边 8192";return {};
        }
        if (cancelled()) return {};
        QImage decoded=reader.read();
        if (cancelled()) return {};
        if(decoded.isNull()||decoded.size()!=size) {
            error="PNG 解码失败，请检查文件";return {};
        }
        std::lock_guard lock(mutex);
        // A graph can be retired before it reaches this node or while
        // waiting for the decoder. Its result belongs only to that caller.
        if (generation.load(std::memory_order_relaxed)==expectedGeneration && !cancelled()) {
            key=token;
            revision=stamp;
            image=decoded;
        }
        return decoded;
    }
};
BitmapCache &bitmapCache() {static BitmapCache cache;return cache;}
}
QString bitmapRevision(const QString &token) {
    if (token.startsWith("png:") || !validBitmap(token)) return {};
    return fileStamp(localPath(token));
}
uint64_t bitmapCacheGeneration() {
    return bitmapCache().generation.load(std::memory_order_relaxed);
}
uint64_t bitmapCacheBytes() {
    auto &cache=bitmapCache();
    std::lock_guard lock(cache.mutex);
    return uint64_t(cache.image.sizeInBytes());
}
bool clearBitmapCache(bool wait) {
    auto &cache=bitmapCache();
    QImage released;
    std::unique_lock lock(cache.mutex,std::defer_lock);
    if (wait) lock.lock();
    else if (!lock.try_lock()) return false;
    cache.generation.fetch_add(1,std::memory_order_relaxed);
    cache.key.clear();
    cache.revision.clear();
    released.swap(cache.image);
    return true;
}
bool validBitmap(const QString &id) {
    if(id.startsWith("png:"))
        return id.startsWith("png:iVBORw0KGgo") && id.size()<=4+4*((MaxEmbeddedPng+2)/3) && id.size()%4==0;
    return id.size()==32 && std::all_of(id.begin(),id.end(),[](QChar c){
        return (c>='0'&&c<='9')||(c>='a'&&c<='f');
    });
}
QString bindBitmap(const QString &path,QString &error,bool embed) {
    if(embed) {
        QFile file(path);
        if(!file.open(QIODevice::ReadOnly)) {error=file.errorString();return {};}
        const auto raw=file.read(MaxEmbeddedPng+1);
        if(raw.size()>MaxEmbeddedPng) {error="嵌入的 PNG 不能超过 512 KiB，请改用本地引用";return {};}
        const auto token="png:"+QString::fromLatin1(raw.toBase64());
        if(bitmapCache().read(token,error,bitmapCacheGeneration()).isNull())return {};
        return token;
    }
    // By default store only a random identifier for a locally selected PNG.
    // An imported or shared graph cannot nominate an arbitrary path to open.
    auto token=QUuid::createUuid().toString(QUuid::Id128);
    QSettings settings;
    settings.setValue("TerrainBitmaps/"+token,path);
    if(bitmapCache().read(token,error,bitmapCacheGeneration()).isNull()) {
        settings.remove("TerrainBitmaps/"+token);
        return {};
    }
    return token;
}
bool colorFields(const QString &type,const Op &o,uint64_t bitmapGeneration) {
    const int field=int(o.num("component",1));
    if(type=="image_input") {
        auto token=o.params.value("bitmap").toString();
        if(token.isEmpty()){o.error="请为图像输入节点指定 PNG";return true;}
        const QImage image=bitmapCache().read(token,o.error,bitmapGeneration,&o.stop);
        if(image.isNull()||o.stop.load())return true;
        o.map([&](int,int,int,double u,double v,double) {
            const int x=qRound(u*(image.width()-1)),z=qRound(v*(image.height()-1));
            if(!field && image.format()==QImage::Format_Grayscale16)
                return reinterpret_cast<const quint16*>(image.constScanLine(z))[x]/65535.;
            return channel(image.pixel(x,z),field);
        });
        return true;
    }
    if(type!="palette" && type!="select_color")return false;
    const QRgb start=rgb(o.num("colorA")/16777215.),end=rgb(o.num("colorB")/16777215.);
    const double tolerance=unit(o.num("tolerance")),soft=std::max(.0001,o.num("feather"));
    const bool select=type=="select_color";
    const int preset=int(o.num("colors"));
    o.map([&](int,int,int,double,double,double v) {
        if(select) {
            QRgb color=rgb(v);
            double d=std::sqrt((sq(qRed(color)-qRed(start))+sq(qGreen(color)-qGreen(start))+
                              sq(qBlue(color)-qBlue(start)))/3.)/255;
            return 1-ease((d-tolerance)/soft);
        }
        double f=unit(v);
        QRgb a=start,b=end;
        if(preset==1)f=0;
        else if(preset==2||preset==3) {
            static constexpr QRgb stops[][4]={{0x103958,0x558955,0xbba975,0xffffff},
                {0x1a0f22,0x831b16,0xff7305,0xffedab}};
            const int i=std::min(2,int(f*3));
            a=stops[preset-2][i];b=stops[preset-2][i+1];f=f*3-i;
        }
        auto mix=[&](int l,int h){return qRound(std::lerp(double(l),double(h),f));};
        return channel(qRgb(mix(qRed(a),qRed(b)),mix(qGreen(a),qGreen(b)),mix(qBlue(a),qBlue(b))),field);
    });
    return true;
}
}
