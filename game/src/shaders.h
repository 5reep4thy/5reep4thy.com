#pragma once

// Positions reach the shaders relative to the camera, so that they stay exact far from the base.
namespace shaders {

inline constexpr const char* kStart = R"(#version 300 es
precision highp float; precision highp int; precision highp sampler2DArrayShadow;
)";

// Sunlight, its shadows, and the lamps. The near shadows come from three shadow maps; the
// long ones of hills from a map of how high the shadow reaches at each place.
// REAL is defined for the realistic picture: soft shadows, dust and cloth seen from close up.
inline constexpr const char* kLight = R"(
uniform vec3 sun, camera, earth; uniform float day, sunny;  // the light all round, 0 underground; how much the sun shines
uniform mat4 cascade[3]; uniform vec3 cascadeEnd, cascadeTexel;
uniform sampler2DArrayShadow shadows; uniform sampler2D farShadow, farNext; uniform float worldSize, farMix;
uniform int lamps; uniform vec3 lampAt[6], lampTo[6], lampColor[6]; uniform vec2 lampShape[6];
uniform float held;  // for what is in the player's hands, which their own body must not shade
#ifdef REAL
uniform highp sampler2DArray shadowDepth; uniform vec3 cascadeDeep;
#endif
float hash2(vec2 p) { vec3 q = fract(vec3(p.xyx) * 0.1031); q += dot(q, q.yzx + 33.33); return fract((q.x + q.y) * q.z); }
float sunlight(vec3 at, vec3 normal) {
  if (sunny <= 0.0) return 0.0;
  vec3 world = at + camera;
  vec2 uv = world.xz / worldSize + 0.5;
  float reach = mix(texture(farShadow, uv).r, texture(farNext, uv).r, farMix);
  float light = smoothstep(-1.6, 1.2, world.y - reach) * sunny;
  float d = length(at);
  if (light <= 0.0 || d >= cascadeEnd.z) return light;
  int c = d < cascadeEnd.x ? 0 : d < cascadeEnd.y ? 1 : 2;
  vec3 p = (cascade[c] * vec4(at + normal * cascadeTexel[c] * 2.2 + sun * held, 1.0)).xyz * 0.5 + 0.5;
  float texel = 1.0 / float(textureSize(shadows, 0).x), sum = 0.0;
  float a = hash2(gl_FragCoord.xy) * 6.2832; mat2 turn = mat2(cos(a), sin(a), -sin(a), cos(a)) * texel;
#ifdef REAL
  // The sun is a disc, so a shadow is sharp at the foot of what casts it and softer further off.
  float over = 0.0, found = 0.0;
  for (int i = 0; i < 6; i++) {
    float r = sqrt((float(i) + 0.5) / 6.0), t = float(i) * 2.39996;
    float d = texture(shadowDepth, vec3(p.xy + turn * vec2(cos(t), sin(t)) * r * 5.0, float(c))).r;
    if (d < p.z - 0.0008) over += d, found += 1.0;
  }
  float wide = 1.1;
  if (found > 0.0) wide = clamp((p.z - over / found) * cascadeDeep[c] * 0.008 / cascadeTexel[c], 1.1, 9.0);
  for (int i = 0; i < 10; i++) {
    float r = sqrt((float(i) + 0.5) / 10.0), t = float(i) * 2.39996;
    sum += texture(shadows, vec4(p.xy + turn * vec2(cos(t), sin(t)) * r * wide, float(c), p.z - 0.0005 - 0.00008 * wide));
  }
  float near = sum * 0.1;
#else
  for (int i = 0; i < 4; i++) {
    vec2 o = turn * 1.6 * vec2(i < 2 ? -0.7 : 0.7, (i & 1) == 0 ? -0.7 : 0.7);
    sum += texture(shadows, vec4(p.xy + o, float(c), p.z - 0.0006));
  }
  float near = sum * 0.25;
#endif
  return light * mix(near, 1.0, smoothstep(0.85, 1.0, d / cascadeEnd.z));
}
vec3 lamplight(vec3 at, vec3 normal) {
  vec3 sum = vec3(0.0);
  for (int i = 0; i < lamps; i++) {
    vec3 to = lampAt[i] - at; float d = length(to); to /= d;
    float cone = smoothstep(lampShape[i].x, mix(lampShape[i].x, 1.0, 0.6), dot(-to, lampTo[i]));
#ifdef REAL
    // Brightest in the middle, and what it grazes stays dark.
    if (lampShape[i].x > -1.0) cone *= 0.3 + 0.95 * pow(clamp((dot(-to, lampTo[i]) - lampShape[i].x) / (1.0 - lampShape[i].x), 0.0, 1.0), 2.5);
    sum += lampColor[i] * lampShape[i].y * cone * (0.05 + 0.95 * max(dot(normal, to), 0.0)) * smoothstep(-0.1, 0.1, dot(normal, to)) / (1.0 + d * d * 0.025);
#else
    sum += lampColor[i] * lampShape[i].y * cone * (0.25 + 0.75 * max(dot(normal, to), 0.0)) * step(0.0, dot(normal, to) + 0.1) / (1.0 + d * d * 0.02);
#endif
  }
  return sum;
}
// Moon dust is brightest seen with the sun behind you, and hardly darkens towards the edge.
vec3 dust(vec3 albedo, vec3 normal, vec3 view, float light, vec3 at) {
  float up = max(dot(normal, sun), 0.0), out_ = max(dot(normal, view), 0.0);
  float g = acos(clamp(dot(view, sun), -1.0, 1.0));
  float phase = 0.72 + 0.55 * exp(-g * 2.2) + 0.5 * exp(-g * 14.0);
  float lit = mix(up, 1.6 * up / (up + out_ + 0.12), 0.45) * phase * light;
  vec3 fill = vec3(0.045, 0.056, 0.08) * (0.55 + 0.45 * max(dot(normal, earth), 0.0)) + vec3(0.02, 0.018, 0.016) * (0.5 - 0.5 * normal.y);
#ifdef REAL
  // No air to scatter light: whatever the sun misses is close to black.
  return albedo * (vec3(4.75, 4.62, 4.45) * lit + fill * mix(0.045, 1.15, day) + lamplight(at, normal));
#else
  return albedo * (vec3(4.5, 4.33, 4.08) * lit + fill * mix(0.045, 2.2, day) + lamplight(at, normal));
#endif
}
)";

