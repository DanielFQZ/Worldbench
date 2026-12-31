#include "TerrainColor.h"
#include "TerrainFinishing.h"
#include "SurfaceColorOps.h"
#include <QFileInfo>
#include <QColor>
#include <QDateTime>
#include <QFile>
#include <QBuffer>
#include <QImageReader>
#include <QSettings>
#include <QUuid>
#include <algorithm>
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
        case 9:
            z=y==0?0:x/y;
            if(color && z>1)z=std::log(z);
            break;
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
namespace {
double gradeAt(const Op &o,int x,int z) {
    const int across=x>0 && x+1<o.w?2:1,along=z>0 && z+1<o.h?2:1;
    const double gx=(o.at(x+1,z)-o.at(x-1,z))/(across*o.dx);
    const double gz=(o.at(x,z+1)-o.at(x,z-1))/(along*o.dz);
    return std::hypot(gx,gz)*std::abs(o.rise);
}

// When no physical scale was supplied, preserve the pre-existing normalized
// vertical coordinate system with a mountain range spanning 3.3 km.
double metersPerBlock(const Op &o) {
    const double explicitScale=o.num("metersPerBlock");
    return explicitScale>0?explicitScale:3300./std::max(1.,std::abs(o.rise));
}
// Process water only when all descending inflows have arrived. Equal
// elevations do not exchange water, so no arbitrary ordering breaks ties.
bool soilWater(const Op &o,const Grid *rain,const Grid *water,bool embedded) {
    // Except for in-domain runoff, a dry apron lets flow leave and return
    // downhill. Only the original terrain receives rain. Keep the physical
    // sample pitch unchanged, including on non-square heightfields.
    const bool local=!embedded && o.num("wetModel")==2;
    const int margin=local?0:8;
    const int width=o.w+2*margin,height=o.h+2*margin;
    const size_t count=size_t(width)*height;
    if(!o.room(count*(sizeof(int)+sizeof(uint8_t)+sizeof(float))))return false;
    Grid runoff(count,0.f);
    auto index=[&](int x,int z){return (z+margin)*width+x+margin;};
    const double focus=embedded?0:unit(o.num("convergence"));
    const double moisture=unit(o.num("moisture",.22));
    const double diagonal=std::hypot(o.dx,o.dz);
    const double scale=metersPerBlock(o);
    const double contour=finish::samplePitch(o)*scale;
    // Convert the rainfall response of a normalized slider to a water
    // column per sample, then route this column in catchment space.
    const double rainRate=std::lerp(.001,16.,(std::exp2(8*moisture)-1)/255.);
    const double wetScale=std::exp(1.)*rainRate*contour/8000.;
    const bool fullSlope=embedded || local;
    const double dx=o.dx*(fullSlope && o.w>1?1.-1./o.w:1.);
    const double dz=o.dz*(fullSlope && o.h>1?1.-1./o.h:1.);
    std::vector<uint8_t> upstream(count);
    std::vector<int> queue;
    queue.reserve(count);
    auto neighbors=[&](int k,auto fn) {
        const int x=k%width-margin,z=k/width-margin;
        const double center=o.at(x,z);
        for(int j=-1;j<=1;++j)
            for(int i=-1;i<=1;++i) {
                if(!i && !j)continue;
                if(local && (x+i<0 || x+i>=width || z+j<0 || z+j>=height))continue;
                fn(k+j*width+i,center-o.at(x+i,z+j),!i?o.dz:!j?o.dx:diagonal);
            }
    };
    // The outer ring is an absorbing outlet. It cannot contribute inflow.
    const int inset=local?0:1-margin;
    for(int z=inset;z<o.h-inset;++z) {
        if(o.stop.load())return false;
        for(int x=inset;x<o.w-inset;++x) {
            const int k=index(x,z);
            neighbors(k,[&](int i,double drop,double) {
                if(drop<0 && (local || (i>=width && i<int(count)-width && i%width && i%width!=width-1)))++upstream[k];
            });
            if(!upstream[k])queue.push_back(k);
            if(x>=0 && z>=0 && x<o.w && z<o.h) {
                const double f=unit(readAt(rain,z*o.w+x,1.));
                runoff[k]=float(wbcolor::precipitation(embedded?std::lerp(.03,1.,f):f));
            }
        }
    }
    for(size_t next=0;next<queue.size();++next) {
        if(!(next%4096) && o.stop.load())return false;
        const int k=queue[next];
        int receivers[8],n=0;
        double shares[8],total=0;
        neighbors(k,[&](int i,double drop,double spacing) {
            if(drop<=0)return;
            const double d=drop*8000./(scale*spacing);
            receivers[n]=i;
            shares[n]=local?std::pow(d,1.2+focus):d*std::lerp(1.,sq(d),focus);
            total+=shares[n++];
        });
        if(n) {
            const double factor=runoff[k]/std::max(1.e-40,total);
            for(int j=0;j<n;++j) {
                const int i=receivers[j];
                if(!upstream[i])continue;
                runoff[i]+=float(factor*shares[j]);
                if(!--upstream[i])queue.push_back(i);
            }
        }
    }
    o.map([&](int k,int x,int z,double,double,double) {
        if(readAt(water,k)>0)return 1.;
        // Local and embedded gradients use full one-sided endpoint differences.
        // The original extended model retains its half gradient.
        const double spanX=fullSlope && (x==0 || x==o.w-1)?dx:2*dx;
        const double spanZ=fullSlope && (z==0 || z==o.h-1)?dz:2*dz;
        const double gx=(o.at(x+1,z)-o.at(x-1,z))/spanX;
        const double gz=(o.at(x,z+1)-o.at(x,z-1))/spanZ;
        const double grade=std::hypot(gx,gz)*std::abs(o.rise);
        return wbcolor::saturation(wetScale*runoff[index(x,z)],std::max(grade,.0000125));
    },false);
    return !o.stop.load();
}

bool processRank(const Op &o,Grid &ranks,int plane,double blend) {
    const auto *wear=o.get("wear"),*talus=o.get("talus");
    if(!o.mask&&!wear&&!talus)return true;
    const bool raw=plane==4;
    if(!raw && !o.room(257*sizeof(double)+sizeof(float)*o.out.size()))return false;
    if(!raw)ranks.resize(o.out.size());
    Grid &signal=raw?o.out:ranks;
    for(int k=0;k<int(signal.size());++k) {
        if(!(k%16384)&&o.stop.load())return false;
        const double loose=unit(readAt(talus,k)),cut=unit(readAt(wear,k));
        const double value=o.mask?unit((*o.mask)[k]):!wear?blend*loose:cut>0?std::pow(cut,1-blend*loose):0.;
        signal[k]=float(value);
    }
    return raw || finish::equalize(o,signal,1);
}

bool relief(const Op &o,Grid &bend,size_t occupied) {
    const size_t bytes=sizeof(float)*o.out.size();
    if(!o.room(occupied+2*bytes))return false;
    bend.resize(o.out.size());
    const double radius=o.num("detailRadius");
    const double footprint=radius>0?radius:85./metersPerBlock(o);
    const double fx=sq(6*footprint/o.dx),fz=sq(6*footprint/o.dz);
    bands(o.w,o.h,[&](int first,int last) {
        for(int z=first;z<last && !o.stop.load();++z)
            for(int x=0;x<o.w;++x) {
                const double m=o.at(x,z);
                const double ax=x>0 && x+1<o.w?2*m-o.at(x-1,z)-o.at(x+1,z):0;
                const double az=z>0 && z+1<o.h?2*m-o.at(x,z-1)-o.at(x,z+1):0;
                bend[z*o.w+x]=float(std::clamp(2*(fx*ax+fz*az),-1.,1.));
            }
    });
    if(o.stop.load())return false;
    const double width=footprint/finish::samplePitch(o);
    if(!finish::soften(o,bend,width/14,occupied+bytes))return false;
    Grid wide=bend;
    if(!finish::soften(o,wide,width,occupied+2*bytes))return false;
    for(size_t i=0;i<bend.size();++i) {
        if(!(i%16384)&&o.stop.load())return false;
        bend[i]=.5f*(bend[i]+wide[i]);
    }
    return true;
}

void surfaceTexture(const Op &o,int plane,bool embedded) {
    if(o.stop.load())return;
    if(!o.src) {o.error="地表材质分析需要连接高度";return;}
    if(!(o.dx>0 && o.dz>0)) {o.error="地表采样间距无效";return;}
    const auto *rain=o.get("rain"),*wet=o.get("wetness");
    const double influence=o.num("slopeInfluence",.38),detail=o.num("emphasis",.24)*o.num("reliefDetail",1.);
    const double stain=o.num("stainStrength",.68),variation=o.num("pigmentVariation",1.);
    if(plane!=4 && plane!=6 && plane!=8) {
        if(wet) {
            o.map([&](int k,int,int,double,double,double){return unit((*wet)[k]);},false);
        } else if(!soilWater(o,rain,o.get("water"),embedded))return;
        if(plane==5)return;
    }
    Grid ranks,bend;
    const auto *sharedRank=o.get("$rank"),*sharedRelief=o.get("$relief");
    if(!sharedRank && plane!=7 && plane!=8 && !processRank(o,ranks,plane,o.num("talusMix",.4)))return;
    if(plane==4 || plane==6) {
        if(!ranks.empty())o.out.swap(ranks);
        else if(!o.get("wear") && !o.get("talus") && !o.mask)std::fill(o.out.begin(),o.out.end(),0.f);
        return;
    }
    if(!sharedRelief && (plane==8 || (plane==0 && detail>0)) && !relief(o,bend,ranks.size()*sizeof(float)))return;
    const auto *grass=o.get("grassColor"),*scree=o.get("screeColor"),*rock=o.get("rockColor");
    const auto *gradient=o.get("gradientColor"),*erosion=o.get("erosionColor");
    const auto a=QRgb(o.num("colorA",0x626d43)),b=QRgb(o.num("colorB",0xc4ae6c)),c=QRgb(o.num("colorC",0xb3c0b8));
    o.map([&](int k,int x,int z,double,double,double) {
        if(plane==8)return .5+.5*bend[k];
        const double slope=std::atan(gradeAt(o,x,z))*4/turn;
        const double damp=o.out[k],rank=sharedRank?(*sharedRank)[k]:ranks.empty()?0:ranks[k];
        if(plane>0 && plane<4) {
            const auto w=wbcolor::weights(damp,slope,rank);
            return plane==1?w.grass:plane==2?w.scree:w.rock;
        }
        const double precipitation=.03+.97*unit(readAt(rain,k,1));
        if(plane==7)return unit(wbcolor::coordinate(damp,slope,influence,precipitation));
        const auto ramp=wbcolor::normalized(rgb(readAt(gradient,k)));
        const auto dye=wbcolor::normalized(rgb(readAt(erosion,k)));
        const double convex=sharedRelief?2*(*sharedRelief)[k]-1:bend.empty()?0:bend[k];
        auto color=wbcolor::shade(damp,slope,rank,convex,
            grass?rgb((*grass)[k]):a,scree?rgb((*scree)[k]):b,rock?rgb((*rock)[k]):c,
            influence,precipitation,stain,detail,variation,gradient?&ramp:nullptr,erosion?&dye:nullptr);
        if(!gradient && (!variation || wbcolor::pure(a,b,c)))
            return packed(qRound(255*color.r),qRound(255*color.g),qRound(255*color.b));
        return channel(wbcolor::encode(color),1);
    },false);
}
}

