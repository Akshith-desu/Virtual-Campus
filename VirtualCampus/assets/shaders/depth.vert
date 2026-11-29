#version 330 core
// Shadow pass: render the scene from the sun; only depth is written.
layout(location = 0) in vec3 aPos;
layout(location = 3) in vec4 aColor;     // rgb + building id
layout(location = 4) in vec4 aInstance;

uniform mat4 uLightSpace;   // light projection * light view
uniform mat4 uModel;
uniform int  uInstanced;

// ground slope - same as scene.vert, so shadows land where the geometry is
uniform sampler2D uHeightTex;
uniform sampler2D uBaseTex;
uniform vec3 uTerrain;
uniform float uTerrainScale;

float lift(vec3 world, float id) {
    if (id > 0.5) return texelFetch(uBaseTex, ivec2(int(id + 0.5) - 1, 0), 0).r * uTerrainScale;
    vec2 t = ((world.xz - uTerrain.xy) / uTerrain.z + 0.5) / vec2(textureSize(uHeightTex, 0));
    return texture(uHeightTex, t).r * uTerrainScale;
}

void main() {
    mat4 model = uModel;
    if (uInstanced >= 1) {
        float c = cos(aInstance.w), s = sin(aInstance.w), k = aInstance.z;
        model = mat4(vec4(c * k, 0, -s * k, 0), vec4(0, k, 0, 0), vec4(s * k, 0, c * k, 0),
                     vec4(aInstance.x, 0, aInstance.y, 1));
    }
    vec4 world = model * vec4(aPos, 1.0);
    world.y += lift(world.xyz, aColor.a);
    gl_Position = uLightSpace * world;
}