inline constexpr const char* kTerrainVertex = R"(
layout(location=0) in vec3 grid; layout(location=1) in vec2 heights; layout(location=2) in vec4 shape;
uniform mat4 view; uniform vec3 origin; uniform vec2 morph; uniform float spacing, bend;
out vec3 vAt; out vec4 vShape;
void main() {
  vec3 at = origin + vec3(grid.x * spacing, heights.x, grid.z * spacing);
  float t = clamp((length(at) - morph.x) / (morph.y - morph.x), 0.0, 1.0);
  at.y = origin.y + mix(heights.x, heights.y, t) - grid.y * spacing * 3.0;
  vAt = at; vShape = shape;
  // Seen from high up the world is a ball, or its edge would show. Only the picture is bent.
  at.y -= bend * dot(at.xz, at.xz);
  gl_Position = view * vec4(at, 1.0);
})";
inline constexpr const char* kTerrainFragment = R"(
in vec3 vAt; in vec4 vShape; out vec4 color;
uniform sampler2D detail, tracks; uniform vec4 trackArea;
mat2 spin(float a) { return mat2(cos(a), sin(a), -sin(a), cos(a)); }
void main() {
  vec2 world = vAt.xz + camera.xz; float d = length(vAt);
  vec2 slope = vShape.xy; vec3 base = normalize(vec3(slope.x, sqrt(max(0.02, 1.0 - dot(slope, slope))), slope.y));
  // The same tile at four sizes, each turned, so that no repeat shows.
  vec2 s = vec2(0.0); float tone = 0.0, w;
  w = 1.0 - smoothstep(6.0, 30.0, d);
  if (w > 0.0) { vec4 t = texture(detail, world / 1.9); s += (t.xy - 0.5) * 1.1 * w; tone += (t.w - 0.5) * w; }
  w = 1.0 - smoothstep(40.0, 160.0, d);
  if (w > 0.0) { mat2 r = spin(0.9); vec4 t = texture(detail, r * world / 7.7); s += (t.xy - 0.5) * r * 1.0 * w; tone += (t.w - 0.5) * 0.8 * w; }
  { mat2 r = spin(2.2); vec4 t = texture(detail, r * world / 41.0); s += (t.xy - 0.5) * r * 0.7 * (1.0 - smoothstep(300.0, 1200.0, d)); tone += (t.w - 0.5) * 0.7; }
  { mat2 r = spin(4.0); vec4 t = texture(detail, r * world / 330.0); s += (t.xy - 0.5) * r * 0.4; tone += (t.w - 0.5) * 0.6; }
  float small = 1.0, glint = 0.0;
#ifdef REAL
  if (d < 14.0) {
    // Grains and crumbs under one's feet, each with a shadow of its own.
    float w1 = 1.0 - smoothstep(3.0, 9.0, d), w2 = 1.0 - smoothstep(7.0, 14.0, d);
    mat2 r = spin(1.7); vec4 t = texture(detail, r * world / 0.43);
    s += (t.xy - 0.5) * r * 0.9 * w1; tone += (t.w - 0.5) * 0.9 * w1;
    float here = texture(detail, world / 1.9).z, over = 0.0;
    vec2 way = normalize(sun.xz);
    for (int i = 1; i <= 5; i++) {
      float far_ = 0.006 * float(i * i) * 0.55 + 0.004;
      over = max(over, texture(detail, (world + way * far_) / 1.9).z - here - far_ * 7.5);
    }
    small = 1.0 - 0.75 * smoothstep(0.0, 0.07, over) * w2;
    // Beads of glass in the dust flash as one walks by.
    vec2 cell = floor(world * 230.0);
    float bead = hash2(cell + 0.5), turned = hash2(cell + floor(vAt.xz * 9.0 + camera.y * 5.0));
    glint = step(0.9985, bead) * step(0.7, turned) * (1.0 - smoothstep(1.5, 5.0, d));
  }
#endif
  float pressed = 0.0;
  vec2 fromTracks = abs(world - trackArea.xy);
  if (max(fromTracks.x, fromTracks.y) < trackArea.z * 0.47) {
    vec2 uv = world / trackArea.z; float e = trackArea.w;
    float here = texture(tracks, uv).r;
    vec2 g = vec2(texture(tracks, uv + vec2(e, 0)).r - texture(tracks, uv - vec2(e, 0)).r, texture(tracks, uv + vec2(0, e)).r - texture(tracks, uv - vec2(0, e)).r);
    float fade = 1.0 - smoothstep(12.0, 23.0, d);
    s = s * (1.0 - 0.6 * here * fade) + g * 1.5 * fade; pressed = here * fade;
  }
  vec3 normal = normalize(base + vec3(s.x, 0.0, s.y));
  float light = sunlight(vAt, base) * smoothstep(-0.03, 0.06, dot(base, sun)) * small;
  float bright = vShape.z * 2.0 - 1.0;
  vec3 albedo = mix(vec3(0.115, 0.113, 0.112), vec3(0.235, 0.226, 0.212), clamp(0.5 + 0.42 * bright + 0.35 * tone, 0.0, 1.0));
#ifdef REAL
  albedo = mix(vec3(dot(albedo, vec3(0.34))), albedo, 0.75) * (0.86 + 0.5 * clamp(tone * 0.5 + 0.25, 0.0, 1.0));
#endif
  albedo *= 1.0 - 0.32 * pressed;
  color = vec4(dust(albedo, normal, -vAt / d, light, vAt) + glint * light * 3.0, 1.0);
})";

