#include "TerrainColor.h"
#include <QFileInfo>
#include <QColor>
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
bool composite(const QString &type,const Op &o) {
    if(type!="combine" && type!="mix" && type!="subtract" && type!="multiply")return false;
    const auto a=o.get("a"),b=o.get("b"),weights=o.get("t");
    const double av=o.num("a"),bv=o.num("b"),tv=o.num("t",.5);
    const bool color=o.num("rgb")!=0,invA=o.num("invertA")!=0,invB=o.num("invertB")!=0;
    const int mode=type=="mix"?7:type=="subtract"?(o.num("absolute")?10:3):
                   type=="multiply"?4:int(o.num("mode"));
    if(mode<0||mode>12){o.error="合成模式无效";return true;}
    const double soft=unit(o.num("softness")),strength=unit(o.num("strength",1));
    const double bias=std::clamp(o.num("bias",.5),.001,.999);
    const bool mix=type=="mix";
    const bool reverse=mix && o.num("reverse")!=0;
    const int method=mix?int(o.num("method")):0;
    double correction=0;
    if(method==1) {
        double sum=0,weight=0;
        for(int k=0;k<int(o.out.size());++k) {
            if(!(k%16384) && o.stop.load())return true;
            double t=unit(readAt(weights,k,tv));
            const double w=t*(1-t);
            sum+=w*(readAt(a,k,av)-readAt(b,k,bv));
            weight+=w;
        }
        if(weight>0)correction=sum/weight;
    }
    auto blend=[&](double x,double y,double t){
        if(invA)x=1-x;
        if(invB)y=1-y;
        double z=y;
        switch(mode) {
        case 0: case 1: {
            const double d=std::abs(x-y);
            const double rounding=soft>0 && d<soft ? sq(soft-d)/(4*soft) : 0.;
            z=mode==0?std::max(x,y)+rounding:std::min(x,y)-rounding;
            break;
        }
        case 2:z=x+y;break;
        case 3:z=x-y;break;
        case 4:z=x*y;break;
        case 5:z=x+y-x*y;break;
        case 6:z=x+y-.5;break;
        case 8:z=(x+y)*.5;break;
        case 9:z=y==0?0:x/y;break;
        case 10:z=std::abs(x-y);break;
        case 11:z=.5+.5*(x-y);break;
        case 12:z=x+2*(y-.5);break;
        }
        if(method==2)return (1-t)*x+z;
        return std::lerp(x,z,t)+(method==1 && !color?2*t*(1-t)*(1-2*t)*correction:0.);
    };
    o.map([&](int k,int,int,double,double,double){
        const double x=readAt(a,k,av),y=readAt(b,k,bv);
        double t=mix?unit(readAt(weights,k,tv)):strength*unit(readAt(o.mask,k,1));
        if(mix && bias!=.5)t=bias*t/((1-bias)*(1-t)+bias*t);
        if(reverse)t=1-t;
        if(!color)return blend(x,y,t);
        auto component=[&](int l,int r){return qRound(255*unit(blend(l/255.,r/255.,t)));};
        const QRgb l=rgb(x),r=rgb(y);
        return packed(component(qRed(l),qRed(r)),component(qGreen(l),qGreen(r)),component(qBlue(l),qBlue(r)));
    },false);
    return true;
}
bool colorFields(const QString &type,const Op &o,uint64_t bitmapGeneration) {
    const int field=int(o.num("component",1));
    if(type=="image_input") {
        auto token=o.params.value("bitmap").toString();
        if(token.isEmpty()){o.error="请为图像输入节点指定 PNG";return true;}
        const QImage image=bitmapCache().read(token,o.error,bitmapGeneration,&o.stop);
        if(image.isNull()||o.stop.load())return true;
        const bool discrete=o.num("nearest")!=0;
        o.map([&](int,int,int,double u,double v,double) {
            const double x=u*(image.width()-1),z=v*(image.height()-1);
            auto read=[&](int i,int j,int component){
                if(!component && image.format()==QImage::Format_Grayscale16)
                    return reinterpret_cast<const quint16*>(image.constScanLine(j))[i]/65535.;
                return channel(image.pixel(i,j),component);
            };
            if(discrete)return read(qRound(x),qRound(z),field);
            const int left=int(x),top=int(z),right=std::min(image.width()-1,left+1),bottom=std::min(image.height()-1,top+1);
            auto sample=[&](int c){
                auto row=[&](int j){return std::lerp(read(left,j,c),read(right,j,c),x-left);};
                return std::lerp(row(top),row(bottom),z-top);
            };
            if(field!=1)return sample(field);
            return packed(qRound(255*sample(2)),qRound(255*sample(3)),qRound(255*sample(4)));
        });
        return true;
    }
    if(type=="quick_texture") {
        if(!o.src) {o.error="快速地表材质需要连接高度";return true;}
        const auto *wear=o.get("wear"),*talus=o.get("talus");
        const int plane=int(o.num("field"));
        const auto grass=QRgb(o.num("colorA")),scree=QRgb(o.num("colorB")),rock=QRgb(o.num("colorC"));
        const double wet=o.num("moisture"),slope=o.num("slopeInfluence");
        const double root=o.num("talusMix"),contrast=o.num("emphasis");
        auto smooth=[](double x) {x=unit(x);return x*x*(3-2*x);};
        o.map([&](int k,int x,int z,double,double,double height) {
            const double loose=unit(readAt(talus,k)),cut=unit(readAt(wear,k));
            const double signal=wear?(cut>0?std::pow(cut,1-root*loose):0.):root*loose;
            if(plane==4)return signal;
            // One-sided differences at the perimeter keep a planar slope uniform.
            const double dx=(o.at(x+1,z)-o.at(x-1,z))/((x>0 && x+1<o.w?2:1)*o.dx);
            const double dz=(o.at(x,z+1)-o.at(x,z-1))/((z>0 && z+1<o.h?2:1)*o.dz);
            const double incline=std::atan(std::hypot(dx,dz)*std::abs(o.rise))*360/turn;
            const double altitude=smooth((height-.42)/.5);
            const double crag=smooth((slope*incline-7)/13);
            const double exposed=std::lerp(crag,1.,altitude*.1);
            // Soft saturation avoids a flat band of identical gravel on fans.
            const double intensity=signal*contrast*75;
            const double response=intensity*std::sqrt(intensity);
            const double rubble=(1-wet)*response/(1+response);
            const double stone=exposed*(1-.1*rubble);
            const double gravel=(1-stone)*rubble;
            const double turf=1-stone-gravel;
            if(plane==1)return turf;
            if(plane==2)return gravel;
            if(plane==3)return stone;
            // The same three normalized weights drive material rules and sRGB.
            auto mix=[&](int a,int b,int c) {
                return std::clamp(qRound(a*turf+b*gravel+c*stone),0,255);
            };
            return packed(mix(qRed(grass),qRed(scree),qRed(rock)),mix(qGreen(grass),qGreen(scree),qGreen(rock)),
                          mix(qBlue(grass),qBlue(scree),qBlue(rock)));
        },false);
        return true;
    }
    if(type!="palette" && type!="select_color")return false;
    const QRgb start=rgb(o.num("colorA")/16777215.),end=rgb(o.num("colorB")/16777215.);
    const double tolerance=unit(o.num("tolerance")),soft=std::max(.0001,o.num("feather"));
    const bool select=type=="select_color";
    const int preset=int(o.num("colors"));
    const double contrast=std::clamp(o.num("contrast"),-.99,.99);
    const int space=int(o.num("space"));
    const bool linear=o.num("linearLight")!=0;
    const double alphaA=unit(o.num("alphaA",1)),alphaB=unit(o.num("alphaB",1));
    o.map([&](int,int,int,double,double,double v) {
        if(select) {
            QRgb color=rgb(v);
            const double dr=std::abs(qRed(color)-qRed(start))/255.;
            const double dg=std::abs(qGreen(color)-qGreen(start))/255.;
            const double db=std::abs(qBlue(color)-qBlue(start))/255.;
            double d=std::sqrt((sq(dr)+sq(dg)+sq(db))/3.);
            if(space) {
                const QColor x(color),y(start);
                if(space==1) {
                    const double delta=std::abs(x.hsvHueF()-y.hsvHueF());
                    d=x.hsvHueF()<0||y.hsvHueF()<0?double(x.hsvHueF()!=y.hsvHueF()):2*std::min(delta,1.-delta);
                } else if(space==2)d=std::abs(x.hsvSaturationF()-y.hsvSaturationF());
                else d=std::abs(x.valueF()-y.valueF());
            }
            return 1-unit((d-tolerance)/soft);
        }
        double f=unit(v);
        if(contrast!=0) {
            const double edge=std::min(f,1-f);
            const double mapped=.5*std::pow(2*edge,(1+contrast)/(1-contrast));
            f=f<.5?mapped:1-mapped;
        }
        if(field==5)return std::lerp(alphaA,alphaB,preset==1?0.:f);
        QRgb a=start,b=end;
        if(preset==1)f=0;
        else if(preset==2||preset==3) {
            static constexpr QRgb stops[][4]={{0x103958,0x558955,0xbba975,0xffffff},
                {0x1a0f22,0x831b16,0xff7305,0xffedab}};
            const int i=std::min(2,int(f*3));
            a=stops[preset-2][i];b=stops[preset-2][i+1];f=f*3-i;
        }
        auto mix=[&](int l,int h){
            if(!linear)return qRound(std::lerp(double(l),double(h),f));
            auto decode=[](double c){c/=255;return c<=.04045?c/12.92:std::pow((c+.055)/1.055,2.4);};
            const double c=std::lerp(decode(l),decode(h),f);
            return qRound(255*(c<=.0031308?12.92*c:1.055*std::pow(c,1/2.4)-.055));
        };
        return channel(qRgb(mix(qRed(a),qRed(b)),mix(qGreen(a),qGreen(b)),mix(qBlue(a),qBlue(b))),field);
    });
    return true;
}
}
