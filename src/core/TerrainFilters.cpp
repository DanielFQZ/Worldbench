#include "TerrainOps.h"
#include "TerrainColor.h"
#include "Perlin.h"
#include <array>
#include <limits>
#include <numeric>

namespace wb::terrain {
namespace {
constexpr double radians=turn/360.;

double pitch(double spacing) {return std::max(1.e-8,std::abs(spacing));}
double length(int samples,double spacing) {return std::max(1,samples-1)*pitch(spacing);}
double masked(const Op &o,int i,double value) {
    return o.mask?std::lerp(readAt(o.src,i),value,unit((*o.mask)[i])):value;
}

// Units: 512-wide authoring canvas, world blocks or raster samples.
double radiusInSamples(double radius,int units,int size,double spacing) {
    if(size<2)return 0;
    const auto scale=units==0?(size-1)/512.:units==1?1./pitch(spacing):1.;
    return std::clamp(std::abs(radius)*scale,0.,double(size-1));
}

// An attenuated dilation is the upper envelope of translated profiles.
// Linear tents and Gaussians are log-concave, so the winning sample index
// cannot move backwards. Split at the winner instead of scanning an entire
// footprint per pixel. A line costs O(n log n) even for very broad ridges.
void weightedMorphPass(const Op &o,const Grid &from,Grid &to,int count,int stride,
                       int lines,int jump,double radius,bool gaussian,bool expand) {
    if(radius<=0 || count==1){to=from;return;}
    const double span=std::ceil(gaussian?4.*radius:radius);
    const int support=int(std::min(span,double(count-1)));
    std::vector<double> weight(support+1);
    for(int i=0;i<=support;++i)
        weight[i]=gaussian?std::exp(-.5*sq(i/radius)):1.-i/span;
    bands(count,lines,[&](int first,int last){
        std::vector<double> values(count);
        for(int line=first;line<last && !o.stop.load();++line) {
            const int base=line*jump;
            for(int i=0;i<count;++i) {
                const double value=from[base+i*stride];
                values[i]=expand?value:1.-value;
            }
            auto fill=[&](auto &self,int lo,int hi,int left,int right)->void {
                if(lo>hi)return;
                const int mid=(lo+hi)/2;
                const int begin=std::max(left,mid-support),end=std::min(right,mid+support);
                int best=begin;
                double peak=-std::numeric_limits<double>::infinity();
                for(int i=begin;i<=end;++i) {
                    // Signed overshoot must not grow towards zero just
                    // because its source is farther away.
                    const double v=values[i],score=v>0?v*weight[std::abs(i-mid)]:v;
                    if(score>peak){peak=score;best=i;}
                }
                to[base+mid*stride]=float(expand?peak:1.-peak);
                self(self,lo,mid-1,left,best);
                self(self,mid+1,hi,best,right);
            };
            fill(fill,0,count-1,0,count-1);
        }
    });
}

void morphology(const Op &o) {
    if(!o.src)return;
    const double amount=o.num("radius");
    const int operation=int(o.num("operation")),units=int(o.num("units"));
    const int kernel=int(o.num("morphKernel"));
    const bool weighted=kernel==1 || kernel==2;
    auto radius=[&](int size,double spacing) {
        if(size<2)return 0.;
        if(!weighted) {
            const double r=radiusInSamples(amount,units,size,spacing);
            return kernel==3?std::floor(r):std::round(r);
        }
        // Soft profiles use sample density over the physical span. For
        // linear profiles the radius is the zero, for Gaussians it is sigma.
        const double scale=units==0?size/512.:units==1?size/length(size,spacing):1.;
        return std::abs(amount)*scale;
    };
    const double rx=radius(o.w,o.dx),rz=radius(o.h,o.dz);
    if(!rx && !rz){o.out=*o.src;return;}
    const size_t scratch=weighted?11*sizeof(double):10*sizeof(int);
    if(!o.room(o.out.size()*sizeof(float)+size_t(std::max(o.w,o.h))*scratch))return;
    Grid temp(o.out.size());
    // Each sample enters and leaves the deque once, including at clipped borders.
    auto pass=[&](const Grid &from,Grid &to,int count,int stride,int lines,int jump,int radius,bool expand) {
        bands(count,lines,[&](int first,int last){
            std::vector<int> q(count);
            for(int line=first;line<last && !o.stop.load();++line) {
                const int base=line*jump;
                auto at=[&](int i) {return from[base+i*stride];};
                int head=0,tail=0,cursor=0;
                for(int i=0;i<count;++i) {
                    while(head<tail && q[head]<i-radius)++head;
                    while(cursor<count && cursor<=i+radius) {
                        while(head<tail && (expand?at(cursor)>=at(q[tail-1]):at(cursor)<=at(q[tail-1])))--tail;
                        q[tail++]=cursor++;
                    }
                    to[base+i*stride]=at(q[head]);
                }
            }
        });
    };
    auto sweep=[&](const Grid &source,bool expand) {
        if(weighted) {
            weightedMorphPass(o,source,temp,o.w,1,o.h,o.w,rx,kernel==2,expand);
            if(!o.stop.load())weightedMorphPass(o,temp,o.out,o.h,o.w,o.w,1,rz,kernel==2,expand);
        } else {
            pass(source,temp,o.w,1,o.h,o.w,int(rx),expand);
            if(!o.stop.load())pass(temp,o.out,o.h,o.w,o.w,1,int(rz),expand);
        }
    };
    sweep(*o.src,operation==0?amount>=0:operation==2);
    if(operation && !o.stop.load())sweep(o.out,operation==1);
    if(o.mask && !o.stop.load())
        o.map([&](int k,int,int,double,double,double){return o.out[k];});
}

void equalize(const Op &o) {
    if(!o.src)return;
    const auto &src=*o.src;
    const double strength=unit(o.num("strength",1));
    if(!strength){o.out=src;return;}
    // Use the full signed range of the input. Equal-height samples always
    // share a rank, even across disjoint masked regions.
    double lo=std::numeric_limits<double>::max(),hi=-lo;
    for(int k=0;k<int(src.size());++k) {
        if((k&16383)==0 && o.stop.load())return;
        if(readAt(o.mask,k,1)<=0)continue;
        const double value=src[k];
        lo=std::min(lo,value);
        hi=std::max(hi,value);
    }
    if(!(hi>lo)){o.out=src;return;}
    constexpr int bins=65536;
    if(!o.room(bins*sizeof(double)))return;
    std::vector<double> histogram(bins);
    auto bin=[&](double value){return int(unit((value-lo)/(hi-lo))*(bins-1)+.5);};
    for(int k=0;k<int(src.size());++k) {
        if((k&16383)==0 && o.stop.load())return;
        histogram[bin(src[k])]+=unit(readAt(o.mask,k,1));
    }
    double total=0;
    for(auto &entry:histogram) {
        double weight=entry;
        entry=total+.5*weight;
        total+=weight;
    }
    const double first=histogram.front(),span=histogram.back()-first;
    o.map([&](int,int,int,double,double,double v){
        return span>0?std::lerp(v,unit((histogram[bin(v)]-first)/span),strength):v;
    });
}

// Weighted harmonic tangents preserve monotonicity, including flat segments.
// Express each cubic in the Hermite basis to make exact knots unambiguous.
void remapPoints(const Op &o) {
    struct Knot {double x,y,slope;};
    std::vector<Knot> knots;
    for(const auto &entry:o.params.value("points").toArray()) {
        const auto point=entry.toArray();
        if(point.size()!=2 || (!knots.empty() && point.at(0).toDouble()<=knots.back().x)) {
            o.error="曲线控制点必须按横坐标递增";
            return;
        }
        knots.push_back({point.at(0).toDouble(),point.at(1).toDouble(),0});
    }
    if(knots.size()<2){o.error="曲线至少需要两个控制点";return;}
    auto gap=[&](size_t i){return knots[i+1].x-knots[i].x;};
    auto slope=[&](size_t i){return (knots[i+1].y-knots[i].y)/gap(i);};
    const bool cubic=o.num("interpolation")!=0;
    if(cubic) {
        knots.front().slope=slope(0);
        knots.back().slope=slope(knots.size()-2);
        for(size_t j=1;j+1<knots.size();++j) {
            const auto a=slope(j-1),b=slope(j);
            if(a*b<=0)continue;
            const auto w1=2*gap(j)+gap(j-1),w2=gap(j)+2*gap(j-1);
            knots[j].slope=(w1+w2)/(w1/a+w2/b);
        }
    }
    o.map([&](int,int,int,double,double,double value){
        if(value<=knots.front().x)return knots.front().y;
        if(value>=knots.back().x)return knots.back().y;
        const auto it=std::upper_bound(knots.begin(),knots.end(),value,[](double x,const Knot &p){return x<p.x;});
        const auto &b=*it,&a=*(it-1);
        const auto width=b.x-a.x,t=(value-a.x)/width;
        if(!cubic)return std::lerp(a.y,b.y,t);
        return std::lerp(a.y,b.y,ease(t))+width*t*(1-t)*((1-t)*a.slope-t*b.slope);
    });
}

struct Gradient {double x,z;};
Gradient gradient(const Op &o,int x,int z,int rx=1,int rz=1) {
    const int a=std::max(0,x-rx),b=std::min(o.w-1,x+rx),c=std::max(0,z-rz),d=std::min(o.h-1,z+rz);
    return {a<b?o.rise*(o.at(b,z)-o.at(a,z))/((b-a)*pitch(o.dx)):0.,
            c<d?o.rise*(o.at(x,d)-o.at(x,c))/((d-c)*pitch(o.dz)):0.};
}

// Sample a centered stencil at the nearest point with neighbors on both
// sides. For a one- or two-sample axis its second derivative is zero.
double curvature(const Op &o,int x,int z,int radiusX,int radiusZ,int field) {
    const int rx=std::min(radiusX,(o.w-1)/2),rz=std::min(radiusZ,(o.h-1)/2);
    x=std::clamp(x,rx,o.w-1-rx);
    z=std::clamp(z,rz,o.h-1-rz);
    const auto g=gradient(o,x,z,std::max(1,rx),std::max(1,rz));
    const double dx=pitch(o.dx)*rx,dz=pitch(o.dz)*rz,m=o.at(x,z);
    const double xx=rx?(o.at(x-rx,z)+o.at(x+rx,z)-2*m)*o.rise/sq(dx):0.;
    const double zz=rz?(o.at(x,z-rz)+o.at(x,z+rz)-2*m)*o.rise/sq(dz):0.;
    const double xz=rx&&rz?(o.at(x+rx,z+rz)-o.at(x-rx,z+rz)-o.at(x+rx,z-rz)+o.at(x-rx,z-rz))
                            *o.rise/(4*dx*dz):0.;
    const double gx2=sq(g.x),gz2=sq(g.z),s=gx2+gz2,q=1+s;
    if(field==3)return (xx*zz-xz*xz)/sq(q);
    const double div=std::sqrt(q);
    if(s>1.e-14) {
        if(field==1)return -(xx*gx2+2*xz*g.x*g.z+zz*gz2)/(s*q*div);
        if(field==2)return -(xx*gz2-2*xz*g.x*g.z+zz*gx2)/(s*div);
    }
    return -((1+gz2)*xx-2*g.x*g.z*xz+(1+gx2)*zz)/(2*q*div);
}

double roughness(const Op &o,int x,int z,int rx,int rz,bool normals) {
    const auto g=gradient(o,x,z,rx,rz);
    const double height=o.at(x,z),norm=std::sqrt(1+sq(g.x)+sq(g.z));
    double energy=0;
    int count=0;
    for(int i=-1;i<=1;++i)for(int j=-1;j<=1;++j) {
        const int a=x+i*rx,b=z+j*rz;
        if((!i&&!j)||a<0||b<0||a>=o.w||b>=o.h)continue;
        ++count;
        if(normals) {
            const auto neighbor=gradient(o,a,b);
            energy+=unit(1-(1+neighbor.x*g.x+neighbor.z*g.z)/(norm*std::sqrt(1+sq(neighbor.x)+sq(neighbor.z))));
        } else {
            const auto dx=(a-x)*o.dx,dz=(b-z)*o.dz;
            const auto delta=(o.at(a,b)-height)*o.rise-g.x*dx-g.z*dz;
            energy+=sq(delta/norm)/std::max(1.e-12,sq(dx)+sq(dz));
        }
    }
    return count?std::sqrt(energy/count):0.;
}

struct RaySample {int x,z;double invDistance;};
using Ray=std::vector<RaySample>;
void ambient(const Op &o,double radius,double strength) {
    const int n=std::clamp(int(o.num("directions",12)),4,32);
    std::vector<Ray> rays(n);
    const double start=std::min(pitch(o.dx),pitch(o.dz));
    for(int i=0;i<n;++i) {
        auto &ray=rays[i];
        const double theta=i*turn/n;
        for(double d=std::min(radius,start);d>0;d=std::min(radius,d*2)) {
            const auto a=d*std::cos(theta)/pitch(o.dx),b=d*std::sin(theta)/pitch(o.dz);
            if(std::abs(a)>=o.w || std::abs(b)>=o.h)break;
            const int x=int(std::round(a)),z=int(std::round(b));
            if((x||z) && (ray.empty() || ray.back().x!=x || ray.back().z!=z))
                ray.push_back({x,z,1/std::hypot(x*pitch(o.dx),z*pitch(o.dz))});
            if(d>=radius)break;
        }
    }
    o.map([&](int,int x,int z,double,double,double h) {
        double blocked=0;
        for(const auto &ray:rays) {
            double tangent=0;
            for(const auto &step:ray) {
                int a=x+step.x,b=z+step.z;
                if(a<0||b<0||a>=o.w||b>=o.h)break;
                tangent=std::max(tangent,(o.at(a,b)-h)*o.rise*step.invDistance);
            }
            blocked+=tangent/std::sqrt(1+sq(tangent));
        }
        return unit(1-strength*blocked/n);
    });
}

// For broad filters use three moving windows with matched variance. This
// keeps cost linear in area and uses only a scanline per worker.
void smoothAxis(const Op &o,Grid &data,bool horizontal,double radius,bool bilateral,double sigma) {
    const int count=horizontal?o.w:o.h,lines=horizontal?o.h:o.w;
    const int stride=horizontal?1:o.w,jump=horizontal?o.w:1;
    if(radius<=0 || count<2 || o.stop.load())return;
    const int support=std::max(1,int(std::ceil(radius)));
    const auto spatialSigma=std::max(.1,radius/2);
    const bool broad=support>28 && !bilateral;
    std::vector<double> kernel;
    const int increment=bilateral?std::max(1,(support+31)/32):1;
    if(radius<1.) {
        // For a sub-cell kernel, integrate the linear reconstruction rather
        // than sampling only the center of a narrow Gaussian.
        const double side=radius*.5/std::sqrt(turn);
        kernel={1.-2.*side,side};
    } else if(!broad) {
        for(int j=0;j<=support;j+=increment)kernel.push_back(std::exp(-.5*sq(j/spatialSigma)));
    }
    bands(count,lines,[&](int first,int last) {
        std::vector<float> row(count);
        std::vector<double> integral(broad?count+1:0);
        for(int line=first;line<last && !o.stop.load();++line) {
            int origin=line*jump;
            for(int i=0;i<count;++i)row[i]=data[origin+i*stride];
            if(broad) {
                const double boxWidth=std::sqrt(4*sq(spatialSigma)+1);
                const int r=int((boxWidth-1)/2);
                const int larger=int(std::round(3*(boxWidth-2*r-1)/2));
                for(int pass=0;pass<3;++pass) {
                    int d=r+(pass<larger);
                    for(int i=0;i<count;++i)integral[i+1]=integral[i]+row[i];
                    for(int i=0;i<count;++i) {
                        const int a=std::max(0,i-d),b=std::min(count,i+d+1);
                        row[i]=float((integral[b]-integral[a])/(b-a));
                    }
                }
                for(int i=0;i<count;++i)data[origin+i*stride]=row[i];
                continue;
            }
            for(int i=0;i<count;++i) {
                int k=origin+i*stride;
                double sum=row[i],total=1;
                for(int j=1;j<int(kernel.size());++j) {
                    const int offset=j*increment;
                    for(int t:{i-offset,i+offset}) {
                        if(t<0 || t>=count)continue;
                        double weight=kernel[j];
                        if(bilateral)weight*=std::exp(-.5*sq(((*o.src)[origin+t*stride]-(*o.src)[k])/sigma));
                        sum+=weight*row[t];
                        total+=weight;
                    }
                }
                data[k]=float(sum/total);
            }
        }
    });
}

void blur(const Op &o,double c,double s) {
    if(!o.src)return;
    const double amount=std::clamp(o.num("radius"),0.,4096.);
    const int units=int(o.num("units",1)),style=int(o.num("blurMode"));
    if(!amount){o.out=*o.src;return;}
    if(style==1) {
        const double dx=units==0?512./std::max(1,o.w-1):units==2?1:pitch(o.dx);
        const double dz=units==0?512./std::max(1,o.h-1):units==2?1:pitch(o.dz);
        const double span=std::hypot(c/dx,s/dz)*amount;
        const int taps=int(std::clamp(std::ceil(span),1.,64.));
        const double du=amount*c/length(o.w,dx)/taps,dv=amount*s/length(o.h,dz)/taps;
        std::vector<double> weights(taps+1);
        for(int j=0;j<=taps;++j)weights[j]=std::exp(-2*sq(double(j)/taps));
        Grid weighted;
        if(o.mask) {
            if(!o.room(o.out.size()*sizeof(float)))return;
            weighted.resize(o.out.size());
            for(int k=0;k<int(weighted.size());++k) {
                if((k&16383)==0 && o.stop.load())return;
                weighted[k]=float((*o.src)[k]*unit((*o.mask)[k]));
            }
        }
        o.map([&](int k,int,int,double u,double v,double value){
            if(o.mask && (*o.mask)[k]<=0)return value;
            double sum=0,total=0;
            for(int j=-taps;j<=taps;++j) {
                const double a=u+j*du,b=v+j*dv;
                if(a<0||b<0||a>1||b>1)continue;
                const auto weight=weights[std::abs(j)];
                if(!o.mask) {
                    sum+=weight*o.sample(o.src,a,b);
                    total+=weight;
                } else {
                    sum+=weight*o.sample(&weighted,a,b);
                    // Interpolate clamped mask values, just as for the numerator.
                    const auto x=a*(o.w-1),z=b*(o.h-1);
                    auto at=[&](int i,int j){return unit((*o.mask)[std::min(o.h-1,j)*o.w+std::min(o.w-1,i)]);};
                    auto row=[&](int r){return std::lerp(at(int(x),r),at(int(x)+1,r),x-int(x));};
                    total+=weight*std::lerp(row(int(z)),row(int(z)+1),z-int(z));
                }
            }
            return total>0?sum/total:value;
        });
        return;
    }
    const double rx=radiusInSamples(amount,units,o.w,o.dx),rz=radiusInSamples(amount,units,o.h,o.dz);
    const auto scratch=size_t(std::max(o.w,o.h)+1)*10*(sizeof(float)+sizeof(double));
    if(!o.room(scratch+(o.mask?o.out.size()*sizeof(float):0)))return;
    Grid weights(o.mask?o.out.size():0);
    if(o.mask) {
        for(int k=0;k<int(o.out.size());++k) {
            if((k&16383)==0 && o.stop.load())return;
            weights[k]=float(unit((*o.mask)[k]));
            o.out[k]=weights[k]*(*o.src)[k];
        }
    } else o.out=*o.src;
    const double sigma=std::max(.00001,o.num("range",.05));
    auto filter=[&](Grid &g) {
        smoothAxis(o,g,true,rx,style==2,sigma);
        smoothAxis(o,g,false,rz,style==2,sigma);
    };
    filter(o.out);
    if(o.mask && !o.stop.load()) {
        filter(weights);
        o.map([&](int k,int,int,double,double,double h) {
            return weights[k]>1.e-10?double(o.out[k]/weights[k]):h;
        });
    }
}

void warp(const Op &o,const QString &type,double c,double s) {
    const int mode=int(o.num("boundary"));
    const double lx=length(o.w,o.dx),lz=length(o.h,o.dz);
    if(type=="flip") {
        const int axis=int(o.num("axis"));
        o.map([&](int,int x,int z,double u,double v,double) {
            if(axis==2)return o.w==o.h?o.at(z,x):o.sample(o.src,v,u);
            return o.at(axis==0||axis==3?o.w-1-x:x,axis==1||axis==3?o.h-1-z:z);
        });
    } else if(type=="transform") {
        const double cx=o.num("centerX",.5),cz=o.num("centerZ",.5),tx=o.num("translateX"),tz=o.num("translateZ");
        const double zx=std::max(.001,o.num("zoomX",1)),zz=std::max(.001,o.num("zoomZ",1));
        o.map([&](int,int,int,double u,double v,double) {
            const double x=(u-cx-tx)*lx,z=(v-cz-tz)*lz;
            return o.sample(o.src,cx+(x*c+z*s)/(zx*lx),cz+(z*c-x*s)/(zz*lz),mode);
        });
    } else {
        const int style=int(o.num("vectorMode"));
        const auto gx=o.get("dx"),gz=o.get("dz"),angle=o.get("angle"),mag=o.get("amount"),guide=o.get("guide");
        const double distance=std::clamp(o.num("distance"),-4096.,4096.);
        const bool bipolar=o.num("bipolar",1)!=0;
        o.map([&](int k,int,int,double u,double v,double h) {
            if(distance==0||(o.mask&&(*o.mask)[k]<=0))return h;
            auto offset=[&](const Grid *g,double fallback) {
                if(!g)return fallback;
                const double value=unit((*g)[k]);
                return bipolar?value*2-1:value;
            };
            double x,z;
            if(style==2||gx||gz){x=offset(gx,0);z=offset(gz,0);}
            else {
                const double a=unit(readAt(angle,k))*turn;
                const double d=offset(mag?mag:guide,angle||style==1?1.:0.);
                const double ca=std::cos(a),sa=std::sin(a);
                x=d*(c*ca-s*sa);z=d*(s*ca+c*sa);
            }
            // Reverse sampling. Positive offsets move a feature to the left.
            return o.sample(o.src,u+x*distance/lx,v+z*distance/lz,mode);
        });
    }
}

void choose(const Op &o) {
    std::vector<const Grid*> candidates;
    for(auto k:{"a","b","c","d"})if(auto g=o.get(k))candidates.push_back(g);
    if(candidates.empty())return;
    const int count=int(candidates.size());
    const bool color=o.num("rgb")!=0,cycle=o.num("cycle")!=0;
    auto weight=o.get("t");
    const double selector=o.num("t",.5),fade=unit(o.num("feather"));
    o.map([&](int k,int,int,double,double,double) {
        const double t=readAt(weight,k,selector);
        const double q=(cycle?t-std::floor(t):unit(t))*count-.5;
        const int index=int(std::floor(q));
        auto at=[&](int i){return readAt(candidates[cycle?(i+count)%count:std::clamp(i,0,count-1)],k);};
        const double a=at(index),b=at(index+1);
        const double f=fade?ease((q-index-.5)/fade+.5):double(q-index>=.5);
        if(!color)return std::lerp(a,b,f);
        const auto ca=rgb(a),cb=rgb(b);
        auto blend=[&](int l,int r){return qRound(std::lerp(double(l),double(r),f));};
        return packed(blend(qRed(ca),qRed(cb)),blend(qGreen(ca),qGreen(cb)),blend(qBlue(ca),qBlue(cb)));
    });
}

void coast(const Op &o,double c,double s) {
    if(!o.src)return;
    const double extent=std::max(length(o.w,o.dx),length(o.h,o.dz));
    if(std::abs(o.rise)<1.e-9){o.out=*o.src;return;}
    const double sea=(o.sea+o.num("seaOffset")-o.low)/o.rise;
    const double width=std::max(0.,o.num("width",.09));
    const double shore=width*std::max(0.,o.num("landWidth",.09))/.09,beach=width*std::max(0.,o.num("beachWidth",.05))/.09;
    const double deposit=unit(o.num("depositRate")),strength=unit(o.num("strength"));
    const auto hard=o.get("hardness"),distance=o.get("distance");
    if(!strength || !width){o.out=*o.src;return;}
    Grid proximity;
    if(!distance) {
        // Only ocean connected to a boundary can create a beach. Flood first
        // so an inland lake at the same elevation cannot become a false coast.
        if(!o.room(o.out.size()*(sizeof(float)+sizeof(int))))return;
        proximity.resize(o.out.size(),std::numeric_limits<float>::infinity());
        std::vector<int> seaCells;
        seaCells.reserve(o.out.size());
        auto enqueue=[&](int k) {
            if(proximity[k]<0||(*o.src)[k]>sea)return;
            proximity[k]=-1;
            seaCells.push_back(k);
        };
        for(int x=0;x<o.w;++x){enqueue(x);enqueue((o.h-1)*o.w+x);}
        for(int z=0;z<o.h;++z){enqueue(z*o.w);enqueue((z+1)*o.w-1);}
        for(size_t i=0;i<seaCells.size();++i) {
            if((i&16383)==0 && o.stop.load())return;
            const int k=seaCells[i],x=k%o.w;
            if(x>0)enqueue(k-1);
            if(x<o.w-1)enqueue(k+1);
            if(k>=o.w)enqueue(k-o.w);
            if(k+o.w<int(o.out.size()))enqueue(k+o.w);
        }
        const double dx=pitch(o.dx)/extent,dz=pitch(o.dz)/extent,diagonal=std::hypot(dx,dz);
        for(size_t i=0;i<seaCells.size();++i) {
            if((i&16383)==0 && o.stop.load())return;
            const int k=seaCells[i],x=k%o.w;
            const double depth=sea-(*o.src)[k];
            auto mark=[&](int j,double step) {
                const double height=(*o.src)[j]-sea;
                if(height<=0)return;
                const double fraction=depth/(depth+height);
                const float shoreDistance=float(step*fraction);
                proximity[k]=proximity[k]<0?shoreDistance:std::min(proximity[k],shoreDistance);
                proximity[j]=std::min(proximity[j],float(step*(1.-fraction)));
            };
            if(x>0)mark(k-1,dx);
            if(x<o.w-1)mark(k+1,dx);
            if(k>=o.w)mark(k-o.w,dz);
            if(k+o.w<int(o.out.size()))mark(k+o.w,dz);
        }
        // Relax the physical distance to the subcell shoreline on each side.
        // Interior lakes have no seeds and stay unreachable.
        for(int step:{1,-1})for(int j=0;j<o.h;++j) {
            if(o.stop.load())return;
            const int z=step==1?j:o.h-1-j;
            for(int i=0;i<o.w;++i) {
                const int x=step==1?i:o.w-1-i,k=z*o.w+x;
                const bool land=(*o.src)[k]>sea;
                if(proximity[k]<0)proximity[k]=std::numeric_limits<float>::infinity();
                auto update=[&](int a,double d) {
                    if(((*o.src)[a]>sea)==land)proximity[k]=std::min(proximity[k],float(proximity[a]+d));
                };
                if(i)update(k-step,dx);
                if(j) {
                    const int up=k-step*o.w;
                    update(up,dz);
                    if(land && x)update(up-1,diagonal);
                    if(land && x<o.w-1)update(up+1,diagonal);
                }
            }
        }
    }
    o.map([&](int k,int x,int z,double,double,double h) {
        const double d=distance?std::abs(double((*distance)[k])):double(proximity[k]);
        const bool submerged=h<sea;
        const double radius=submerged?beach:shore;
        if(d>=radius || radius<=0)return h;
        const double f=strength*(1-unit(readAt(hard,k)))*(1-ease(d/radius));
        const auto grad=gradient(o,x,z);
        const double exposure=unit(.5-.5*(grad.x*c+grad.z*s)/std::sqrt(1+sq(grad.x)+sq(grad.z)));
        if(!submerged)return std::lerp(h,sea,f*exposure);
        const double neighborhood=.25*(o.at(x+1,z)+o.at(x-1,z)+o.at(x,z+1)+o.at(x,z-1));
        const double target=sea-d*extent/std::abs(o.rise);
        const double fill=std::max(0.,std::min({sea,neighborhood,target})-h);
        return h+deposit*f*fill;
    });
}

double softUnit(double x,double width) {
    const double r=std::clamp(width,0.,.5);
    if(!r)return unit(x);
    if(x<r)return sq(std::max(0.,x+r))/(4*r);
    if(x>1-r)return 1-sq(std::max(0.,1+r-x))/(4*r);
    return x;
}
double bias(double x,double amount) {
    if(amount==.5)return x;
    if(x<=0||x>=1)return x;
    return std::pow(x,-std::log2(std::clamp(amount,.0001,.9999)));
}
double gain(double x,double amount) {
    return x<.5?.5*bias(2*x,1-amount):1-.5*bias(2*(1-x),1-amount);
}

void selection(const Op &o,bool world,bool slope) {
    const double lo=o.num("min"),hi=o.num("max",1),width=std::max(0.,o.num("feather"));
    const bool relative=o.num("relative")!=0,linear=o.num("linear")!=0;
    const double shift=unit(o.num("fadeDirection",.5));
    const bool invert=o.num("invert")!=0,raw=o.num("rawGradient")!=0;
    const double amplitude=std::max(0.,o.num("amplitude",1));
    auto cutoff=[&](double distance) {
        if(!width)return double(distance>=0.);
        return linear?unit(distance/width):ease(distance/width+shift);
    };
    o.map([&](int,int x,int z,double,double,double h) {
        double value=world?o.low+h*o.rise-(relative?o.sea:0):h;
        if(slope) {
            const auto g=gradient(o,x,z);
            // Raw gradient probes use samples per span. The angle selector
            // retains the geometric incline measured between endpoints.
            const double gx=raw && o.w>1?g.x*o.w/(o.w-1):g.x;
            const double gz=raw && o.h>1?g.z*o.h/(o.h-1):g.z;
            const double steepness=std::hypot(gx,gz)*amplitude;
            if(raw)return steepness;
            value=std::atan(steepness)*4/turn;
        }
        const double low=!world&&!linear&&lo<=0?1.:cutoff(value-lo);
        const double high=!world&&!linear&&hi>=1?1.:cutoff(hi-value);
        const double mask=lo>hi?0.:low*high;
        return invert?1-mask:mask;
    });
}
} // namespace

bool filters(const QString &type,const Op &o) {
    if(type=="morph"){morphology(o);return true;}
    if(type=="equalize"){equalize(o);return true;}
    if(type=="point_curve"){remapPoints(o);return true;}
    if(type=="switch"){choose(o);return true;}
    if(type=="slope"||type=="altitude"||type=="worldheight") {
        selection(o,type=="worldheight",type=="slope");
        return true;
    }
    const double angle=o.num("direction")*radians,c=std::cos(angle),s=std::sin(angle);
    const double worldAngle=angle+o.yaw*radians,cw=std::cos(worldAngle),sw=std::sin(worldAngle);
    if(type=="transform"||type=="flip"||type=="displace") {warp(o,type,c,s);return true;}
    if(type=="blur"){blur(o,c,s);return true;}
    if(type=="coast"){coast(o,cw,sw);return true;}
    const double radius=std::clamp(o.num("radius",1),0.,4096.),strength=o.num("strength",1.);
    if(type=="occlusion"){ambient(o,radius,strength);return true;}
    const int field=int(o.num("field"));
    if(type=="aspect") {
        const double el=radians*o.num("elevation"),az=std::cos(el),up=std::sin(el);
        const double tolerance=std::clamp(o.num("tolerance"),0.,180.)*radians;
        const double width=unit(o.num("feather"))*tolerance;
        const double cy=std::cos(o.yaw*radians),sy=std::sin(o.yaw*radians);
        o.map([&](int,int x,int z,double,double,double) {
            const auto g=gradient(o,x,z);
            const double norm=std::hypot(g.x,g.z);
            if(norm<=1.e-9)return 0.;
            if(field==1)return 1.;
            if(field==2)return -(cy*g.x+sy*g.z)/norm;
            if(field==3)return (sy*g.x-cy*g.z)/norm;
            const double cosine=std::clamp((up-az*(cw*g.x+sw*g.z))/std::hypot(norm,1.),-1.,1.);
            const double delta=tolerance-std::acos(cosine);
            return width?ease(delta/width+.5):double(delta>=-1.e-8);
        });
        return true;
    }
    if(type=="curvature"||type=="roughness") {
        const int rx=std::max(1,int(std::round(radiusInSamples(radius,1,o.w,o.dx))));
        const int rz=std::max(1,int(std::round(radiusInSamples(radius,1,o.h,o.dz))));
        const bool convexity=type=="curvature";
        o.map([&](int,int x,int z,double,double,double) {
            if(convexity)return unit(.5+strength*curvature(o,x,z,rx,rz,field));
            double value=roughness(o,x,z,rx,rz,field==1);
            if(rx>1||rz>1)value=.5*(value+roughness(o,x,z,1,1,field==1));
            return unit(strength*value);
        });
        return true;
    }
    if(type=="levels"||type=="limit_height") {
        const bool levels=type=="levels",stretch=levels||o.num("stretch")!=0;
        const double lo=o.num(levels?"inMin":"min"),hi=o.num(levels?"inMax":"max",1);
        const double start=levels?lo:std::min(lo,hi),end=levels?hi:std::max(lo,hi);
        const double outMin=stretch?o.num("outMin"):start,outMax=stretch?o.num("outMax",1):end;
        const double mid=unit(o.num("midpoint",.5)),soft=unit(o.num("softClip"));
        const bool extend=levels&&o.num("extend")!=0;
        o.map([&](int,int,int,double,double,double h) {
            if(start==end)return stretch&&h>start?outMax:outMin;
            const double t=(h-start)/(end-start);
            const double q=extend?t:softUnit(t,soft);
            return std::lerp(outMin,outMax,bias(q,mid));
        });
        return true;
    }
    if(type=="curve"||type=="invert") {
        const double exponent=std::clamp(o.num("exponent",1),.01,100.);
        const double power=o.num("inverse")?1/exponent:exponent;
        const bool invert=type=="invert";
        o.map([&](int,int,int,double,double,double h){
            if(invert)return 1-h;
            return power==1?h:std::pow(unit(h),power);
        });
        return true;
    }
    if(type=="biasgain") {
        const bool reverse=o.num("order")!=0;
        const double b=o.num("bias",.5),g=o.num("gain",.5);
        const auto biasMap=o.get("bias"),gainMap=o.get("gain");
        o.map([&](int k,int,int,double,double,double h){
            const double p=readAt(biasMap,k,b),q=readAt(gainMap,k,g);
            return reverse?bias(gain(h,q),p):gain(bias(h,p),q);
        });
        return true;
    }
    const double lx=length(o.w,o.dx),lz=length(o.h,o.dz),extent=std::max(lx,lz);
    const auto seed=unsigned(int(o.num("seed")));
    if(type=="chance"||type=="addnoise") {
        const bool chance=type=="chance",positive=o.num("positive")!=0,white=o.num("noiseMode")!=0;
        const auto density=unit(o.num("density",1)),scale=std::clamp(o.num("scale",1),.125,4096.);
        const auto source=o.get("noise");
        o.map([&](int k,int x,int z,double u,double v,double h){
            const auto a=u*lx/scale,b=v*lz/scale;
            if(chance)return double(randomAt(int(std::floor(a)),int(std::floor(b)),seed)<density*unit(o.src?h:1.));
            const double value=source?readAt(source,k):white?randomAt(x,z,seed):perlin2D(a,b,seed);
            return h+(positive?std::abs(strength)*unit(value):strength*(2*value-1));
        });
        return true;
    }
    const double period=std::max(1.e-6,o.num("period",1));
    if(type=="ramp") {
        const double offset=o.num("offset"),skew=std::clamp(o.num("skew",.5),.0001,.9999);
        const bool repeat=o.num("repeat",1)!=0;
        const auto periods=o.get("period"),offsets=o.get("offset");
        o.map([&](int k,int,int,double,double,double h) {
            double t=(h-readAt(offsets,k,offset))/std::max(1.e-6,readAt(periods,k,period));
            t=repeat?t-std::floor(t):unit(t);
            return t<skew?t/skew:(1-t)/(1-skew);
        });
        return true;
    }
    const int layers=std::clamp(int(o.num("layers",1)),1,8);
    if(type=="strata") {
        const double tilt=o.num("tilt"),warp=o.num("warp");
        const auto guide=o.get("guide");
        o.map([&](int k,int,int,double u,double v,double h) {
            const double across=((u-.5)*lx*cw+(v-.5)*lz*sw)/extent;
            const double layer=(h+tilt*across+warp*(readAt(guide,k,.5)-.5))/period;
            double sum=0,weight=1,total=0,multiplier=1;
            for(int i=0;i<layers;++i) {
                const double wave=std::cos(turn*(multiplier*layer+.25*i));
                sum+=weight*wave;total+=weight;
                weight*=.5;multiplier*=2;
            }
            const double hard=ease(.5+.5*sum/total);
            return field?hard:h+strength*(hard-.5);
        });
        return true;
    }
    if(type=="terrace") {
        const auto density=o.get("density");
        const double step=o.num("stepHeight")>0?std::max(.0001,o.num("stepHeight")):1./std::clamp(o.num("steps",9),1.,256.);
        const double variation=unit(o.num("variation")),plateau=std::clamp(o.num("plateau"),-.49,.49);
        const double soft=unit(o.num("softness"));
        const double ratio=std::clamp(o.num("lacunarity",2),1.,4.);
        const bool ledge=o.num("profile")==1;
        // Bend the ramp inside each band. Neutral softness leaves every
        // height untouched. A wider plateau strengthens either orientation.
        const double bend=std::abs(1.-2.*soft)*std::exp2(2.*plateau);
        const double power=soft<=.5 ? 1.+bend : 1./(1.+bend);
        std::array<double,8> frequencies{1.};
        for(int i=1;i<layers;++i)frequencies[i]=frequencies[i-1]*ratio;
        // Anchor new ledges in the sampled world. One nominal vertical
        // interval sets the horizontal scale, independent of tile size.
        const double wavelength=ledge?std::max(1.,step*std::abs(o.rise)):extent*step;
        o.map([&](int k,int,int,double u,double v,double h) {
            double level=step/std::exp2(2*unit(readAt(density,k,.5)) - 1);
            const double px=u*lx+(ledge?o.sampleX:0.),pz=v*lz+(ledge?o.sampleZ:0.);
            const double disturbance=variation?(perlin2D(px/wavelength,pz/wavelength,seed)-.5)*variation:0;
            if(ledge) {
                // Compose fine relief into the coarse faces. Moving a band
                // boundary shifts its phase, never the elevation datum.
                if(power==1.)return h;
                for(int i=layers-1;i>=0;--i) {
                    const double width=level/frequencies[i];
                    const double band=h/width+disturbance;
                    const double fraction=band-std::floor(band);
                    h+=width*(std::pow(fraction,power)-fraction);
                }
                return h;
            }
            double value=0,weight=1,total=0;
            for(int i=0;i<layers;++i) {
                const double t=h/level+disturbance,base=std::floor(t);
                const double d=t-base-.5-plateau;
                const double ramp=soft?ease(d/soft+.5):double(d>=0.);
                value+=weight*level*(base+ramp);
                total+=weight;
                weight*=.5;level/=ratio;
            }
            return value/total;
        });
        return true;
    }
    return false;
}
} // namespace wb::terrain