inline constexpr const char* kThingVertex = R"(
layout(location=0) in vec3 position; layout(location=1) in vec3 normal; layout(location=2) in vec4 paint; layout(location=3) in vec4 matter;
layout(location=4) in vec4 row0; layout(location=5) in vec4 row1; layout(location=6) in vec4 row2; layout(location=7) in vec4 tint;
uniform mat4 view; uniform float bend;
out vec3 vAt, vNormal, vPaint, vOwn; out vec4 vMatter; out float vGlow;
void main() {
  vec4 p = vec4(position, 1.0); vOwn = position;
  vAt = vec3(dot(row0, p), dot(row1, p), dot(row2, p));
  // Good for uneven scaling as well.
  vec3 size = vec3(dot(vec3(row0.x, row1.x, row2.x), vec3(row0.x, row1.x, row2.x)), dot(vec3(row0.y, row1.y, row2.y), vec3(row0.y, row1.y, row2.y)), dot(vec3(row0.z, row1.z, row2.z), vec3(row0.z, row1.z, row2.z)));
  vec3 n = normal / size;
  vNormal = vec3(dot(row0.xyz, n), dot(row1.xyz, n), dot(row2.xyz, n));
  vPaint = paint.rgb * paint.rgb * mix(vec3(1.0), tint.rgb, matter.z);
  vGlow = paint.a * tint.a; vMatter = matter;
  gl_Position = view * vec4(vAt - vec3(0.0, bend * dot(vAt.xz, vAt.xz), 0.0), 1.0);
})";
inline constexpr const char* kThingFragment = R"(
in vec3 vAt, vNormal, vPaint, vOwn; in vec4 vMatter; in float vGlow; out vec4 color;
uniform sampler2D detail;
void main() {
  float d = length(vAt); vec3 normal = normalize(vNormal), view = -vAt / d;
  if (dot(normal, view) < -0.2) normal = -normal;  // the inside of something open
  float light = sunlight(vAt, normal);
  if (vMatter.w > 0.5) {  // rock
    vec3 world = vAt + camera, blend = abs(normal); blend /= blend.x + blend.y + blend.z;
    vec4 t = texture(detail, world.zy / 1.7) * blend.x + texture(detail, world.xz / 1.7) * blend.y + texture(detail, world.xy / 1.7) * blend.z;
    vec3 n = normalize(normal + (vec3(t.x, t.z, t.y) - 0.5) * 0.9);
    color = vec4(dust(vPaint * (0.75 + 0.6 * t.w), n, view, light, vAt) + vPaint * vGlow * 6.0, 1.0);
    return;
  }
  float metal = vMatter.x, rough = max(vMatter.y, 0.06); vec3 paint = vPaint;
#ifdef REAL
  if (d < 16.0) {  // cloth has folds and a weave, metal has scratches, and dust sticks to all of it
    float w = 1.0 - smoothstep(7.0, 16.0, d), fine = 1.0 - smoothstep(1.2, 4.0, d), cloth = (1.0 - metal) * smoothstep(0.5, 0.75, rough);
    vec3 b = abs(normal); b /= b.x + b.y + b.z;
    vec4 t = texture(detail, vOwn.zy * 1.1) * b.x + texture(detail, vOwn.xz * 1.1) * b.y + texture(detail, vOwn.xy * 1.1) * b.z;
    normal = normalize(normal + (t.xzy - 0.5) * vec3(1.0, 0.5, 1.0) * w * mix(0.12, 0.55, cloth));
    vec4 f = texture(detail, vOwn.zy * 5.3) * b.x + texture(detail, vOwn.xz * 5.3) * b.y + texture(detail, vOwn.xy * 5.3) * b.z;
    normal = normalize(normal + (f.xzy - 0.5) * vec3(1.0, 0.5, 1.0) * fine * mix(0.08, 0.3, cloth));
    rough = clamp(rough + (t.w - 0.5) * 0.5 * w, 0.06, 1.0);
    paint *= mix(1.0, 0.72 + 0.5 * t.w, w * (1.0 - 0.6 * metal));
  }
#endif
  float up = max(dot(normal, sun), 0.0), nv = max(dot(normal, view), 0.02);
  vec3 f0 = mix(vec3(0.04), paint, metal), h = normalize(view + sun);
  float a = rough * rough, a2 = a * a, nh = max(dot(normal, h), 0.0), q = nh * nh * (a2 - 1.0) + 1.0;
  vec3 fresnel = f0 + (1.0 - f0) * pow(1.0 - max(dot(view, h), 0.0), 5.0);
  float k = a * 0.5, shape = a2 / (3.1416 * q * q) * 0.25 / ((up * (1.0 - k) + k) * (nv * (1.0 - k) + k));
  // What a shiny surface mirrors here: bright ground, black sky and the Earth.
  vec3 r = reflect(-view, normal), edge = f0 + (max(vec3(1.0 - rough), f0) - f0) * pow(1.0 - nv, 5.0);
  float down = smoothstep(0.05 + rough * 0.6, -0.12 - rough * 0.6, r.y);
  vec3 mirror = vec3(0.52, 0.5, 0.47) * down * (0.75 + 0.35 * dot(r.xz, sun.xz)) + vec3(0.25, 0.4, 0.8) * smoothstep(0.985, 0.995, dot(r, earth)) * (1.0 - rough);
  vec3 bounce = vec3(0.21, 0.2, 0.19) * (0.5 - 0.5 * normal.y) + vec3(0.05, 0.062, 0.088);
#ifdef REAL
  bounce *= 0.72;
  vec3 gleam = vec3(0.0);
  for (int i = 0; i < lamps; i++) {
    vec3 to = lampAt[i] - vAt; float far_ = length(to); to /= far_;
    float cone = smoothstep(lampShape[i].x, mix(lampShape[i].x, 1.0, 0.6), dot(-to, lampTo[i])), n = max(dot(normal, normalize(to + view)), 0.0);
    gleam += lampColor[i] * lampShape[i].y * cone * pow(n, mix(160.0, 6.0, rough)) * (1.0 - rough * 0.8) / (1.0 + far_ * far_ * 0.05);
  }
  mirror += gleam * 0.5;
#endif
#ifdef REAL
  vec3 daylight = vec3(1.95, 1.9, 1.84);
#else
  vec3 daylight = vec3(2.75, 2.66, 2.52);
#endif
  vec3 lit = paint * (1.0 - metal) * (daylight * up * light + bounce * mix(0.03, 1.0, day) + lamplight(vAt, normal))
    + fresnel * min(shape, 40.0) * up * light * 5.0 + mirror * edge * mix(0.02, 1.0, day);
  color = vec4(min(lit, vec3(40.0)) + vPaint * vGlow * 6.0, 1.0);
})";
// The small screen on the player's wrist: a picture from the page.
inline constexpr const char* kScreenVertex = R"(
uniform mat4 view; uniform vec3 at, across, up; out vec2 vUv;
void main() {
  vec2 c = vec2(gl_VertexID & 1, gl_VertexID >> 1); vUv = vec2(c.x, 1.0 - c.y);
  gl_Position = view * vec4(at + across * (c.x * 2.0 - 1.0) + up * (c.y * 2.0 - 1.0), 1.0);
})";
inline constexpr const char* kScreenFragment = R"(
in vec2 vUv; uniform sampler2D source; uniform float bright; out vec4 color;
void main() { vec3 c = texture(source, vUv).rgb; color = vec4(c * c * bright + 0.004, 1.0); })";

