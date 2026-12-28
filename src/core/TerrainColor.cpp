#include "TerrainColor.h"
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
namespace {
double gradeAt(const Op &o,int x,int z) {
    const int across=x>0 && x+1<o.w?2:1,along=z>0 && z+1<o.h?2:1;
    const double gx=(o.at(x+1,z)-o.at(x-1,z))/(across*o.dx);
    const double gz=(o.at(x,z+1)-o.at(x,z-1))/(along*o.dz);
    return std::hypot(gx,gz)*std::abs(o.rise);
}

// Count higher neighbours before routing water down every descending edge.
// A cell enters the queue exactly once, after receiving all its contributions.
// Flat cells retain local rainfall. No arbitrary ordering breaks ties.
bool soilWater(const Op &o,const Grid *rain,const Grid *water) {
    const size_t count=o.out.size();
    if(!o.room(count*(sizeof(int)+sizeof(uint8_t))))return false;
    const double focus=unit(o.num("convergence"));
    const double moisture=unit(o.num("moisture",.22));
    const double pitch=std::sqrt(o.dx*o.dz);
    const double diagonal=std::hypot(o.dx,o.dz);
    // Unitless rainfall per contour width. The area/width conversion uses
    // cell centres, while the terrain gradient spans the two world endpoints.
    const double width=pitch*std::sqrt((1.-1./std::max(2,o.w))*(1.-1./std::max(2,o.h)));
    const double rainRate=.001125+.071*std::expm1(moisture*8*std::log(2.));
    const double wetScale=rainRate*width/std::max(1.,std::abs(o.rise));
    const auto &heights=*o.src;
    std::vector<uint8_t> upstream(count);
    std::vector<int> queue;
    queue.reserve(count);
    auto neighbors=[&](int k,auto fn) {
        const int x=k%o.w,z=k/o.w;
        for(int j=std::max(0,z-1);j<=std::min(o.h-1,z+1);++j)
            for(int i=std::max(0,x-1);i<=std::min(o.w-1,x+1);++i)
                fn(j*o.w+i,i==x?o.dz:j==z?o.dx:diagonal);
    };
    for(int k=0;k<int(count);++k) {
        if(!(k%4096) && o.stop.load())return false;
        neighbors(k,[&](int i,double) {upstream[k]+=heights[i]>heights[k];});
        if(!upstream[k])queue.push_back(k);
        o.out[k]=float(wbcolor::precipitation(.03+.97*unit(readAt(rain,k,1.))));
    }
    for(size_t next=0;next<queue.size();++next) {
        if(!(next%4096) && o.stop.load())return false;
        const int k=queue[next];
        int receivers[8],n=0;
        double shares[8],total=0;
        neighbors(k,[&](int i,double spacing) {
            if(heights[i]>=heights[k])return;
            const double d=(double(heights[k])-heights[i])*pitch/spacing;
            receivers[n]=i;
            shares[n]=d*((1-focus)+focus*sq(d*o.rise/pitch));
            total+=shares[n++];
        });
        if(n) {
            const double factor=o.out[k]/std::max(1.e-40,total);
            for(int j=0;j<n;++j) {
                const int i=receivers[j];
                o.out[i]+=float(factor*shares[j]);
                if(!--upstream[i])queue.push_back(i);
            }
        }
    }
    o.map([&](int k,int x,int z,double,double,double) {
        if(readAt(water,k)>0)return 1.;
        return wbcolor::saturation(wetScale*o.out[k],gradeAt(o,x,z));
    },false);
    return !o.stop.load();
}

bool processRank(const Op &o,Grid &ranks,int plane,double blend) {
    const auto *wear=o.get("wear"),*talus=o.get("talus");
    if(!o.mask&&!wear&&!talus)return true;
    const bool raw=plane==4;
    constexpr int bins=65536;
    if(!raw && !o.room(bins*sizeof(unsigned)+sizeof(float)*o.out.size()))return false;
    if(!raw)ranks.resize(o.out.size());
    Grid &signal=raw?o.out:ranks;
    std::vector<unsigned> counts(raw?0:bins);
    const auto bin=[](double v){return int(std::sqrt(unit(v))*(bins-1)+.5);};
    for(int k=0;k<int(signal.size());++k) {
        if(!(k%16384)&&o.stop.load())return false;
        const double loose=unit(readAt(talus,k)),cut=unit(readAt(wear,k));
        const double value=o.mask?unit((*o.mask)[k]):!wear?blend*loose:cut>0?std::pow(cut,1-blend*loose):0.;
        signal[k]=float(value);
        if(!raw)++counts[bin(signal[k])];
    }
    if(raw)return true;
    // Anchor a non-uniform process at its lowest occupied level. Excluding
    // that entire tie keeps sparse backgrounds neutral at any coverage.
    const auto floorBin=std::find_if(counts.begin(),counts.end(),[](unsigned n){return n!=0;});
    if(floorBin==counts.end())return true;
    if(*floorBin<signal.size())*floorBin=0;
    for(int i=1;i<bins;++i)counts[i]+=counts[i-1];
    const double inv=1./counts.back();
    for(int k=0;k<int(signal.size());++k) {
        if(!(k%16384)&&o.stop.load())return false;
        signal[k]=float(counts[bin(signal[k])]*inv);
    }
    return true;
}

// Three separable sliding-box passes approximate a Gaussian at constant
// cost per sample, independent of the world radius. Fractional outer taps
// avoid sudden jumps when the preview resolution crosses a whole cell.
bool soften(const Op &o,Grid &values,Grid &scratch,double sigma) {
    auto sweep=[&](const Grid &src,Grid &dst,int n,int stride,int lines,int jump,double pitch) {
        if(o.stop.load())return;
        const double variance=sq(sigma/pitch)/3.;
        const int r=std::min(n-1,int(std::sqrt(.25+3*variance)-.5));
        const double edge=std::clamp((variance-r*(r+1.)/3.)*(2*r+1)/(2*std::max(1.e-9,sq(r+1.)-variance)),0.,1.);
        const double inv=1./(2*r+1+2*edge);
        bands(n,lines,[&](int first,int last) {
            for(int j=first;j<last && !o.stop.load();++j) {
                auto at=[&](int i){return src[j*jump+stride*std::clamp(i,0,n-1)];};
                double sum=0;
                for(int t=-r;t<=r;++t)sum+=at(t);
                for(int i=0;i<n;++i) {
                    dst[j*jump+stride*i]=float((sum+edge*(at(i-r-1)+at(i+r+1)))*inv);
                    sum+=double(at(i+r+1))-at(i-r);
                }
            }
        });
    };
    for(int i=0;i<3;++i) {
        sweep(values,scratch,o.w,1,o.h,o.w,o.dx);
        sweep(scratch,values,o.h,o.w,o.w,1,o.dz);
    }
    return !o.stop.load();
}

bool relief(const Op &o,Grid &bend,size_t occupied) {
    const size_t bytes=sizeof(float)*o.out.size();
    if(!o.room(occupied+3*bytes))return false;
    bend.resize(o.out.size());
    const double range=std::abs(o.rise);
    const double radius=o.num("detailRadius");
    const double footprint=radius>0?radius:std::max(.01,range/40.);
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
    Grid scratch(bend.size());
    if(!soften(o,bend,scratch,footprint*.1))return false;
    Grid wide=bend;
    if(!soften(o,wide,scratch,footprint*1.6))return false;
    for(size_t i=0;i<bend.size();++i) {
        if(!(i%16384)&&o.stop.load())return false;
        bend[i]=.5f*(bend[i]+wide[i]);
    }
    return true;
}

void surfaceTexture(const Op &o,int plane) {
    if(o.stop.load())return;
    if(!o.src) {o.error="地表材质分析需要连接高度";return;}
    if(!(o.dx>0 && o.dz>0)) {o.error="地表采样间距无效";return;}
    const auto *rain=o.get("rain"),*wet=o.get("wetness");
    const double influence=o.num("slopeInfluence",.38),detail=o.num("emphasis",.24)*o.num("reliefDetail",1.);
    const double stain=o.num("stainStrength",.68),variation=o.num("pigmentVariation",1.);
    if(plane!=4 && plane!=6 && plane!=8) {
        if(wet) {
            o.map([&](int k,int,int,double,double,double){return unit((*wet)[k]);},false);
        } else if(!soilWater(o,rain,o.get("water")))return;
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
    if(type=="quick_texture" || (type=="moisture" && o.num("wetModel")==1)) {
        surfaceTexture(o,type=="moisture"?5:int(o.num("field")));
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
        else if(preset==4 && !ramp.empty()) {
            const auto next=std::upper_bound(ramp.begin(),ramp.end(),f,
                [](double t,const auto &stop){return t<stop.first;});
            if(next==ramp.begin() || next==ramp.end()) {
                a=b=(next==ramp.begin()?ramp.front():ramp.back()).second;
            } else {
                const auto prev=next-1;
                a=prev->second;b=next->second;
                f=(f-prev->first)/(next->first-prev->first);
            }
        } else if(preset==2||preset==3) {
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
