#version 330 core
precision highp float;
uniform sampler2D colors,marks;
uniform vec3 canvas;
uniform vec2 origin;
uniform vec2 pitch;
uniform float squareMode;
uniform vec4 pondRect;
uniform vec3 background;
out vec4 color;
void main() {
    vec2 pixel=vec2(gl_FragCoord.x,canvas.x-gl_FragCoord.y)-canvas.yz;
    vec2 grid=vec2(textureSize(colors,0));
    vec2 p=pixel/pitch+origin;
    vec2 uv=p/grid;
    ivec2 cell=ivec2(p);
    vec4 cellColor=texelFetch(colors,cell,0);
    vec3 pigment=cellColor.rgb;
    if(max(pigment.r,max(pigment.g,pigment.b))<.002) {
        color=vec4(background,1.);
        return;
    }
    vec4 m=texelFetch(marks,cell,0);
    vec2 d=fract(p)-.5;
    float angle=m.z*3.14159265;
    vec2 axis=vec2(cos(angle),sin(angle));
    vec2 q=abs(vec2(dot(d,axis),dot(d,vec2(-axis.y,axis.x))));
    vec2 r=max(vec2(.025),m.xy*.5);
    float dist=mix(length(q/r),max(q.x/r.x,q.y/r.y),m.w)-1.;
    float aa=.57/min(pitch.x,pitch.y);
    float coverage=1.-smoothstep(-aa,aa,dist*min(r.x,r.y));
    vec2 off=vec2(1.28,.8)/grid;
    vec3 haze=.25*(texture(colors,uv+off).rgb+texture(colors,uv-off).rgb+
            texture(colors,uv+vec2(off.x,-off.y)).rgb+texture(colors,uv+vec2(-off.x,off.y)).rgb);
    vec3 base=.20*texture(colors,uv).rgb+.188*haze+.17*haze*haze;
    vec3 rgb=base+pigment*.64*coverage;
    if(squareMode>.5) {
        bool inside=p.x>=pondRect.x && p.x<pondRect.x+pondRect.z &&
                    p.y>=pondRect.y && p.y<pondRect.y+pondRect.w;
        float alpha=inside?1.:clamp(cellColor.a*coverage,0.,1.);
        color=vec4(mix(background,rgb,alpha),1.);
    } else {
        color=vec4(rgb,1.);
    }
}