// How much of its surroundings each place close by is hemmed in by, from the depth of the picture.
inline constexpr const char* kCornerFragment = R"(
in vec2 vNdc; out vec4 color; uniform highp sampler2D depth; uniform vec2 slope, texel, range;
float away(vec2 uv) { float d = textureLod(depth, uv, 0.0).r; return d < 0.0101 ? -1.0 : 2.0 * range.x * range.y / (range.y + range.x - (d * 2.0 - 1.0) * (range.y - range.x)); }
vec3 place(vec2 uv) { return vec3((uv * 2.0 - 1.0) * slope, -1.0) * away(uv); }
void main() {
  vec2 uv = vNdc * 0.5 + 0.5; vec3 p = place(uv); float z = -p.z;
  if (z < 0.0 || z > 90.0) { color = vec4(1.0); return; }
  vec3 l = p - place(uv - vec2(texel.x, 0.0)), r = place(uv + vec2(texel.x, 0.0)) - p;
  vec3 b = p - place(uv - vec2(0.0, texel.y)), t = place(uv + vec2(0.0, texel.y)) - p;
  vec3 n = normalize(cross(abs(l.z) < abs(r.z) ? l : r, abs(b.z) < abs(t.z) ? b : t));
  float wide = 0.55 + z * 0.03, turn = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) * 6.2832, sum = 0.0;
  vec2 reach = min(vec2(wide / z) / slope * 0.5, vec2(0.14));
  for (int i = 0; i < 12; i++) {
    float a = (float(i) + 0.5) / 12.0, e = a * 15.0 + turn;
    vec2 at = uv + vec2(cos(e), sin(e)) * a * reach;
    float s = away(at); if (s < 0.0) continue;
    vec3 v = vec3((at * 2.0 - 1.0) * slope, -1.0) * s - p; float vv = dot(v, v);
    sum += max(0.0, dot(v, n) - 0.012 * z) * max(0.0, 1.0 - vv / (wide * wide)) / (vv + 0.01);
  }
  color = vec4(mix(clamp(1.0 - sum * wide * 0.28, 0.0, 1.0), 1.0, smoothstep(50.0, 90.0, z)));
})";
inline constexpr const char* kSmoothFragment = R"(
in vec2 vNdc; out vec4 color; uniform sampler2D source; uniform highp sampler2D depth; uniform vec2 texel, range;
float away(vec2 uv) { float d = textureLod(depth, uv, 0.0).r; return 2.0 * range.x * range.y / (range.y + range.x - (d * 2.0 - 1.0) * (range.y - range.x)); }
void main() {
  vec2 uv = vNdc * 0.5 + 0.5; float z = away(uv), sum = 0.0, all = 0.0;
  for (int y = -2; y < 2; y++) for (int x = -2; x < 2; x++) {
    vec2 at = uv + (vec2(x, y) + 0.5) * texel;
    float w = max(0.001, 1.0 - abs(away(at) - z) / (0.05 * z + 0.05));
    sum += texture(source, at).r * w, all += w;
  }
  color = vec4(sum / all);
})";
// How bright the picture is, which the eye gets used to. Blended over the last one.
inline constexpr const char* kExposureFragment = R"(
out vec4 color; uniform sampler2D source; uniform float rate;
void main() {
  float sum = 0.0, all = 0.01;
  for (int y = 0; y < 12; y++) for (int x = 0; x < 12; x++) {
    vec3 c = textureLod(source, (vec2(x, y) + 0.5) / 12.0, 0.0).rgb; float l = dot(c, vec3(0.3, 0.6, 0.1));
    if (isnan(l) || isinf(l)) continue;  // one broken pixel would stay in here for good
    l = min(l, 3.0); float w = l + 0.02;
    sum += l * w, all += w;
  }
  color = vec4(vec3(sum / all), rate);
})";