bool colorFields(const QString &type,const Op &o,uint64_t bitmapGeneration) {
    const int field=int(o.num("component",1));
    if(type=="blur" && o.num("blurMode")==3) {
        finish::blur(o);
        return true;
    }
    if(type=="equalize" && o.num("equalizationMode")>0) {
        if(o.src) {
            o.out=*o.src;
            finish::equalize(o,o.out,int(o.num("equalizationMode")),o.mask,unit(o.num("strength",1)));
        }
        return true;
    }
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
    if(type=="quick_texture" || (type=="moisture" && o.num("wetModel")>=1)) {
        surfaceTexture(o,type=="moisture"?5:int(o.num("field")),type=="quick_texture");
        return true;
    }
    if(type!="palette" && type!="select_color")return false;
    const QRgb start=rgb(o.num("colorA")/16777215.),end=rgb(o.num("colorB")/16777215.);
    std::vector<std::pair<double,QRgb>> ramp;
    for(const auto &point:o.params.value("stops").toArray()) {
        const auto pair=point.toArray();
        ramp.emplace_back(pair.at(0).toDouble(),QRgb(pair.at(1).toInt()));
    }
    const double tolerance=unit(o.num("tolerance")),soft=std::max(.0001,o.num("feather"));
    const bool select=type=="select_color";
    const int preset=int(o.num("colors"));
    const double contrast=std::clamp(o.num("contrast"),-1.,1.);
    const int space=int(o.num("space"));
    const bool linear=o.num("linearLight")!=0;
    const double alphaA=unit(o.num("alphaA",1)),alphaB=unit(o.num("alphaB",1));
    o.map([&](int,int,int,double,double,double v) {
        if(select) {
            QRgb color=rgb(v);
            const double dr=std::abs(qRed(color)-qRed(start))/255.;
            const double dg=std::abs(qGreen(color)-qGreen(start))/255.;
            const double db=std::abs(qBlue(color)-qBlue(start))/255.;
            double d=std::sqrt(sq(dr)+sq(dg)+sq(db));
            if(space) {
                const QColor x(color),y(start);
                if(space==1) {
                    const double delta=std::abs(std::max(0.f,x.hsvHueF())-std::max(0.f,y.hsvHueF()));
                    d=std::min(delta,1.-delta);
                } else if(space==2)d=std::abs(x.hsvSaturationF()-y.hsvSaturationF());
                else d=std::abs(x.valueF()-y.valueF());
            }
            return 1-unit((d-tolerance)/soft);
        }
        double f=unit(v);
        const double whole=f;
        double lower=0,upper=1;
        QRgb a=start,b=end;
        if(preset==1)f=0;
        else if(preset==4 && !ramp.empty()) {
            const auto next=std::upper_bound(ramp.begin(),ramp.end(),f,
                [](double t,const auto &stop){return t<stop.first;});
            if(next==ramp.begin() || next==ramp.end()) {
                a=b=(next==ramp.begin()?ramp.front():ramp.back()).second;
            } else {
                const auto prev=next-1;
                a=prev->second;b=next->second;
                lower=prev->first;
                upper=next->first;
                f=(f-lower)/(upper-lower);
            }
        } else if(preset==2||preset==3) {
            static constexpr QRgb stops[][4]={{0x103958,0x558955,0xbba975,0xffffff},
                {0x1a0f22,0x831b16,0xff7305,0xffedab}};
            const int i=std::min(2,int(f*3));
            a=stops[preset-2][i];b=stops[preset-2][i+1];f=f*3-i;
            lower=i/3.;upper=(i+1)/3.;
        }
        f=wbcolor::rampFraction(f,contrast);
        if(field==5)return std::lerp(alphaA,alphaB,contrast==0 && preset!=1?whole:std::lerp(lower,upper,f));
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
