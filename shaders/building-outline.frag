#version 440
layout(binding=1) uniform sampler2D mask;
layout(location=0) out vec4 color;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy), last = textureSize(mask,0)-1;
    // Keep the stroke inside visible selected pixels: no halo over an occluder.
    if (texelFetch(mask,p,0).r < .5) discard;
    float inside = 1.;
    for (int y=-1; y<=1; ++y) for (int x=-1; x<=1; ++x)
        inside = min(inside,texelFetch(mask,clamp(p+ivec2(x,y),ivec2(0),last),0).r);
    if (inside > .5) discard;
    color = vec4(.48,.85,.93,1.);
}