inline constexpr const char* kNothing = "void main() {}";

// Footprints and wheel marks, pressed into a map of the ground around the player.
inline constexpr const char* kStampVertex = R"(
layout(location=0) in vec4 mark; layout(location=1) in float kind;
uniform vec4 area; uniform vec2 shift; out vec2 vUv; flat out float vKind;
void main() {
  vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0 - 1.0;
  vec2 size = kind < 0.5 ? vec2(0.085, 0.17) : vec2(0.13, mark.w);
  float c = cos(mark.z), s = sin(mark.z); vec2 p = corner * size;
  vec2 at = mark.xy + vec2(c * p.x + s * p.y, -s * p.x + c * p.y);
  vUv = vec2(corner.x, corner.y * (kind < 0.5 ? 1.0 : mark.w / 0.13)); vKind = kind;
  vec2 local = fract(mark.xy / area.z) + (at - mark.xy) / area.z + shift;
  gl_Position = vec4(local * 2.0 - 1.0, 0.0, 1.0);
})";
inline constexpr const char* kStampFragment = R"(
in vec2 vUv; flat in float vKind; out vec4 color;
void main() {
  float v;
  if (vKind < 0.5) {
    vec2 p = vUv; float waist = mix(0.72, 0.98, smoothstep(-0.2, 0.6, abs(p.y + 0.1)));
    float edge = 1.0 - smoothstep(0.8, 0.98, length(vec2(p.x / waist, max(abs(p.y) - 0.35, 0.0) / 0.65)));
    v = edge * (0.62 + 0.38 * step(0.0, sin(p.y * 24.0)));
  } else {
    v = (1.0 - smoothstep(0.7, 1.0, abs(vUv.x))) * (0.5 + 0.35 * step(0.0, sin((vUv.y + abs(vUv.x) * 0.6) * 9.0)));
  }
  color = vec4(v);
})";

inline constexpr const char* kPuffVertex = R"(
layout(location=0) in vec4 at; layout(location=1) in vec4 look;
uniform mat4 view; uniform float pixels; out vec4 vLook; out float vLight;
void main() {
  gl_Position = view * vec4(at.xyz, 1.0);
  gl_PointSize = clamp(at.w * pixels / gl_Position.w, 1.0, 180.0);
  vLook = look;
})";
inline constexpr const char* kPuffFragment = R"(
in vec4 vLook; out vec4 color;
void main() {
  float d = length(gl_PointCoord - 0.5) * 2.0;
  float a = (1.0 - smoothstep(0.1, 1.0, d)) * vLook.a;
  color = vec4(vLook.rgb * a, a);
})";

