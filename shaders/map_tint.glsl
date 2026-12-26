// Marker data is immutable while the camera moves. The two scanline tables
// contain a row directory and sorted (first x, flags) changes, not a height
// approximation. Only a visible surface can receive the editor overlay.
layout(binding=7) uniform sampler2D mapTint;

ivec3 tintBytes(int pos) {
    return ivec3(round(texelFetch(mapTint,ivec2(pos & 1023,pos >> 10),0).rgb*255.));
}
int tintIndex(int pos) {
    ivec3 b=tintBytes(pos);
    return b.x+(b.y<<8)+(b.z<<16);
}
int tintAt(ivec2 cell,int start,int strideZ) {
    if(strideZ==0) return 0;
    int row=start+cell.y/strideZ;
    int lo=start+tintIndex(row), hi=start+tintIndex(row+1);
    int flags=0;
    while(lo<hi) {
        int mid=(lo+hi)>>1;
        ivec3 entry=tintBytes(mid);
        if(entry.x+(entry.y<<8)<=cell.x) {
            flags=entry.z;
            lo=mid+1;
        } else hi=mid;
    }
    return flags;
}
vec3 applyTint(vec3 col,int flags,float amount) {
    if((flags&1)!=0) col=mix(col,vec3(134,200,250)/255.,amount);
    if((flags&2)!=0) col=mix(col,vec3(204,156,244)/255.,amount);
    if((flags&4)!=0) col=mix(col,vec3(135,216,151)/255.,amount);
    return col;
}
vec3 tintSurface(vec3 col) {
    // Brush and marker tools are mutually exclusive. Reflection passes
    // and normal painting never sample the editor's coverage data.
    vec2 p=worldPos.xz-u.brush.xy-faceNormal.xz*.01;
    if(any(lessThan(p,vec2(0))) || any(greaterThanEqual(p,u.brush.zw))) return col;
    ivec2 cell=ivec2(floor(p));
    col=applyTint(col,tintAt(cell,0,int(u.params.y)),.125);
    return applyTint(col,tintAt(cell,int(u.params.w),int(u.params.z)),.24);
}
