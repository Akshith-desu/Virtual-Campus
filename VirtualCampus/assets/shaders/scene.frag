#version 330 core
// Fragment shader: texture mapping (incl. a texture ARRAY of facade materials), normal mapping and
// parallax occlusion mapping (facade relief with self-shadowing), shadow mapping (PCF),
// Flat / Gouraud / Blinn-Phong shading, night window lights, hover highlight, distance fog,
// and a z-buffer debug view.
in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUV;
in vec3 vColor;
in vec3 vGouraud;
in float vSpecG;
flat in float vId;
flat in float vMat;            // buildings: wall material + 4 * roof type; areas: surface kind

uniform vec3  uColor;          // material colour multiplier
uniform vec3  uLightDir;       // direction TOWARDS the light (sun or moon)
uniform vec3  uLightColor;
uniform vec3  uAmbient;
uniform vec3  uViewPos;
uniform vec3  uFogColor;
uniform float uFogDensity;
uniform int   uPattern;        // 0 = ground cover, 1 = ground, 2 = road, 3 = building, 4 = tree,
                               // 6 = overlay (tour path), 7 = route to a teacher (animated arrows)
uniform float uNight;          // 0 = day, 1 = night
uniform float uHighlight;      // id of the building under the cursor (0 = none)
uniform float uSelected;       // id of the clicked building (0 = none)
uniform int   uShading;        // 0 = flat, 1 = Gouraud, 2 = Phong
uniform float uFade;           // 0..1: wash out (buildings outside the campus)
uniform float uTime;           // seconds (water ripples, route arrows)

// textures
uniform sampler2D uTex;        // detail texture for this draw (grass, asphalt, paving)
uniform sampler2D uRoofTex;    // roofs
uniform sampler2D uAsphaltTex; // parking areas
uniform sampler2DArray uFacade;        // wall materials: rgb colour, a = 0 wall / 0.6 frame / 1 glass
uniform sampler2DArray uFacadeRelief;  // same layers: rgb tangent-space normal, a = height
uniform float uTexScale;       // world-space tiling for horizontal surfaces (1 / metres)
uniform int   uUseTextures;
uniform float uRelief;         // facade relief strength: 0 = flat walls, 1 = full depth

// shadows
uniform sampler2DShadow uShadowMap;
uniform mat4  uLightSpace;     // world -> light clip space
uniform int   uUseShadows;
uniform int   uSoftShadows;    // percentage-closer filtering

// depth-buffer view
uniform int   uDepthView;      // 0 = normal colours, 1 = linearised depth (log scale), 2 = raw z-buffer value
uniform float uNear, uFar;

out vec4 FragColor;

const vec2  CELL = vec2(4.0, 3.5);   // metres per facade texture cell (tex::FACADE_CELL_W / H)
const float RELIEF = 0.30;           // depth of the facade relief in metres (tex::RELIEF_DEPTH)

float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }

// 1 = fully lit, 0 = in shadow
float shadowFactor(vec3 N, vec3 L) {
    if (uUseShadows == 0) return 1.0;
    // normal offset: nudge the lookup point off the surface to avoid "shadow acne"
    vec3 p = vWorldPos + N * 0.12;
    vec4 ls = uLightSpace * vec4(p, 1.0);
    vec3 proj = ls.xyz / ls.w * 0.5 + 0.5;               // NDC -> [0,1] texture space
    if (proj.z > 1.0 || proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0) return 1.0;
    float bias = 0.0002 + 0.0006 * (1.0 - max(dot(N, L), 0.0));
    float ref = proj.z - bias;
    if (uSoftShadows == 0) return texture(uShadowMap, vec3(proj.xy, ref));
    vec2 texel = 1.0 / vec2(textureSize(uShadowMap, 0));
    float sum = 0.0;
    for (int x = -1; x <= 1; ++x)                         // 3x3 PCF; each tap is also
        for (int y = -1; y <= 1; ++y)                     // hardware-filtered (2x2) -> soft edges
            sum += texture(uShadowMap, vec3(proj.xy + vec2(x, y) * texel, ref));
    return sum / 9.0;
}

// ---- facade relief (all in tangent space: x along the wall, y up, z out of the wall)
float reliefDepth(vec2 uv, float layer, vec2 gx, vec2 gy) {      // 0 = outermost, 1 = deepest
    return 1.0 - textureGrad(uFacadeRelief, vec3(uv, layer), gx, gy).a;
}