// A column of light over a place to go.
inline constexpr const char* kBeamVertex = R"(
uniform mat4 view; uniform vec3 at; uniform vec2 size; out vec2 vUv;
void main() {
  vUv = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  vec3 side = normalize(vec3(at.z, 0.0, -at.x) + vec3(1e-5));
  gl_Position = view * vec4(at + side * (vUv.x - 0.5) * size.x + vec3(0.0, vUv.y * size.y, 0.0), 1.0);
})";
inline constexpr const char* kBeamFragment = R"(
in vec2 vUv; uniform vec4 glow; out vec4 color;
void main() {
  float x = abs(vUv.x - 0.5) * 2.0;
  float a = (exp(-x * x * 7.0) * 0.45 + exp(-x * x * 160.0)) * pow(clamp(1.0 - vUv.y, 0.0, 1.0), 1.6) * (1.0 - smoothstep(0.85, 1.0, x));
  color = vec4(glow.rgb * a * glow.a, 0.0);
})";

inline constexpr const char* kSkyVertex = R"(
out vec2 vNdc;
void main() { vNdc = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0); gl_Position = vec4(vNdc, 1.0, 1.0); })";
inline constexpr const char* kSkyFragment = R"(
in vec2 vNdc; out vec4 color;
uniform vec3 right, up, ahead, sun, earth; uniform vec2 slope; uniform float time;
float hash(vec3 p) { p = fract(p * 0.3183099 + 0.1); p *= 17.0; return fract(p.x * p.y * p.z * (p.x + p.y + p.z)); }
float noise(vec3 x) {
  vec3 i = floor(x), f = fract(x); f = f * f * (3.0 - 2.0 * f);
  return mix(mix(mix(hash(i), hash(i + vec3(1,0,0)), f.x), mix(hash(i + vec3(0,1,0)), hash(i + vec3(1,1,0)), f.x), f.y),
             mix(mix(hash(i + vec3(0,0,1)), hash(i + vec3(1,0,1)), f.x), mix(hash(i + vec3(0,1,1)), hash(i + vec3(1,1,1)), f.x), f.y), f.z);
}
float fbm(vec3 p) { float s = 0.0, a = 0.5; for (int i = 0; i < 5; i++) { s += a * noise(p); p = p * 2.03 + 7.1; a *= 0.5; } return s; }
void main() {
  vec3 d = normalize(ahead + right * vNdc.x * slope.x + up * vNdc.y * slope.y);
  vec3 c = vec3(0.0);
  float b = dot(d, normalize(vec3(0.45, 0.35, -0.82)));
  float cloud = noise(d * 7.0) * 0.5 + noise(d * 15.0) * 0.3 + noise(d * 33.0) * 0.2;
  float band = exp(-b * b / 0.028) * (0.25 + 1.1 * cloud), lane = exp(-b * b / 0.002) * smoothstep(0.4, 0.65, cloud);
  c += mix(vec3(0.018, 0.022, 0.036), vec3(0.04, 0.032, 0.026), 0.5 + 0.5 * d.x) * band * (1.0 - 0.75 * lane);
  float s = dot(d, sun), off = acos(clamp(s, -1.0, 1.0));
  c += vec3(1.0, 0.95, 0.86) * (70.0 * (1.0 - smoothstep(0.0075, 0.0095, off)) + 0.9 * exp(-off * 55.0) + 0.07 * exp(-off * 9.0));
  const float R = 0.052;
  float e = dot(d, earth), miss = sqrt(max(0.0, 1.0 - e * e));
  if (e > 0.0 && miss < R * 1.12) {
    vec3 ex = normalize(cross(vec3(0.3, 1.0, 0.0), earth)), ey = cross(earth, ex);
    vec2 p = vec2(dot(d, ex), dot(d, ey)) / R; float r2 = dot(p, p);
    if (r2 < 1.0) {
      vec3 n = p.x * ex + p.y * ey - sqrt(1.0 - r2) * earth;
      float a = time * 0.004; vec3 q = vec3(p.x, p.y, sqrt(1.0 - r2)); q.xz = mat2(cos(a), sin(a), -sin(a), cos(a)) * q.xz;
      float land = smoothstep(0.5, 0.54, fbm(q * 1.9 + 3.0)), dry = fbm(q * 4.0 + 9.0);
      vec3 ground = mix(vec3(0.012, 0.045, 0.14), mix(vec3(0.05, 0.11, 0.035), vec3(0.32, 0.23, 0.12), smoothstep(0.4, 0.6, dry)), land);
      ground = mix(ground, vec3(0.75), smoothstep(0.8, 0.9, abs(q.y) + dry * 0.12));
      float clouds = smoothstep(0.48, 0.72, fbm(q * vec3(2.6, 4.4, 2.6) + fbm(q * 3.0) * 1.6 + a));
      float day = dot(n, sun), light = smoothstep(-0.12, 0.35, day);
      vec3 lit = mix(ground, vec3(0.8), clouds) * light * 2.6;
      lit += vec3(0.9, 0.8, 0.6) * pow(max(dot(reflect(-sun, n), -earth), 0.0), 30.0) * (1.0 - land) * (1.0 - clouds) * 0.9;
      lit += vec3(0.16, 0.38, 1.0) * pow(1.0 - sqrt(1.0 - r2), 2.2) * light * 1.9;
      c = lit + vec3(0.0015, 0.002, 0.004);
    } else {
      vec3 n = normalize(p.x * ex + p.y * ey);
      c += vec3(0.16, 0.4, 1.0) * exp(-(sqrt(r2) - 1.0) * 34.0) * smoothstep(-0.25, 0.4, dot(n, sun)) * 0.9;
    }
  }
  color = vec4(c, 1.0);
})";
inline constexpr const char* kStarVertex = R"(
layout(location=0) in vec4 star; layout(location=1) in vec3 tint;
uniform mat4 view; uniform vec3 earth; uniform float dpr; out vec3 vColor;
void main() {
  gl_Position = view * vec4(star.xyz * 100.0, 1.0); gl_Position.z = gl_Position.w * 0.99999;
  gl_PointSize = dpr * (1.3 + 2.4 * smoothstep(0.4, 2.5, star.w));
  vColor = tint * star.w * (dot(star.xyz, earth) > 0.99855 ? 0.0 : 1.0);
})";
inline constexpr const char* kStarFragment = R"(
in vec3 vColor; out vec4 color;
void main() { float d = length(gl_PointCoord - 0.5) * 2.0; color = vec4(vColor * exp(-d * d * 3.0), 0.0); })";

