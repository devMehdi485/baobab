#version 450
layout(location = 0) in vec2 p;
layout(location = 0) out vec4 c;
layout(binding = 0) uniform sampler2D t;   // tous les niveaux
layout(binding = 1) uniform sampler2D t0;  // vue du seul niveau 0
void main() {
    vec4 b = texture(t0, p*0.25);
    if (p.x > 0.75) { c = b; return; }
    float z = 0.12/max(p.y - 0.3, 0.004);          // sol vu en perspective : tous les niveaux servent
    c = p.y < 0.3 ? textureLod(t, vec2(p.x, p.y*2.0), floor(p.x*8.0)) : texture(t, vec2((p.x - 0.4)*z*1.5, z));
}
