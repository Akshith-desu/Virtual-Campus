#version 330 core
// Shows the shadow map (the depth image rendered from the sun) in a corner of the screen.
// The light uses an orthographic projection, so its depth is already linear; the campus only uses
// a thin slice of the 1..2400 m depth range around 1200 m, which is stretched to black..white here.
in vec2 vNdc;

uniform sampler2D uDepth;
uniform float uLo, uHi;        // depth values shown as black / white

out vec4 FragColor;

void main() {
    float d = texture(uDepth, vNdc * 0.5 + 0.5).r;
    float g = clamp((d - uLo) / (uHi - uLo), 0.0, 1.0);
    FragColor = vec4(vec3(g), 1.0);
}