inline constexpr const char* kDownFragment = R"(
in vec2 vNdc; out vec4 color; uniform sampler2D source; uniform vec2 texel; uniform float first;
vec3 take(vec2 uv) { vec3 c = min(texture(source, uv).rgb, vec3(24.0)); if (isnan(c.r + c.g + c.b)) c = vec3(0.0); return first > 0.5 ? c * smoothstep(0.9, 2.4, max(c.r, max(c.g, c.b))) : c; }
void main() {
  vec2 uv = vNdc * 0.5 + 0.5;
  color = vec4(take(uv) * 0.5 + (take(uv + texel) + take(uv - texel) + take(uv + vec2(texel.x, -texel.y)) + take(uv + vec2(-texel.x, texel.y))) * 0.125, 1.0);
})";
inline constexpr const char* kUpFragment = R"(
in vec2 vNdc; out vec4 color; uniform sampler2D source; uniform vec2 texel; uniform float strength;
void main() {
  vec2 uv = vNdc * 0.5 + 0.5; vec3 c = texture(source, uv).rgb * 4.0;
  for (int i = 0; i < 4; i++) {
    float a = float(i) * 1.5708; vec2 o = vec2(cos(a), sin(a)) * texel;
    c += texture(source, uv + o).rgb * 2.0 + texture(source, uv + mat2(0.707, 0.707, -0.707, 0.707) * o * 1.414).rgb;
  }
  color = vec4(c / 16.0 * strength, 1.0);
})";
inline constexpr const char* kFinalFragment = R"(
in vec2 vNdc; out vec4 color; uniform sampler2D scene, bloom; uniform float faint, time, glow; uniform vec2 size;
uniform float visor, fog, cracks, day;  // of the helmet, in first person
#ifdef REAL
uniform sampler2D corners, exposure; uniform highp sampler2D depth; uniform vec3 sunAt;
#endif
float hash(float n) { return fract(sin(n * 91.345) * 47453.545); }
float noise(vec2 p) {
  vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f); float n = i.x + i.y * 57.0;
  return mix(mix(hash(n), hash(n + 1.0), f.x), mix(hash(n + 57.0), hash(n + 58.0), f.x), f.y);
}
// Lines that run out from where the glass was hit, and a few across.
float crack(vec2 p, float seed, float reach) {
  float r = length(p), k = (atan(p.y, p.x) / 6.2832 + 0.5) * 9.0 + (noise(vec2(r * 3.5, seed)) - 0.5) * 0.5 + (noise(vec2(r * 24.0, seed + 4.0)) - 0.5) * 0.09, line = floor(k);
  float ends = reach * (0.35 + 0.65 * hash(line + seed)), off = abs(fract(k) - 0.5) * r * 0.7;
  float c = (1.0 - smoothstep(0.0008, 0.0034, off)) * step(r, ends);
  float q = r / reach * 4.0 + hash(line + seed * 3.0);
  return max(c, (1.0 - smoothstep(0.002, 0.008, abs(fract(q) - 0.5) * reach * 0.25)) * step(r, ends * 0.33) * step(0.4, hash(line * 7.0 + floor(q) + seed)) * 0.7);
}
void main() {
  vec2 uv = vNdc * 0.5 + 0.5, flat_ = vec2(vNdc.x * size.x / size.y, vNdc.y);
  float broken = 0.0;
  if (cracks > 0.0) {
    float wide = size.x / size.y;
    broken = crack(flat_ - vec2(0.72 * wide, 0.5), 3.0, 0.75 * min(1.0, cracks * 3.0));
    if (cracks > 0.34) broken = max(broken, crack(flat_ - vec2(-0.8 * wide, -0.35), 8.0, 0.8 * min(1.0, cracks * 3.0 - 1.0)));
    if (cracks > 0.67) broken = max(broken, crack(flat_ - vec2(-0.45 * wide, 0.82), 14.0, 1.0 * min(1.0, cracks * 3.0 - 2.0)));
    uv += broken * 0.006;
  }
  vec3 c = texture(scene, uv).rgb;
#ifdef REAL
  // Only what the sun does not light directly is darker in corners.
  float lum = dot(c, vec3(0.3, 0.6, 0.1));
  c *= mix(texture(corners, uv).r, 1.0, smoothstep(0.35, 1.6, lum) * 0.7);
#endif
  c += texture(bloom, uv).rgb * glow;
#ifdef REAL
  if (sunAt.z > 0.5) {
    float seen = 0.0;
    for (int i = 0; i < 9; i++) { float a = float(i) * 2.4, r = 0.011 * sqrt(float(i) / 9.0); seen += step(1.0, textureLod(depth, sunAt.xy + vec2(cos(a) * size.y / size.x, sin(a)) * r, 0.0).r); }
    vec2 inside = step(abs(sunAt.xy - 0.5), vec2(0.5)); seen *= inside.x * inside.y / 9.0;
    if (seen > 0.0) {
      vec2 s = (sunAt.xy * 2.0 - 1.0) * vec2(size.x / size.y, 1.0), to = flat_ - s; float r = length(to), a = atan(to.y, to.x);
      float star = pow(abs(cos(a * 3.0 + 0.4)), 220.0) * exp(-r * 5.0) * 0.4 + exp(-r * 9.0) * 0.5;
      vec3 flare = vec3(1.0, 0.95, 0.88) * star;
      for (int i = 0; i < 4; i++) {  // light thrown back and forth between the lenses
        float f = float(i), where = 0.35 + f * 0.42, big = 0.05 + 0.05 * hash(f + 2.0);
        float e = length(flat_ + s * (where - 0.1)) / big;
        flare += mix(vec3(0.35, 0.6, 1.0), vec3(1.0, 0.55, 0.3), hash(f + 5.0)) * (1.0 - smoothstep(0.8, 1.0, e)) * (0.3 + 0.7 * e * e) * 0.035;
      }
      c += flare * seen;
    }
  }
  float seenLight = texture(exposure, vec2(0.5)).r;
  c *= mix(1.0, clamp(pow(0.55 / max(seenLight, 0.05), 0.55), 0.6, 1.2), day);
  if (day > 0.0) c *= 1.0 + 0.6 * (1.0 - smoothstep(0.3, 0.9, day));  // eyes get used to the night
#endif
  float rim = pow(pow(abs(vNdc.x) * 0.93, 5.0) + pow(abs(vNdc.y) * 0.95, 5.0), 0.2);
  if (visor > 0.0) {
    // The edge of the helmet, dust on the glass, and breath that settles on it.
    float light = mix(0.05, 1.0, day), dirt = smoothstep(0.74, 0.95, noise(flat_ * 46.0)) * smoothstep(0.35, 1.3, length(vNdc));
    c += vec3(0.5, 0.49, 0.46) * dirt * 0.035 * light * visor;
    float mist = fog * smoothstep(1.15 - fog * 0.9, 1.5 - fog * 0.5, length(vNdc) + 0.25 * noise(flat_ * 5.0) - 0.12 * vNdc.y);
    c = mix(c, vec3(0.42, 0.47, 0.5) * light, clamp(mist, 0.0, 0.8) * visor);
    c = mix(c, c * 0.35 + vec3(0.75, 0.82, 0.9) * light, broken * 0.75);
    c += vec3(0.3, 0.4, 0.55) * smoothstep(0.95, 0.985, rim) * (1.0 - smoothstep(0.985, 1.0, rim)) * 0.14 * light * visor;
    c *= 1.0 - smoothstep(0.985, 1.02, rim) * 0.94 * visor;
  }
  c *= 1.0 - 0.28 * smoothstep(0.55, 1.5, length(vNdc));
  c *= 0.92;
#ifdef REAL
  c = max(vec3(0.0), mix(vec3(dot(c, vec3(0.3, 0.6, 0.1))), c, 0.92));
  c = pow(c, vec3(1.06)) * 1.02;
#endif
  c = clamp(c * (2.51 * c + 0.03) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0);
  c = pow(c, vec3(1.0 / 2.2));
  // Out of oxygen: the view closes in.
  c *= mix(1.0, 1.0 - smoothstep(1.3 - faint * 1.5, 1.6 - faint * 1.2, length(vNdc)), step(0.001, faint));
  vec3 g = fract(vec3(gl_FragCoord.xyx) * 0.1031 + fract(time * 7.13)); g += dot(g, g.yzx + 33.33);
  float grain = fract((g.x + g.y) * g.z) - 0.5;
#ifdef REAL
  c += grain * (0.006 + 0.02 * dot(c, vec3(0.333)));
#else
  c += grain / 255.0;
#endif
  color = vec4(c, 1.0);
})";

}  // namespace shaders
