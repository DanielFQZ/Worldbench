layout(location=0) in vec3 worldPos;
layout(location=1) in vec3 faceNormal;
layout(location=2) in vec4 baseColor;
layout(location=5) in vec3 blockLight;
layout(location=3) in vec2 textureUV;
layout(location=4) flat in vec2 atlasTile;
layout(binding=1) uniform sampler2D atlas;
layout(location=0) out vec4 fragColor;
layout(std140,binding=0) uniform Scene {mat4 mvp;vec4 camera;vec4 brush;vec4 params;vec4 selection;vec4 flags;vec4 sunDirection;vec4 skyColor;vec4 groundColor;vec4 sunColor;vec4 horizonColor;vec4 envFlags;mat4 inverseView;mat4 shadowNearMatrix;mat4 shadowFarMatrix;mat4 reflectionMatrix;vec4 water;vec4 effects;vec4 shadowData;vec4 skyEffects;float skyTextureEnabled;float textureAnisotropy;float transparentWater;float navigationRays;vec4 waterFog;vec4 waterFogColor;vec4 waterTint;vec4 waterReflectionTint;vec4 waterFoamColor;vec4 renderData;mat4 model;mat4 brushInverse;vec4 lightCount;vec4 lamps[24];vec4 lightMasks[7];} u;
#include "haze.glsl"

layout(binding=2) uniform sampler2D shadowNear;
layout(binding=3) uniform sampler2D shadowFar;
layout(binding=6) uniform sampler2D drySea;
bool seaExcluded(vec2 xz) {
    if(u.camera.w<.5) return false;
    ivec2 column=ivec2(floor(xz-vec2(u.waterFogColor.w,u.waterTint.w)));
    ivec2 texel=ivec2(column.x>>3,column.y);
    if(any(lessThan(texel,ivec2(0))) || any(greaterThanEqual(texel,textureSize(drySea,0)))) return false;
    int bits=int(round(texelFetch(drySea,texel,0).r*255.0));
    return (bits & (1<<(column.x & 7)))!=0;
}
float pcf(sampler2D map, vec3 p, float bias, float texel) {
    // Compare the receiver plane at each sampled texel centre. A fixed depth
    // bias alone causes stripes on slopes when PCF taps cross different depths.
    vec3 dx=dFdx(p), dy=dFdy(p);
    float determinant=dx.x*dy.y-dx.y*dy.x;
    vec2 gradient=abs(determinant)>1e-12 ? vec2(dy.y*dx.z-dx.y*dy.z,dx.x*dy.z-dy.x*dx.z)/determinant : vec2(0);
    float sum=0.0;
    for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x){
        vec2 uv=(floor(p.xy/texel+vec2(x,y))+.5)*texel;
        float depth=p.z+clamp(dot(gradient,uv-p.xy),-.01,.01)-bias;
        sum+=depth<=texture(map,uv).r ? 1.0 : 0.0;
    }
    return sum/9.0;
}
float shadowVisibility(vec3 position, vec3 normal) {
    if(u.effects.x<.5)return 1.0;
    vec4 a=u.shadowNearMatrix*vec4(position,1), b=u.shadowFarMatrix*vec4(position,1);
    vec3 p=a.xyz/a.w, q=b.xyz/b.w;
    float slope=1.0+2.0*(1.0-max(0.0,dot(normalize(normal),u.sunDirection.xyz)));
    float farLight=1.0;
    if(all(greaterThan(q,vec3(0)))&&all(lessThan(q,vec3(1))))farLight=pcf(shadowFar,q,u.shadowData.y*slope,u.renderData.x);
    float margin=min(min(p.x,1.0-p.x),min(p.y,1.0-p.y));
    if(margin<=0.0||p.z<=0.0||p.z>=1.0)return farLight;
    float nearLight=pcf(shadowNear,p,u.shadowData.x*slope,u.effects.y);
    return mix(farLight,nearLight,smoothstep(.01,.08,margin));
}