// Parallax occlusion mapping: step along the view ray into the height field until it is below
// the surface, then interpolate between the last two steps. Vt = direction to the eye.
vec2 parallax(vec2 uv, vec3 Vt, float layer, float scale, vec2 gx, vec2 gy, out float hitDepth) {
    float steps = mix(32.0, 10.0, clamp(Vt.z, 0.0, 1.0));       // more steps at grazing angles
    float stepDepth = 1.0 / steps;
    vec2 P = Vt.xy / max(Vt.z, 0.15) * (RELIEF * scale) / CELL;  // uv shift over the full depth
    vec2 dUV = P * stepDepth;
    vec2 cur = uv;
    float rayDepth = 0.0;
    float mapDepth = reliefDepth(cur, layer, gx, gy);
    for (int i = 0; i < 32; ++i) {
        if (rayDepth >= mapDepth) break;
        cur -= dUV;
        rayDepth += stepDepth;
        mapDepth = reliefDepth(cur, layer, gx, gy);
    }
    vec2 prev = cur + dUV;
    float after = mapDepth - rayDepth;                                            // <= 0: below the surface
    float before = reliefDepth(prev, layer, gx, gy) - (rayDepth - stepDepth);      // >= 0: above it
    float w = after / (after - before - 1e-5);
    hitDepth = mix(rayDepth, rayDepth - stepDepth, w);
    return mix(cur, prev, w);
}

// Self-shadowing: from the hit point walk towards the light. If the height field rises above that
// ray (a sunshade over a window, the side of a window reveal), the point is in shadow.
float parallaxShadow(vec2 uv, float hitDepth, vec3 Lt, float layer, float scale, vec2 gx, vec2 gy) {
    if (Lt.z <= 0.0 || hitDepth < 0.01) return 1.0;
    vec2 P = Lt.xy / max(Lt.z, 0.1) * (RELIEF * scale) / CELL;
    float occl = 0.0;
    for (int i = 1; i <= 10; ++i) {
        float f = float(i) / 10.0;
        float rayDepth = hitDepth * (1.0 - f);
        float mapDepth = reliefDepth(uv + P * hitDepth * f, layer, gx, gy);
        occl = max(occl, clamp((rayDepth - mapDepth) * 12.0, 0.0, 1.0));
    }
    return 1.0 - 0.85 * occl;
}

