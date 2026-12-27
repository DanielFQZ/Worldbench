#pragma once
#include "TerrainVectors.h"
#include <QtZlib/zlib.h>

namespace wb::terrain {
namespace vector_blocks {
using vdm::Point;

// Intersect a triangle with one horizontal slab, then with one row of
// unit cubes. Each resulting polygon is convex, so its X projection
// covers a single interval. Vertical faces and reversed winding work too.
struct Polygon {
    std::array<Point,12> vertices;
    int count=0;
    template<bool vertical> static double axis(Point p) {return vertical?p.y:p.z;}
    template<bool vertical,bool lower> Polygon clip(double plane) const {
        Polygon out;
        if(!count)return out;
        auto inside=[&](Point p) {
            if constexpr(lower)return axis<vertical>(p)>=plane;
            return axis<vertical>(p)<plane;
        };
        Point a=vertices[count-1];
        for(int i=0;i<count;++i) {
            const Point b=vertices[i];
            if(inside(a)!=inside(b)) {
                const double t=(plane-axis<vertical>(a))/(axis<vertical>(b)-axis<vertical>(a));
                out.vertices[out.count++]=a+(b-a)*t;
            }
            if(inside(b))out.vertices[out.count++]=b;
            a=b;
        }
        return out;
    }
    template<bool vertical> Polygon slice(int i) const {
        return clip<vertical,true>(i-.5).template clip<vertical,false>(i+.5);
    }
    template<double Point::*axis> std::pair<int,int> extent(int limit) const {
        double lo=vertices[0].*axis,hi=lo;
        for(int i=1;i<count;++i) {
            lo=std::min(lo,vertices[i].*axis);
            hi=std::max(hi,vertices[i].*axis);
        }
        return {std::clamp(int(std::floor(lo+.5)),0,limit-1),std::clamp(int(std::floor(hi+.5)),0,limit-1)};
    }
};

inline QByteArray schematicHeader(int w,int h,int d) {
    QByteArray data;
    auto number=[&]<class T>(T v) {
        const auto big=qToBigEndian(v);
        data.append(reinterpret_cast<const char*>(&big),sizeof(big));
    };
    auto tag=[&](char kind,const char *name) {
        data+=kind;
        number(quint16(qstrlen(name)));
        data+=name;
    };
    tag(10,"Schematic");
    tag(3,"Version");number(qint32(2));
    tag(3,"DataVersion");number(qint32(3465));
    tag(2,"Width");number(qint16(w));
    tag(2,"Height");number(qint16(h));
    tag(2,"Length");number(qint16(d));
    tag(11,"Offset");number(qint32(3));
    for(int j=0;j<3;++j)number(qint32(0));
    tag(3,"PaletteMax");number(qint32(2));
    tag(10,"Palette");
    tag(3,"minecraft:air");number(qint32(0));
    tag(3,"minecraft:stone");number(qint32(1));
    data+='\0';
    tag(9,"BlockEntities");data+=char(10);number(qint32(0));
    tag(7,"BlockData");number(qint32(w*h*d));
    return data;
}

inline bool writeSchematic(const QString &path,const Op &o,int w,int h,int d,const QByteArray &voxels) {
    auto fail=[&](const QString &reason) {o.error=reason;return false;};
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if(!file.open(QIODevice::WriteOnly))return fail(file.errorString());
    z_stream stream{};
    if(deflateInit2(&stream,3,Z_DEFLATED,15+16,8,Z_DEFAULT_STRATEGY)!=Z_OK)
        return fail("无法初始化结构压缩");
    struct EndStream {
        z_stream *s;
        ~EndStream(){deflateEnd(s);}
    } end{&stream};
    auto push=[&](const char *bytes,int count,bool finish=false) {
        stream.next_in=reinterpret_cast<Bytef*>(const_cast<char*>(bytes));
        stream.avail_in=uInt(count);
        char buffer[32768];
        do {
            if(o.stop.load())return fail("已取消方块导出");
            stream.next_out=reinterpret_cast<Bytef*>(buffer);
            stream.avail_out=sizeof(buffer);
            const int status=deflate(&stream,finish?Z_FINISH:Z_NO_FLUSH);
            if(status!=Z_OK && status!=Z_STREAM_END)return fail("结构压缩失败");
            const int n=int(sizeof(buffer)-stream.avail_out);
            if(n && file.write(buffer,n)!=n)return fail(file.errorString());
            if(status==Z_STREAM_END)return true;
        } while(stream.avail_in || finish);
        return true;
    };
    const auto header=schematicHeader(w,h,d);
    if(!push(header.constData(),int(header.size())))return false;
    for(int i=0;i<voxels.size();i+=65536)
        if(!push(voxels.constData()+i,std::min(65536,int(voxels.size())-i)))return false;
    if(!push("\0",1,true))return false;
    if(o.stop.load())return fail("已取消方块导出");
    return file.commit() || fail(file.errorString());
}
} // namespace vector_blocks

// Positions match the OBJ triangle split. Voxel centres are integer
// coordinates, translated to a zero-based local bounding box on export.
inline bool exportVectorBlocks(const QString &path,const Op &o) {
    using namespace vector_blocks;
    const auto fail=[&](const QString &reason){o.error=reason;return false;};
    if(!path.endsWith(".schem",Qt::CaseInsensitive))return fail("方块结构请选择 .schem 文件");
    if(o.stop.load())return fail("已取消方块导出");
    const vdm::Surface s(o);
    if(!s.h || o.w<2 || o.h<2 || o.w>16384 || o.h>16384 || !(o.dx>0 && o.dz>0 && o.rise>0))
        return fail("方块导出需要有效的二维表面和正的世界尺度");
    for(auto input:{s.h,s.x,s.z})if(input && input->size()!=size_t(o.w)*o.h)
        return fail("矢量网格尺寸不一致");
    auto world=[&](int k){return s.position(k)+Point{0,double(o.low),0};};
    Point lo=world(0),hi=lo;
    for(int k=0;k<o.w*o.h;++k) {
        if(!(k&4095) && o.stop.load())return fail("已取消方块导出");
        const auto p=world(k);
        for(auto axis:{&Point::x,&Point::y,&Point::z}) {
            if(!std::isfinite(p.*axis) || std::abs(p.*axis)>1.e9)return fail("矢量表面坐标无效或超出范围");
            const double center=std::floor(p.*axis+.5);
            lo.*axis=std::min(std::floor(lo.*axis+.5),center);
            hi.*axis=std::max(std::floor(hi.*axis+.5),center);
        }
    }
    const double width=hi.x-lo.x+1,height=hi.y-lo.y+1,depth=hi.z-lo.z+1;
    if(width>512 || height>384 || depth>512 || width*height*depth>16000000)
        return fail("结构包围盒超过 512×384×512 或 1600 万格，请缩小地形或位移");
    const int w=int(width),h=int(height),d=int(depth);
    if(!o.room(size_t(w)*h*d+512*1024))return false;
    QByteArray voxels(w*h*d,'\0');
    int occupied=0;
    uint64_t visits=0;
    auto face=[&](Point a,Point b,Point c) {
        const Polygon triangle{{a,b,c},3};
        const auto [bottom,top]=triangle.extent<&Point::y>(h);
        for(int y=bottom;y<=top;++y) {
            if(o.stop.load(std::memory_order_relaxed))return fail("已取消方块导出");
            const auto slab=triangle.slice<true>(y);
            if(!slab.count)continue;
            const auto [front,back]=slab.extent<&Point::z>(d);
            for(int z=front;z<=back;++z) {
                const auto row=slab.slice<false>(z);
                if(!row.count)continue;
                const auto [left,right]=row.extent<&Point::x>(w);
                visits+=right-left+1;
                if(visits>128000000)return fail("三角形覆盖次数超过预算，请降低网格密度或位移");
                char *cells=voxels.data()+(y*d+z)*w;
                for(int x=left;x<=right;++x)if(!cells[x]) {
                    cells[x]=1;
                    if(++occupied>2000000)return fail("结构超过 200 万个非空气方块，请缩小地形或位移");
                }
            }
        }
        return true;
    };
    for(int z=0;z<o.h-1;++z)for(int x=0;x<o.w-1;++x) {
        const int k=z*o.w+x;
        const auto a=world(k)-lo,b=world(k+1)-lo,c=world(k+o.w)-lo,dCorner=world(k+o.w+1)-lo;
        if(!face(a,dCorner,b) || !face(a,c,dCorner))return false;
    }
    if(!occupied)return fail("表面未覆盖方块");
    if(o.stop.load())return fail("已取消方块导出");
    return writeSchematic(path,o,w,h,d,voxels);
}
} // namespace wb::terrain
