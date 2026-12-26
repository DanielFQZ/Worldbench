#version 440
layout(location=0) in vec3 position;
layout(location=1) in vec3 tangent;
layout(location=4) in vec3 instanceOffset;
layout(location=2) in vec4 color;
layout(location=3) in vec2 stroke;
layout(location=0) out vec4 lineColor;
// Same std140 offsets as voxel.vert. renderData.w is the raster height.
layout(std140,binding=0) uniform Scene { mat4 mvp; vec4 reserved[37]; vec4 renderData; } u;
void main() {
    lineColor = color;
    gl_Position = u.mvp * vec4(position+instanceOffset, 1.0);
    if (stroke.x == -2.0) {
        // Marker strokes use two parallel one-pixel lines. Expand along
        // their screen normal without changing depth or rebuilding vertices.
        if (stroke.y!=0.0) {
            float invAspect=length(vec3(u.mvp[0].x,u.mvp[1].x,u.mvp[2].x)) * 0.577350269;
            vec4 d=u.mvp*vec4(tangent,0.);
            vec2 t=d.xy*gl_Position.w-gl_Position.xy*d.w;
            t.x/=max(invAspect,.001);
            vec2 normal=vec2(-t.y*invAspect,t.x)/max(length(t),.00001);
            gl_Position.xy+=normal*(2.*stroke.y*gl_Position.w/max(1.,abs(u.renderData.w)));
        }
        // The surface is already raised a fraction of a block. A fixed
        // clip-space bias would let distant lines bleed through a ridge.
        return;
    }
    // Stable contact at model faces without pulling rear edges through walls.
    gl_Position.z -= 0.0000004 * gl_Position.w;
}