void main() {
    // ---- z-buffer view: what the depth test compares, shown as grey (black = near, white = far)
    if (uDepthView > 0) {
        float z = gl_FragCoord.z, g;
        if (uDepthView == 2) g = z;                       // raw: non-linear, nearly everything is close to 1
        else {
            float ndc = z * 2.0 - 1.0;
            float eyeDist = 2.0 * uNear * uFar / (uFar + uNear - ndc * (uFar - uNear));   // undo the projection
            g = log(eyeDist / uNear) / log(uFar / uNear);                                 // log scale
        }
        FragColor = vec4(vec3(clamp(g, 0.0, 1.0)), 1.0);
        return;
    }

    // screen-space derivatives, taken here (uniform control flow) and passed to textureGrad below
    vec2 uvDx = dFdx(vUV), uvDy = dFdy(vUV);
    vec3 pDx = dFdx(vWorldPos), pDy = dFdy(vWorldPos);

    // ---- normal: interpolated (Gouraud/Phong) or per-face (flat, from screen-space derivatives)
    vec3 N = normalize(vNormal);
    if (uShading == 0) {
        N = normalize(cross(pDx, pDy));
        if (dot(N, vNormal) < 0.0) N = -N;
    }
    vec3 Ngeo = N;                                        // the surface's own normal (before bump/relief)
    vec3 L = normalize(uLightDir);
    vec3 V = normalize(uViewPos - vWorldPos);
    vec3 H = normalize(L + V);                            // Blinn-Phong half vector

    int mat = int(vMat + 0.5);
    int wallMat = mat % 4, roofType = mat / 4;

    vec3 base = uColor * vColor;
    vec3 emissive = vec3(0.0);
    float shininess = 32.0, specStrength = 0.12;
    float reliefShadow = 1.0;
    bool plain = (uPattern == 3 && vUV.y > 899.0);        // rooftop tanks, doors, solar panels: own colour
    bool roof = (uPattern == 3 && Ngeo.y > 0.5 && !plain);

    // ---- texture mapping
    if (uPattern == 1) {                                  // ground: grass texture, planar mapping
        vec3 g = vec3(0.42, 0.55, 0.28);
        if (uUseTextures == 1) {
            // Anti-tiling. Seen from afar, a repeating 7 m tile forms a visible grid. So:
            //  1) blend the tile with a rotated, rescaled copy of itself, steered by large-scale noise
            //  2) fade the tile's own pattern into its average colour (smallest mip level) with distance
            //  3) keep only large-scale light/dark variation (two rotated samples at unrelated scales)
            vec2 p = vWorldPos.xz * uTexScale;
            mat2 r1 = mat2(0.8, 0.6, -0.6, 0.8), r2 = mat2(0.28, -0.96, 0.96, 0.28);
            float m1 = texture(uTex, r1 * p * 0.071 + 0.37).g, m2 = texture(uTex, r2 * p * 0.0173 + 0.71).g;
            vec3 g1 = texture(uTex, p).rgb, g2 = texture(uTex, r2 * p * 0.77 + 0.5).rgb;
            g = mix(g1, g2, smoothstep(0.35, 0.65, m2 * 1.6 - 0.3));
            vec3 avg = textureLod(uTex, vec2(0.5), 20.0).rgb;
            g = mix(g, avg, 0.85 * smoothstep(120.0, 500.0, length(uViewPos - vWorldPos)));
            g *= 0.55 + 0.9 * (0.6 * m1 + 0.4 * m2);
        }
        base *= g * 1.05;
    } else if (uPattern == 0 || uPattern == 2) {          // lawns, pitches, water, parking, paths, roads
        int kind = uPattern == 0 ? mat : 0;               // 0 lawn/path, 1 pitch, 2 scrub, 3 water, 4 parking
        if (kind == 3) {                                  // water: moving ripples, reflects the sky
            vec2 q = vWorldPos.xz;
            vec2 d1 = vec2(0.8, 0.6), d2 = vec2(-0.5, 0.866), d3 = vec2(0.96, -0.28);
            vec2 grad = d1 * cos(dot(q, d1) * 1.3 + uTime * 1.7) * 0.6
                      + d2 * cos(dot(q, d2) * 2.1 + uTime * 2.3) * 0.4
                      + d3 * cos(dot(q, d3) * 3.7 + uTime * 3.1) * 0.25;
            N = normalize(vec3(-grad.x * 0.06, 1.0, -grad.y * 0.06));
            float fresnel = pow(1.0 - max(dot(N, V), 0.0), 3.0);
            base = mix(vec3(0.12, 0.24, 0.30), uFogColor, 0.15 + 0.7 * fresnel);
            shininess = 220.0; specStrength = 1.0;
        } else if (uUseTextures == 1) {
            vec3 detail = kind == 4
                ? textureGrad(uAsphaltTex, vWorldPos.xz * 0.25, pDx.xz * 0.25, pDy.xz * 0.25).rgb
                : textureGrad(uTex, vWorldPos.xz * uTexScale, pDx.xz * uTexScale, pDy.xz * uTexScale).rgb;
            base *= 0.55 + 0.6 * luma(detail);
            if (kind == 1) base *= 0.93 + 0.1 * step(0.5, fract(vWorldPos.x / 9.0));          // mowing stripes
            if (kind == 2) {                                                                   // patchy scrub
                vec2 s = vWorldPos.xz * uTexScale * 0.21 + 0.5;
                base *= 0.8 + 0.4 * textureGrad(uTex, s, pDx.xz * uTexScale * 0.21, pDy.xz * uTexScale * 0.21).g;
            }
        }
        if (uPattern == 2) {                              // dashed centre line
            float centre = step(abs(vUV.y - 0.5), 0.02);
            float dash = step(0.5, fract(vUV.x));
            base = mix(base, vec3(0.95, 0.9, 0.6), centre * dash);
        }
    } else if (plain) {
        if (vUV.x > 0.5) {                                // solar glass: cell grid, glossy
            vec2 g = fract(vWorldPos.xz * vec2(6.0, 3.5));
            base *= 1.0 - 0.45 * max(step(0.92, g.x), step(0.9, g.y));
            shininess = 128.0; specStrength = 0.9;
        } else specStrength = 0.08;
    } else if (roof) {
        vec2 rp = vWorldPos.xz * 0.2;
        float dirt = luma(textureGrad(uRoofTex, rp, pDx.xz * 0.2, pDy.xz * 0.2).rgb);
        if (roofType == 1) {                              // corrugated metal sheet (uv in metres along / across)
            const float pitch = 0.25;                     // one corrugation every 25 cm
            float perPixel = (abs(uvDx.y) + abs(uvDy.y)) / pitch;
            float fade = 1.0 - smoothstep(0.25, 0.7, perPixel);   // fade out before it aliases
            float ph = vUV.y / pitch * 6.2831853;
            // world direction in which uv.y grows, from the derivatives (2x2 linear system)
            float det = pDx.x * pDy.z - pDx.z * pDy.x;
            vec2 g = abs(det) > 1e-12 ? vec2(pDy.z * uvDx.y - pDx.z * uvDy.y, pDx.x * uvDy.y - pDy.x * uvDx.y) / det : vec2(0.0, 1.0);
            g = length(g) > 1e-6 ? normalize(g) : vec2(0.0, 1.0);
            N = normalize(Ngeo + vec3(g.x, 0.0, g.y) * cos(ph) * 0.45 * fade);
            base *= mix(1.0, 0.9 + 0.1 * sin(ph), fade);
            // sheet overlaps every 3 m (a 4.5 cm dark line), faded out once it is thinner than a pixel
            float seamPixels = 0.045 / max(abs(uvDx.x) + abs(uvDy.x), 1e-5);
            float seam = step(0.985, fract(vUV.x / 3.0)) * smoothstep(0.7, 1.5, seamPixels);
            base *= 1.0 - 0.3 * seam;
            if (uUseTextures == 1) base *= 0.82 + 0.25 * dirt;
            shininess = 48.0; specStrength = 0.35;
        } else if (uUseTextures == 1) base *= 0.6 + 0.5 * dirt;
    } else if (uPattern == 3 && vUV.y > 499.0) {          // parapets, rooftop rooms, porches, compound wall
        float coping = step(0.25, fract(vUV.y));          // the top of a parapet is a little darker
        base *= mix(1.0, 0.86, coping);
        if (uUseTextures == 1) {
            // the plain band of the building's own wall material (below the window sills), repeating
            // every 7 brick courses (0.6125 m) up the wall
            vec2 puv = vec2(vUV.x, 0.06 + mod(vWorldPos.y, 0.6125) / CELL.y);
            vec2 gx = vec2(uvDx.x, pDx.y / CELL.y), gy = vec2(uvDy.x, pDy.y / CELL.y);
            base *= textureGrad(uFacade, vec3(puv, float(wallMat)), gx, gy).rgb;
        }
        // soft darkening where the wall meets the ground (cheap ambient occlusion)
        base *= mix(0.7, 1.0, smoothstep(0.0, 1.2, vWorldPos.y));
    } else if (uPattern == 3) {                           // walls: facade material, one cell per window bay
        float glass;
        vec3 t;
        vec2 uv = vUV;
        if (uUseTextures == 1) {
            float layer = float(wallMat);
            vec3 T = cross(Ngeo, vec3(0.0, 1.0, 0.0));    // along the wall, the direction u grows
            vec3 B = vec3(0.0, 1.0, 0.0);                 // up the wall, the direction v grows
            float scale = uRelief * (1.0 - smoothstep(80.0, 160.0, length(uViewPos - vWorldPos)));
            if (scale > 0.001 && length(T) > 0.5) {
                T = normalize(T);
                float hitDepth;
                uv = parallax(vUV, vec3(dot(V, T), dot(V, B), dot(V, Ngeo)), layer, scale, uvDx, uvDy, hitDepth);
                vec3 nt = textureGrad(uFacadeRelief, vec3(uv, layer), uvDx, uvDy).rgb * 2.0 - 1.0;
                nt.xy *= scale;
                N = normalize(T * nt.x + B * nt.y + Ngeo * nt.z);                        // normal mapping
                reliefShadow = parallaxShadow(uv, hitDepth, vec3(dot(L, T), dot(L, B), dot(L, Ngeo)), layer, scale, uvDx, uvDy);
            }
            vec4 f = textureGrad(uFacade, vec3(uv, layer), uvDx, uvDy);
            t = f.rgb; glass = f.a;
        } else {                                          // procedural fallback (step-2 look)
            vec2 c = fract(vUV);
            glass = step(0.25, c.x) * step(c.x, 0.75) * step(0.3, c.y) * step(c.y, 0.8);
            t = mix(vec3(1.0), vec3(0.25, 0.32, 0.4), glass);
        }
        base = glass < 0.3 ? base * t : t;                // plaster is tinted, frames/glass are not
        if (vWorldPos.y < 0.7) {                          // darker plinth: plain, no wall relief
            base = vColor * vec3(0.55, 0.52, 0.5); glass = 0.0;
            N = Ngeo; reliefShadow = 1.0;
        }
        base *= mix(0.72, 1.0, smoothstep(0.0, 3.0, vWorldPos.y));                    // contact shadow
        if (glass > 0.9) { shininess = 96.0; specStrength = 0.6; }
        // at night some windows light up (pseudo-random per window)
        float r = fract(sin(dot(floor(uv) + vId * 7.31, vec2(12.9898, 78.233))) * 43758.5453);
        emissive = step(0.9, glass) * step(0.45, r) * uNight * vec3(1.0, 0.82, 0.5) * 0.9;
    } else if (uPattern == 4) {                           // trees: soft, little specular
        specStrength = 0.03;
    } else if (uPattern == 6) {                           // overlays: mostly self-lit so they read at night too
        emissive = pow(base, vec3(2.2)) * 0.45;
    } else if (uPattern == 7) {                           // route: arrows moving towards the destination
        float s = fract(vUV.x + abs(vUV.y - 0.5) * 0.8 - uTime * 0.9);   // chevron tips point forward
        base = mix(vec3(1.0, 0.45, 0.08), vec3(1.0, 0.88, 0.35), step(0.5, s));
        emissive = pow(base, vec3(2.2)) * 0.6;
        specStrength = 0.0;
    }

    // wash out the surroundings so the campus stands out (like the venue map)
    if (uFade > 0.0) base = mix(base, vec3(luma(base)) * vec3(0.95, 1.0, 0.95), uFade);

    // hover / selection highlight
    if (vId > 0.5 && abs(vId - uSelected) < 0.5)       { base = mix(base, vec3(1.0, 0.55, 0.1), 0.45); emissive += vec3(0.12, 0.06, 0.0); }
    else if (vId > 0.5 && abs(vId - uHighlight) < 0.5) { base = mix(base, vec3(1.0, 0.85, 0.3), 0.30); emissive += vec3(0.06, 0.05, 0.0); }

    base = pow(base, vec3(2.2));                          // sRGB -> linear space for lighting

    // ---- lighting
    float sh = shadowFactor(Ngeo, L) * reliefShadow;
    vec3 color;
    if (uShading == 1) {                                  // Gouraud: lighting came from the vertices
        vec3 lit = uAmbient + (vGouraud - uAmbient) * sh;
        color = lit * base + vSpecG * uLightColor * specStrength * sh;
    } else {                                              // flat / Phong: per-fragment
        float diff = max(dot(N, L), 0.0);
        float spec = diff > 0.0 ? pow(max(dot(N, H), 0.0), shininess) : 0.0;
        // hemispheric ambient: sky light from above, green light bounced off the lawns from below
        vec3 hemi = mix(vec3(0.55, 0.62, 0.45), vec3(1.0, 1.0, 1.05), N.y * 0.5 + 0.5);
        vec3 ambient = uAmbient * base * hemi;
        color = ambient + sh * (diff * uLightColor * base + spec * uLightColor * specStrength);
    }
    color += emissive;

    // ---- exponential-squared fog
    float d = length(uViewPos - vWorldPos);
    float fog = 1.0 - exp(-pow(d * uFogDensity, 2.0));
    color = mix(color, pow(uFogColor, vec3(2.2)), clamp(fog, 0.0, 1.0));

    FragColor = vec4(pow(color, vec3(1.0 / 2.2)), 1.0);  // gamma correction
}