// QRhi 6.8 has no anisotropy sampler setting. Integrate the pixel footprint
// along its major axis with at most 8 mip-filtered taps. Clamp each atlas tap
// to the current 32px tile, including the selected mip's texel border.
vec4 filteredTexture(){
    vec2 size=vec2(textureSize(atlas,0));
    vec2 dx=dFdx(textureUV)*size, dy=dFdy(textureUV)*size;
    float a=dx.x*dx.x+dy.x*dy.x, b=dx.x*dx.y+dy.x*dy.y;
    float c=dx.y*dx.y+dy.y*dy.y;
    float disc=sqrt(max(0.0,(a-c)*(a-c)+4.0*b*b));
    float major=sqrt(max(1e-8,.5*(a+c+disc)));
    float minor=sqrt(max(1.0,.5*(a+c-disc)));
    vec2 axis=abs(b)>1e-6?normalize(vec2(b,.5*(c-a+disc))):(a>=c?vec2(1,0):vec2(0,1));
    float limit=clamp(u.textureAnisotropy,1.0,8.0);
    minor=max(minor,major/limit);
    int taps=int(clamp(ceil(major/minor),1.0,8.0));
    // Repeated texels at grazing angles need a wider low-pass footprint.
    // Fade to the tile average when an entire tile fits in one pixel.
    float lod=log2(minor)+0.45*smoothstep(1.0,3.0,major);
    bool blockAtlas=abs(baseColor.a-3.0)>.5 && all(equal(size,vec2(u.renderData.z)));
    if(blockAtlas)lod=min(lod,5.0);
    vec2 tile=atlasTile;
    float border=.5*exp2(ceil(lod));
    vec4 result=vec4(0);
    if(atlasTile.x<0.0)return vec4(1);
    for(int i=0;i<taps;++i){
        vec2 uv=textureUV+axis*((float(i)+.5)/float(taps)-.5)*major/size;
        if(blockAtlas)uv=clamp(uv,(tile+border)/size,(tile+32.0-border)/size);
        result+=textureLod(atlas,uv,lod);
    }
    result/=float(taps);
    if(blockAtlas && size.x>=32.0 && major>12.0){
        vec4 average=texelFetch(atlas,ivec2(tile/32.0),5);
        result=mix(result,average,smoothstep(12.0,32.0,major));
    }
    if(blockAtlas && major<1.0){
        vec4 pixel=texelFetch(atlas,ivec2(clamp(textureUV*size,tile,tile+31.0)),0);
        result=mix(pixel,result,smoothstep(.5,1.0,major));
    }
    return result;
}
#ifdef WB_DXR
// The Windows shader bake replaces these typed hooks with inline DXR queries.
float wbSun(vec3 p, vec3 n, float raster) { return raster; }
vec4 wbReflect(vec3 p, vec3 n, vec3 ray, vec3 sky) { return vec4(sky,0.); }
vec3 wbBounce(vec3 p, vec3 n, vec3 ambient, vec2 pixel) { return ambient; }
#endif
vec3 tintSurface(vec3 col);
void main(){
    if(u.effects.z>.5 && worldPos.y<u.water.w-.02)discard;
    // Vertex::material uses the spare alpha range for light level. The
    // opaque terrain page carries per-column emission through its mip chain.
    vec4 sampled=filteredTexture();
#ifdef WB_BLENDED
    // Vertex::IceSurface and GlassSurface describe complete volumes. Keep
    // only the entering surface. Otherwise adjacent blocks exchange front
    // and back draw order across the screen and form a dark checkerboard.
    bool ice = abs(baseColor.a+2.) < .1;
    bool optical = ice || abs(baseColor.a+3.) < .1;
    if (optical && dot(u.camera.xyz-worldPos,faceNormal) <= 0.) discard;
    float visibility = 1.;
    if (optical) {
        // Clear glass pixels still reflect. The texture controls body tint
        // and the painted rim, not coverage of the reflecting interface.
        bool plain = atlasTile.x < 0. || all(equal(atlasTile,vec2(0.)));
        sampled.a *= ice ? .68 : (plain ? .20 : .54);
    }
    float emission=0.;
    float dryLava=0.;
    sampled.rgb*=baseColor.rgb;
    if (!optical) {
        sampled.a*=clamp(baseColor.a,0.,1.);
        if (sampled.a<.05) discard;
    }
#else
    bool page=atlasTile.x>=0.0 && abs(baseColor.a-3.0)<.5;
    bool cutout=baseColor.a<0.0;
    float emission=baseColor.a>4.5 ? 0.0 : clamp(page ? (1.0-sampled.a)*1.25 : abs(baseColor.a)-1.0,0.0,1.0);
    // A magma block emits level three into the world. Its luminous
    // cracks need separate surface radiance from the dark basalt crust.
    if(abs(baseColor.a-2.25)<.01)
        emission=.035+.95*smoothstep(.22,.78,sampled.r)*smoothstep(.055,.32,sampled.g);
    float dryLava=page ? 1.0-smoothstep(0.0,.2,sampled.a) : (step(3.5,baseColor.a)-step(4.5,baseColor.a));
    sampled.rgb*=baseColor.rgb;
    sampled.a=page ? 1.0 : sampled.a*min(1.0,abs(baseColor.a));
    if(sampled.a<(cutout ? .35 : .05))discard;
    if(cutout)sampled.a=1.0;
#endif
    float light=0.52+0.48*max(0.0,dot(faceNormal,normalize(vec3(-0.45,0.85,0.3))));
    vec3 col=sampled.rgb*(light+.48*emission+.5*blockLight);
    vec2 uv=abs(faceNormal.y)>0.5?worldPos.xz:(abs(faceNormal.x)>0.5?worldPos.zy:worldPos.xy);
    vec2 cell=abs(fract(uv-0.5)-0.5)/max(fwidth(uv),vec2(0.0001));
    vec2 lines=(1.0-smoothstep(vec2(0.24),vec2(1.14),cell))*
               (1.0-smoothstep(vec2(.18),vec2(.65),fwidth(uv)));
    float edge=max(lines.x,lines.y);

    if(u.sunColor.w>0.5){
        vec3 ambient=mix(u.groundColor.rgb,u.skyColor.rgb,faceNormal.y*.5+.5)*u.skyColor.w;
        float sunlight=shadowVisibility(worldPos,faceNormal);
#ifdef WB_DXR
        sunlight=wbSun(worldPos,faceNormal,sunlight);
#ifndef WB_BLENDED
        ambient=wbBounce(worldPos,faceNormal,ambient,gl_FragCoord.xy);
#endif
#endif
#ifdef WB_BLENDED
        visibility=sunlight;
#endif
        vec3 direct=u.sunColor.rgb*max(0.0,dot(faceNormal,u.sunDirection.xyz))*u.sunDirection.w*sunlight;
        col=sampled.rgb*(ambient+direct+blockLight+vec3(1.45*emission))*u.groundColor.w;
        if(u.envFlags.z>0.5){
            // Keep low settings useful over large maps; high settings also work
            // at editing distance (100% has a 250-block e-folding distance).
            float haze=u.horizonColor.w;
            float density=(haze+63.0*pow(haze,4.0))/16000.0;
            float fog=1.0-exp(-distance(worldPos,u.camera.xyz)*density);
            vec3 ray=normalize(worldPos-u.camera.xyz);
            float glow=pow(max(0.0,dot(ray,u.sunDirection.xyz)),16.0)*u.sunDirection.w*.22;
            col=mix(col,(u.horizonColor.rgb+u.sunColor.rgb*glow)*u.groundColor.w,fog);
        }
        col=col/(vec3(1.0)+col*.35);
    }
#ifdef WB_BLENDED
    if (optical) {
        vec3 ray = normalize(worldPos-u.camera.xyz);
        vec3 normal = normalize(faceNormal);
        float cosine = clamp(-dot(ray,normal),0.,1.);
        float f0 = ice ? .02 : .04;
        float fresnel = f0+(1.-f0)*pow(1.-cosine,5.);
        // A clear voxel volume has a rear interface too. Account for
        // internal reflections analytically without drawing back faces.
        float transmission = ice ? .68 : 1.;
        fresnel += transmission*fresnel*(1.-fresnel)/(1.+fresnel);
        vec3 reflectedRay = reflect(ray,normal);
        vec3 reflection = wbEnvironmentReflection(reflectedRay,ice,visibility);
#ifdef WB_DXR
        vec4 traced = wbReflect(worldPos,normal,reflectedRay,reflection);
        reflection = traced.rgb + 3.5*wbScatter(worldPos,reflectedRay,traced.w,0xffffffu);
#endif
        // Work in premultiplied contributions, then recover straight RGB
        // for both renderers' SRC_ALPHA blend. Reflection must not be
        // attenuated by texture alpha a second time.
        // A UNORM target clamps the source before blending. Move any
        // highlight above white into the reflected coverage so a clear
        // pane has the same glint with and without the FP16 post pass.
        float peak = max(1.,max(reflection.r,max(reflection.g,reflection.b)));
        float reflected = min(1.,peak*fresnel);
        float body = (1.-reflected)*sampled.a;
        sampled.a = body+reflected;
        col = (col*body+reflection*(reflected/peak))/sampled.a;
    }
#endif
    if(u.renderData.w>.5)
        col*=1.0-edge*.32*(1.0-smoothstep(100.0,300.0,distance(worldPos,u.camera.xyz)));
    // Beer-Lambert extinction along the actual visible ray inside the water.
    // The terrain/structures below the surface are fogged, not the surface alpha.
    if(u.waterFog.z>.5 && min(worldPos.y,u.camera.y)<u.water.w &&
       !seaExcluded(worldPos.xz+faceNormal.xz*.01) &&
       !(u.camera.w>.5 && u.waterReflectionTint.w>.5 && worldPos.y>=u.water.w)){
        float segment=distance(u.camera.xyz,worldPos);
        if(u.camera.y>u.water.w)
            segment*=clamp((u.water.w-worldPos.y)/max(.001,u.camera.y-worldPos.y),0.0,1.0);
        else if(worldPos.y>u.water.w)
            segment*=clamp((u.water.w-u.camera.y)/max(.001,worldPos.y-u.camera.y),0.0,1.0);
        float transmission=exp(-u.waterFog.x*max(0.0,segment-u.waterFog.y));
        // Imported lava lakes below sea level may have no seawater over
        // them. The marker excludes only the visible top, never sea lanterns.
        if(u.camera.y>=u.water.w)transmission=mix(transmission,1.0,dryLava);
        col=mix(u.waterFogColor.rgb,col,transmission);
    }
    if (u.lightCount.x > 0.) {
        vec3 delta = worldPos-u.camera.xyz;
        col += wbScatter(u.camera.xyz,normalize(delta),length(delta),wbTile(delta));
    }
    if(u.params.x<-.5) col=tintSurface(col);
    if(u.params.x>0.5){
        vec3 delta=abs((u.brushInverse*vec4(worldPos-u.brush.xyz,0)).xyz);
        float d=u.params.y<1.5?(u.params.z>0.5?max(delta.x,delta.z):length(delta.xz)):(u.params.z>0.5?max(delta.x,max(delta.y,delta.z)):length(delta));
        float pixel=max(fwidth(d),.08);
        float band=1.0-smoothstep(.6*pixel,1.5*pixel,abs(d-u.brush.w*u.params.w));
        float outer=1.0-smoothstep(.6*pixel,1.5*pixel,abs(d-u.brush.w));
        col=mix(col,vec3(0.62,0.87,0.91),outer*0.45);
        col=mix(col,vec3(0.30,0.88,0.98),band*0.95);
        if(d<u.brush.w)col=mix(col,vec3(0.25,0.75,0.85),0.10);
    }
    if(u.flags.x>0.5){
        // Derivatives keep the boundary readable in pixels across exact meshes
        // and far tiles. Apply after atmosphere so fog cannot hide the selection.
        vec2 pixelSize=max(fwidth(worldPos.xz),vec2(.0001));
        vec2 inset=min(worldPos.xz-u.selection.xy,u.selection.zw-worldPos.xz)/pixelSize;
        float edge=min(inset.x,inset.y);
        float coverage=smoothstep(-.75,.75,edge);
        float outline=1.0-smoothstep(1.0,2.5,edge);
        col=mix(col,vec3(1.0,0.68,0.2),coverage*(.12+.78*outline));
    }
    // Depth and opacity belong to different pipelines. An ice texel can
    // have 100% coverage even though its mesh uses source-alpha blending.
#ifdef WB_BLENDED
    fragColor=vec4(col,clamp(sampled.a,0.,1.));
#else
    fragColor=vec4(col,min(65504.,1./gl_FragCoord.w));
#endif
}
#include "map_tint.glsl"
