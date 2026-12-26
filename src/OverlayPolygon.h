#pragma once
#include <QPointF>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace wb {
// Small, simple editor polygons. Keep source indices, so each caller can
// interpolate its own heights or colours. Never fall back to a fan outside
// a concave contour, even while the user is dragging it through itself.
inline std::vector<std::array<int,3>> triangulateOverlay(const std::vector<QPointF> &points) {
    std::vector<std::array<int,3>> result;
    if (points.size()<3 || points.size()>257) return result;
    std::vector<int> active;
    const auto turn=[&](int a,int b,int c) {
        const auto d=points[b]-points[a], e=points[c]-points[a];
        return d.x()*e.y()-d.y()*e.x();
    };
    for (int i=0; i<int(points.size()); ++i)
        if (active.empty() || points[active.back()]!=points[i]) active.push_back(i);
    if (active.size()>1 && points[active.front()]==points[active.back()]) active.pop_back();
    double area=0;
    for (size_t i=2;i<active.size();++i)
        area+=turn(active.front(),active[i-1],active[i]);
    if (std::abs(area)<1.e-9) return result;
    const int sign=area>0 ? 1 : -1;
    size_t cursor=0, failures=0;
    while (active.size()>=3) {
        const size_t n=active.size();
        if (failures>=n) return {};
        cursor%=n;
        const int a=active[(cursor+n-1)%n], b=active[cursor], c=active[(cursor+1)%n];
        const double corner=turn(a,b,c)*sign;
        if (corner>1.e-9) {
            bool blocked=false;
            for (const int p:active) {
                if (p==a || p==b || p==c) continue;
                if (turn(a,b,p)*sign>=-1.e-9 && turn(b,c,p)*sign>=-1.e-9 && turn(c,a,p)*sign>=-1.e-9) {
                    blocked=true;
                    break;
                }
            }
            if (!blocked) {
                result.push_back({a,b,c});
                active.erase(active.begin()+cursor);
                failures=0;
                continue;
            }
        } else if (corner>=-1.e-9 && QPointF::dotProduct(points[b]-points[a],points[b]-points[c])<=0) {
            active.erase(active.begin()+cursor);
            failures=0;
            continue;
        }
        ++cursor;
        ++failures;
    }
    return result;
}
} // namespace wb
