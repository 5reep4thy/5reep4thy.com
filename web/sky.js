// The moving sky: stars, a planet with its moon, satellites and meteors, drawn with WebGL2.
// The planet can be dragged round and clicked, and the sky answers the pointer too.
// Camera sits at the origin looking down -Z. The planet is a unit sphere.
import { brightStars, constellations } from "/stars.js";

const FOCAL = 1 / Math.tan((45 / 2) * (Math.PI / 180));
const SUN = normalize([-0.78, 0.42, 0.3]);
const SKY_SPEED = 0.0022; // radians per second

// ---- small vector helpers ----
function normalize(v) { const l = Math.hypot(...v); return v.map((x) => x / l); }
const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
const direction = (ra, dec) => [Math.cos(dec) * Math.cos(ra), Math.cos(dec) * Math.sin(ra), Math.sin(dec)];
const GALAXY_POLE = direction((12.857 * Math.PI) / 12, (27.13 * Math.PI) / 180);
const GALAXY_CORE = direction((17.761 * Math.PI) / 12, (-29 * Math.PI) / 180);

// ---- shaders ----
const starVertex = `#version 300 es
layout(location=0) in vec3 dir; layout(location=1) in float bright;
layout(location=2) in vec3 color; layout(location=3) in float seed;
uniform mat3 sky; uniform float aspect, time, dpr;
out vec3 vColor; out float vBright;
void main() {
  vec3 p = sky * dir;
  gl_Position = vec4(p.x * ${FOCAL} / aspect, p.y * ${FOCAL}, 0.0, -p.z);
  float twinkle = 1.0 + 0.22 * sin(time * (1.5 + seed * 3.0) + seed * 40.0);
  vBright = bright * twinkle;
  gl_PointSize = dpr * (1.7 + 13.0 * smoothstep(0.5, 1.7, bright));
  vColor = color;
}`;
const starFragment = `#version 300 es
precision highp float;
in vec3 vColor; in float vBright; out vec4 o;
void main() {
  float d = length(gl_PointCoord - 0.5) * 2.0;
  float core = exp(-d * d * 9.0), glow = 0.28 * exp(-d * 3.2) * (1.0 - smoothstep(0.7, 1.0, d));
  float a = min(1.0, min(1.0, vBright) * mix(1.0 - smoothstep(0.6, 1.0, d), core * 1.9 + glow * 1.4, smoothstep(0.5, 0.75, vBright)));
  o = vec4(mix(vColor, vec3(1.0), core * 0.5) * a, a);
}`;

// Diffuse light of the Milky Way, split by its dark dust lane.
const galaxyFragment = `#version 300 es
precision highp float;
uniform mat3 sky; uniform vec2 size; uniform vec3 pole, core; out vec4 o;
float hash(vec3 p) { p = fract(p * 0.3183099 + 0.1); p *= 17.0; return fract(p.x * p.y * p.z * (p.x + p.y + p.z)); }
float noise(vec3 x) {
  vec3 i = floor(x), f = fract(x); f = f * f * (3.0 - 2.0 * f);
  return mix(mix(mix(hash(i), hash(i + vec3(1,0,0)), f.x), mix(hash(i + vec3(0,1,0)), hash(i + vec3(1,1,0)), f.x), f.y),
             mix(mix(hash(i + vec3(0,0,1)), hash(i + vec3(1,0,1)), f.x), mix(hash(i + vec3(0,1,1)), hash(i + vec3(1,1,1)), f.x), f.y), f.z);
}
void main() {
  vec2 ndc = gl_FragCoord.xy / size * 2.0 - 1.0;
  vec3 d = transpose(sky) * normalize(vec3(ndc.x * size.x / size.y, ndc.y, -${FOCAL})) + 5.0;
  float n = noise(d * 5.0) * 0.5 + noise(d * 11.0) * 0.3 + noise(d * 24.0) * 0.2;
  d -= 5.0;
  float b = dot(d, pole) + (n - 0.5) * 0.12, toCore = 0.5 + 0.5 * dot(d, core);
  float band = exp(-b * b / 0.022) * (0.35 + 1.1 * n);
  float dust = exp(-b * b / 0.0016) * smoothstep(0.4, 0.62, n);
  vec3 c = mix(vec3(0.075, 0.095, 0.15), vec3(0.2, 0.16, 0.14), toCore * toCore) * band * (1.0 - 0.7 * dust);
  // Dither, or the faint gradient shows as steps.
  o = vec4(c + (hash(vec3(gl_FragCoord.xy, 1.0)) - 0.5) / 255.0, 0.0);
}`;

const quadVertex = `#version 300 es
void main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0; gl_Position = vec4(p, 0.0, 1.0); }`;

// Runs once: height, cloud, city-light and moisture maps of the planet in one texture.
const bakeFragment = `#version 300 es
precision highp float;
uniform vec2 size; out vec4 o;
float hash(vec3 p) { p = fract(p * 0.3183099 + 0.1); p *= 17.0; return fract(p.x * p.y * p.z * (p.x + p.y + p.z)); }
float noise(vec3 x) {
  vec3 i = floor(x), f = fract(x); f = f * f * (3.0 - 2.0 * f);
  return mix(mix(mix(hash(i), hash(i + vec3(1,0,0)), f.x), mix(hash(i + vec3(0,1,0)), hash(i + vec3(1,1,0)), f.x), f.y),
             mix(mix(hash(i + vec3(0,0,1)), hash(i + vec3(1,0,1)), f.x), mix(hash(i + vec3(0,1,1)), hash(i + vec3(1,1,1)), f.x), f.y), f.z);
}
float fbm(vec3 p, int octaves) {
  float s = 0.0, a = 0.5;
  for (int i = 0; i < octaves; i++) { s += a * noise(p); p = p * 2.03 + 11.7; a *= 0.5; }
  return s;
}
void main() {
  vec2 uv = gl_FragCoord.xy / size;
  float lon = uv.x * 6.2831853, lat = (uv.y - 0.5) * 3.14159265;
  vec3 n = vec3(cos(lat) * cos(lon), sin(lat), cos(lat) * sin(lon)) + 20.0;
  float height = fbm(n * 1.9 + 1.6 * fbm(n * 2.3, 4), 8);
  vec3 c = n * vec3(2.6, 4.6, 2.6);
  float swirl = fbm(c + 2.4 * fbm(c * 0.7 + 5.0, 5), 7);
  float city = pow(noise(n * 95.0), 4.0) * smoothstep(0.42, 0.62, fbm(n * 7.0 + 3.0, 4));
  o = vec4(height, smoothstep(0.47, 0.72, swirl), city, fbm(n * 4.0 + 40.0, 5));
}`;

const planetFragment = `#version 300 es
precision highp float;
uniform vec2 size; uniform vec3 center, sun; uniform float spin, drift, pitch, time; uniform vec4 pulses[4]; uniform sampler2D map;
out vec4 o;
const float TILT = 0.41;
float hash(vec2 p) { return fract(sin(dot(p, vec2(41.3, 289.1))) * 43758.5453); }
vec2 surface(vec3 n, float turn) {
  n.yz = vec2(n.y * cos(pitch) + n.z * sin(pitch), n.z * cos(pitch) - n.y * sin(pitch));
  n.xy = mat2(cos(TILT), -sin(TILT), sin(TILT), cos(TILT)) * n.xy;
  return vec2(atan(n.z, n.x) / 6.2831853 + turn, asin(clamp(n.y, -1.0, 1.0)) / 3.14159265 + 0.5);
}
void main() {
  vec2 ndc = gl_FragCoord.xy / size * 2.0 - 1.0;
  vec3 ray = normalize(vec3(ndc.x * size.x / size.y, ndc.y, -${FOCAL}));
  float along = dot(ray, center);
  vec3 nearest = ray * along - center;
  float miss = length(nearest), px = fwidth(miss);
  vec3 air = vec3(0.36, 0.64, 1.0);

  // Thin glow of atmosphere outside the limb, on the sunlit side only.
  float lit = smoothstep(-0.35, 0.6, dot(nearest / miss, sun));
  float h = max(miss - 1.0, 0.0);
  vec3 halo = air * lit * (0.75 * exp(-h * 60.0) + 0.16 * exp(-h * 13.0)) * (1.0 - smoothstep(0.2, 0.32, h));
  float cover = clamp((1.0 - miss) / px + 0.5, 0.0, 1.0);
  if (cover <= 0.0) { o = vec4(halo, 0.0); return; }

  vec3 n = normalize(ray * (along - sqrt(max(1.0 - miss * miss, 0.0))) - center);
  vec2 uv = surface(n, spin);
  vec4 ground = texture(map, uv);
  vec2 sky = surface(n, drift);
  float cloud = texture(map, sky).g;
  // Towards the sun: higher ground shades what is behind it, and clouds cast shadows.
  float relief = ground.r - texture(map, surface(normalize(n + sun * 0.006), spin)).r;
  float shadow = texture(map, surface(normalize(n + sun * 0.016), drift)).g;
  float latitude = abs(uv.y - 0.5) * 2.0;

  float land = smoothstep(0.505, 0.515, ground.r);
  float shallow = smoothstep(0.43, 0.51, ground.r);
  vec3 sea = mix(vec3(0.012, 0.055, 0.14), vec3(0.03, 0.2, 0.28), shallow * shallow);
  vec3 soil = mix(vec3(0.36, 0.27, 0.16), vec3(0.06, 0.13, 0.06), smoothstep(0.42, 0.56, ground.a + 0.12 * latitude));
  soil = mix(soil, vec3(0.34, 0.3, 0.27), smoothstep(0.58, 0.68, ground.r));
  float ice = smoothstep(0.76, 0.84, latitude + 0.22 * (ground.a - 0.5));
  vec3 albedo = mix(mix(sea, soil, land), vec3(0.8, 0.86, 0.92), ice);

  float incidence = dot(n, sun);
  float day = smoothstep(-0.06, 0.16, incidence);
  float light = max(incidence, 0.0) * 1.35 + 0.03;
  albedo *= (1.0 + clamp(relief * 9.0, -0.5, 0.5) * land) * (1.0 - 0.45 * shadow * (1.0 - cloud));
  float shine = pow(max(dot(reflect(-sun, n), -ray), 0.0), 42.0) * (1.0 - land) * (1.0 - ice) * (1.0 - cloud);
  vec3 color = mix(albedo * light + vec3(1.0, 0.82, 0.6) * shine * 0.6, vec3(0.95, 0.96, 1.0) * light, cloud * 0.88) * day;
  // Sunset band along the terminator, then city lights on the night side.
  color *= mix(vec3(1.0, 0.55, 0.34), vec3(1.0), smoothstep(0.0, 0.3, incidence));
  color += vec3(1.0, 0.66, 0.3) * ground.b * land * (1.0 - ice) * (1.0 - cloud * 0.8) * (1.0 - smoothstep(-0.16, 0.02, incidence)) * 1.8;
  float night = 1.0 - smoothstep(-0.2, 0.05, incidence);
  // Aurora: curtains that wander round each pole.
  float curtain = texture(map, vec2(uv.x * 2.0 + time * 0.004, 0.35 + 0.05 * sin(time * 0.11))).g;
  float ring = latitude - 0.74 - 0.07 * sin(uv.x * 18.85 + time * 0.13);
  color += mix(vec3(0.1, 0.9, 0.5), vec3(0.5, 0.25, 0.9), smoothstep(0.0, 0.07, ring))
    * exp(-ring * ring / 0.0016) * (0.25 + curtain) * (night * 0.9 + 0.12);
  // Lightning inside thick cloud on the night side.
  vec2 cell = floor(sky * vec2(44.0, 22.0));
  float beat = floor(time * 5.0), strike = step(0.994, hash(cell + beat * 0.37));
  vec2 inCell = fract(sky * vec2(44.0, 22.0)) - 0.5;
  color += vec3(0.65, 0.75, 1.0) * strike * exp(-dot(inCell, inCell) * 14.0) * smoothstep(0.35, 0.9, cloud) * night * 1.6;
  // Waves that spread over the surface from where it was clicked.
  float lon = uv.x * 6.2831853, lat = (uv.y - 0.5) * 3.14159265;
  vec3 place = vec3(cos(lat) * cos(lon), sin(lat), cos(lat) * sin(lon));
  for (int i = 0; i < 4; i++) {
    float age = pulses[i].w;
    if (age < 0.0) continue;
    float away = acos(clamp(dot(place, pulses[i].xyz), -1.0, 1.0)), front = age * 0.85;
    float wave = exp(-pow((away - front) / 0.022, 2.0)) + 0.5 * exp(-pow((away - front * 0.8) / 0.016, 2.0));
    wave += 0.35 * smoothstep(front, front - 0.35, away) * smoothstep(front - 0.5, front, away);
    color += vec3(1.0, 0.68, 0.34) * wave * pow(1.0 - age / 2.6, 1.5);
  }
  float rim = pow(1.0 - max(dot(n, -ray), 0.0), 3.2);
  color += air * rim * smoothstep(-0.2, 0.45, incidence) * 0.85 + vec3(0.0006, 0.0012, 0.003);

  color = pow(color / (1.0 + color * 0.22), vec3(1.0 / 2.0));
  o = vec4(mix(halo, color, cover), cover);
}`;

const moonFragment = `#version 300 es
precision highp float;
uniform vec2 size; uniform vec3 center, sun; uniform float radius, shade; out vec4 o;
float hash(vec3 p) { p = fract(p * 0.3183099 + 0.1); p *= 17.0; return fract(p.x * p.y * p.z * (p.x + p.y + p.z)); }
float noise(vec3 x) {
  vec3 i = floor(x), f = fract(x); f = f * f * (3.0 - 2.0 * f);
  return mix(mix(mix(hash(i), hash(i + vec3(1,0,0)), f.x), mix(hash(i + vec3(0,1,0)), hash(i + vec3(1,1,0)), f.x), f.y),
             mix(mix(hash(i + vec3(0,0,1)), hash(i + vec3(1,0,1)), f.x), mix(hash(i + vec3(0,1,1)), hash(i + vec3(1,1,1)), f.x), f.y), f.z);
}
// Bowls with raised rims, scattered one to a cell.
float craters(vec3 p) {
  vec3 cell = floor(p); float h = 0.0;
  for (int k = 0; k < 27; k++) {
    vec3 c = cell + vec3(k % 3 - 1, k / 3 % 3 - 1, k / 9 - 1);
    float r = 0.2 + 0.35 * hash(c + 3.1);
    float d = length(p - c - 0.5 - 0.4 * (vec3(hash(c), hash(c + 7.7), hash(c + 5.3)) - 0.5)) / r;
    h += (smoothstep(0.55, 1.0, d) - 1.0) * 0.6 + 0.35 * exp(-pow((d - 1.0) / 0.16, 2.0));
  }
  return h;
}
float height(vec3 n) { return craters(n * 3.2 + 9.0) + 0.45 * craters(n * 7.5 + 30.0); }
void main() {
  vec2 ndc = gl_FragCoord.xy / size * 2.0 - 1.0;
  vec3 ray = normalize(vec3(ndc.x * size.x / size.y, ndc.y, -${FOCAL}));
  float along = dot(ray, center);
  float miss = length(ray * along - center) / radius;
  float cover = clamp((1.0 - miss) / fwidth(miss) + 0.5, 0.0, 1.0);
  if (cover <= 0.0) discard;
  vec3 n = normalize(ray * (along - radius * sqrt(max(1.0 - miss * miss, 0.0))) - center);
  vec3 toSun = normalize(sun - n * dot(sun, n) + 1e-4);
  float slope = height(n) - height(normalize(n + toSun * 0.035));
  float lit = max(dot(n, sun) + slope * 0.35 * smoothstep(-0.1, 0.2, dot(n, sun)), 0.0);
  float maria = smoothstep(0.42, 0.62, noise(n * 2.1 + 4.0));
  vec3 c = mix(vec3(0.66, 0.64, 0.61), vec3(0.36, 0.36, 0.38), maria) * lit * 1.25 * shade + vec3(0.012, 0.016, 0.026);
  o = vec4(sqrt(c) * cover, cover);
}`;

// Points or a line strip along part of an orbit, hidden where the planet is in front.
const orbitVertex = `#version 300 es
uniform vec3 center, axisA, axisB; uniform float aspect, radius, climb, phase, spread, count, pointSize;
out float vAlpha;
void main() {
  float t = float(gl_VertexID) / count, angle = phase - t * spread;
  float r = max(radius - climb * t, 1.003);
  vec3 p = center + r * (cos(angle) * axisA + sin(angle) * axisB);
  vec3 ray = normalize(p); float along = dot(ray, center);
  bool hidden = length(ray * along - center) < 1.0 && length(p) > along;
  vAlpha = hidden ? 0.0 : (pointSize > 0.0 ? 1.0 : 1.0 - t);
  gl_PointSize = pointSize;
  gl_Position = vec4(p.x * ${FOCAL} / aspect, p.y * ${FOCAL}, 0.0, -p.z);
}`;
const meteorVertex = `#version 300 es
uniform vec2 head, tail; uniform float count, strength, dpr; out float vAlpha;
void main() {
  float t = float(gl_VertexID) / count;
  gl_Position = vec4(mix(head, tail, t), 0.0, 1.0);
  gl_PointSize = dpr * mix(2.6, 1.0, t);
  vAlpha = strength * pow(1.0 - t, 2.0);
}`;
// Constellation lines, which light up near the pointer.
const lineVertex = `#version 300 es
layout(location=0) in vec3 dir;
uniform mat3 sky; uniform float aspect; uniform vec2 pointer; out float vAlpha;
void main() {
  vec3 p = sky * dir;
  gl_Position = vec4(p.x * ${FOCAL} / aspect, p.y * ${FOCAL}, 0.0, -p.z);
  vec2 away = (gl_Position.xy / gl_Position.w - pointer) * vec2(aspect, 1.0);
  vAlpha = 0.1 + 0.75 * exp(-dot(away, away) / 0.16);
}`;
const flatFragment = `#version 300 es
precision highp float; uniform vec4 color; in float vAlpha; out vec4 o;
void main() { float a = color.a * vAlpha; o = vec4(color.rgb * a, a); }`;

const craftVertex = `#version 300 es
layout(location=0) in vec3 pos; layout(location=1) in vec3 normal; layout(location=2) in vec3 color;
uniform mat3 basis; uniform vec3 at; uniform float aspect, scale;
out vec3 vNormal, vColor, vPos;
void main() {
  vec3 p = at + basis * pos * scale;
  vNormal = basis * normal; vColor = color; vPos = p;
  gl_Position = vec4(p.x * ${FOCAL} / aspect, p.y * ${FOCAL}, (-p.z * 1.02 - 0.202), -p.z);
}`;
const craftFragment = `#version 300 es
precision highp float;
uniform vec3 sun; uniform float alpha, sunlight; in vec3 vNormal, vColor, vPos; out vec4 o;
void main() {
  vec3 n = normalize(vNormal);
  float glint = pow(max(dot(reflect(-sun, n), normalize(-vPos)), 0.0), 14.0);
  vec3 c = vColor * (0.3 + 1.25 * max(dot(n, sun), 0.0) * sunlight) + vec3(1.0, 0.9, 0.72) * glint * sunlight;
  o = vec4(min(c, 1.0) * alpha, alpha);
}`;

// ---- geometry ----
// Deterministic random numbers, so the sky is the same on every visit.
function random(seed) {
  return () => {
    seed = (seed + 0x6d2b79f5) | 0;
    let t = Math.imul(seed ^ (seed >>> 15), 1 | seed);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

function starColor(bv) {
  if (bv < 0.3) return [0.74 + bv * 0.5, 0.84 + bv * 0.35, 1];
  if (bv < 0.8) return [1, 0.97 - (bv - 0.3) * 0.16, 0.94 - (bv - 0.3) * 0.4];
  return [1, 0.87 - (bv - 0.8) * 0.2, 0.7 - (bv - 0.8) * 0.3];
}

function buildStars() {
  const rand = random(270);
  const data = [];
  const add = (dir, bright, bv) => data.push(...dir, bright, ...starColor(bv), rand());
  const gauss = () => Math.sqrt(-2 * Math.log(1 - rand())) * Math.cos(2 * Math.PI * rand());

  for (const [ra, dec, magnitude, bv] of brightStars)
    add(direction((ra * Math.PI) / 12, (dec * Math.PI) / 180), 1.4 * 10 ** (-0.1 * magnitude), bv);

  for (let i = 0; i < 3200; i++) {
    const z = rand() * 2 - 1;
    add(direction(rand() * 2 * Math.PI, Math.asin(z)), 0.34 + 0.62 * rand() ** 3, rand() * 1.5 - 0.2);
  }
  // Faint stars along the galactic plane, thicker toward the galactic centre.
  const pole = GALAXY_POLE, core = GALAXY_CORE, side = cross(pole, core);
  for (let i = 0; i < 11000; i++) {
    const angle = rand() < 0.4 ? gauss() * 0.8 : rand() * 2 * Math.PI;
    const off = gauss() * (0.09 + 0.06 * Math.cos(angle) ** 2);
    add(normalize([0, 1, 2].map((k) => core[k] * Math.cos(angle) + side[k] * Math.sin(angle) + pole[k] * off)),
      0.2 + 0.34 * rand() ** 2, rand() * 1.2);
  }
  return new Float32Array(data);
}

function buildCraft() {
  const data = [];
  const box = ([cx, cy, cz], [sx, sy, sz], color) => {
    for (let axis = 0; axis < 3; axis++) for (const sign of [-1, 1]) {
      const normal = [0, 0, 0]; normal[axis] = sign;
      const u = (axis + 1) % 3, v = (axis + 2) % 3;
      for (const [a, b] of [[-1, -1], [1, -1], [1, 1], [-1, -1], [1, 1], [-1, 1]]) {
        const p = [0, 0, 0]; p[axis] = sign; p[u] = a; p[v] = b;
        data.push(cx + p[0] * sx, cy + p[1] * sy, cz + p[2] * sz, ...normal, ...color);
      }
    }
  };
  const foil = [0.95, 0.68, 0.34], panel = [0.2, 0.34, 0.68], frame = [0.8, 0.82, 0.86];
  box([0, 0, 0], [0.55, 0.6, 0.95], foil);
  box([0, -0.8, 0.2], [0.32, 0.14, 0.32], frame);
  for (const s of [-1, 1]) {
    box([s * 0.85, 0, 0], [0.32, 0.06, 0.06], frame);
    for (const k of [1.75, 3.1]) box([s * k, 0, 0], [0.6, 0.04, 0.8], panel);
  }
  return new Float32Array(data);
}

// ---- WebGL plumbing ----
function program(gl, vertex, fragment) {
  const p = gl.createProgram();
  for (const [type, source] of [[gl.VERTEX_SHADER, vertex], [gl.FRAGMENT_SHADER, fragment]]) {
    const shader = gl.createShader(type);
    gl.shaderSource(shader, source);
    gl.compileShader(shader);
    if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(shader));
    gl.attachShader(p, shader);
  }
  gl.linkProgram(p);
  if (!gl.getProgramParameter(p, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(p));
  const uniforms = {};
  for (let i = 0; i < gl.getProgramParameter(p, gl.ACTIVE_UNIFORMS); i++) {
    const { name } = gl.getActiveUniform(p, i);
    uniforms[name] = gl.getUniformLocation(p, name);
  }
  return { p, u: uniforms };
}

function vertexArray(gl, data, sizes) {
  const vao = gl.createVertexArray();
  gl.bindVertexArray(vao);
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER, data, gl.STATIC_DRAW);
  const stride = sizes.reduce((a, b) => a + b);
  let offset = 0;
  sizes.forEach((size, i) => {
    gl.enableVertexAttribArray(i);
    gl.vertexAttribPointer(i, size, gl.FLOAT, false, stride * 4, offset * 4);
    offset += size;
  });
  return { vao, count: data.length / stride };
}

function bakePlanet(gl) {
  const width = 2048, height = 1024;
  const texture = gl.createTexture();
  gl.bindTexture(gl.TEXTURE_2D, texture);
  gl.texStorage2D(gl.TEXTURE_2D, 1, gl.RGBA8, width, height);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  const framebuffer = gl.createFramebuffer();
  gl.bindFramebuffer(gl.FRAMEBUFFER, framebuffer);
  gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, texture, 0);
  const bake = program(gl, quadVertex, bakeFragment);
  gl.useProgram(bake.p);
  gl.uniform2f(bake.u.size, width, height);
  gl.viewport(0, 0, width, height);
  gl.disable(gl.BLEND);
  gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  gl.bindFramebuffer(gl.FRAMEBUFFER, null);
  gl.deleteFramebuffer(framebuffer);
}

// ---- scene ----
function orbitAxes(inclination, node) {
  // Ring in the XZ plane, tipped by the inclination, then turned about Y by the node.
  const a = [Math.cos(node), 0, Math.sin(node)];
  const flat = [-Math.sin(node), 0, Math.cos(node)];
  return [a, [flat[0] * Math.cos(inclination), Math.sin(inclination), flat[2] * Math.cos(inclination)]];
}

// Whether the pointer is on the scene itself, not on something to read or use.
const onSky = (target) => target instanceof Element &&
  !target.closest("a, button, h1, p, header, footer, article, .steps, .person, .wrap h2");

// Returns { setMoving, launch } or null when WebGL2 is unavailable (the page works without it).
export function startSky(canvas, { planet = false, satellites = [] } = {}) {
  const gl = canvas.getContext("webgl2", { antialias: true, alpha: false, powerPreference: "low-power" });
  if (!gl) return null;

  const stars = program(gl, starVertex, starFragment);
  const galaxy = program(gl, quadVertex, galaxyFragment);
  const starMesh = vertexArray(gl, buildStars(), [3, 1, 3, 1]);
  const meteorProgram = program(gl, meteorVertex, flatFragment);
  const empty = gl.createVertexArray();
  const lines = program(gl, lineVertex, flatFragment);
  const lineMesh = vertexArray(gl, new Float32Array(constellations.flat().flatMap((i) =>
    direction((brightStars[i][0] * Math.PI) / 12, (brightStars[i][1] * Math.PI) / 180))), [3]);
  let globe, orbit, craft, craftMesh, moonProgram;
  if (planet) {
    bakePlanet(gl);
    globe = program(gl, quadVertex, planetFragment);
    orbit = program(gl, orbitVertex, flatFragment);
    moonProgram = program(gl, quadVertex, moonFragment);
    craft = program(gl, craftVertex, craftFragment);
    craftMesh = vertexArray(gl, buildCraft(), [3, 3, 3]);
  }
  for (const s of satellites) {
    s.axes = orbitAxes(s.inclination, s.node);
    s.speed = 1;
  }
  // A freshly launched batch of small satellites, still flying in a line.
  const train = { radius: 1.11, axes: orbitAxes(-0.35, 1.0), phase: 3.4, period: 48 };
  const moon = { radius: 1.75, size: 0.17, axes: orbitAxes(0.3, 0.9), phase: 0.9, period: 150 };

  // How far the visitor has turned the planet, and how fast it is still turning.
  const spin = { turn: 0, pitch: 0, turnSpeed: 0, pitchSpeed: 0 };
  const pulses = [];    // { place, age }, places on the surface that were clicked
  const launches = [];  // { axes, phase, age }, small satellites sent up from there
  let center = null, drag = null, intro = 0;
  let quality = 1, slow = 0;  // the scene is drawn smaller if the device cannot keep up

  let moving = !matchMedia("(prefers-reduced-motion: reduce)").matches;
  let time = 0, last = 0, frame = 0;
  let look = [0, 0];
  const pointer = [0, 0];
  let meteor = null, nextMeteor = 3;

  function drawStars(width, height, dpr, scroll) {
    // Aim the camera near Orion, then let the sky turn about the celestial pole.
    const ra = 1.5 + time * SKY_SPEED + look[0] * 0.03;
    const dec = -0.17 - look[1] * 0.02 - scroll * 0.12;
    const forward = direction(ra, dec);
    const right = normalize(cross(forward, [0, 0, 1]));
    const up = cross(right, forward);
    const sky = [...right, ...up, ...forward.map((x) => -x)];
    gl.useProgram(galaxy.p);
    gl.uniformMatrix3fv(galaxy.u.sky, true, sky);
    gl.uniform2f(galaxy.u.size, width, height);
    gl.uniform3fv(galaxy.u.pole, GALAXY_POLE);
    gl.uniform3fv(galaxy.u.core, GALAXY_CORE);
    gl.bindVertexArray(empty);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    gl.useProgram(stars.p);
    gl.uniformMatrix3fv(stars.u.sky, true, sky);
    gl.uniform1f(stars.u.aspect, width / height);
    gl.uniform1f(stars.u.time, time);
    gl.uniform1f(stars.u.dpr, dpr);
    gl.bindVertexArray(starMesh.vao);
    gl.drawArrays(gl.POINTS, 0, starMesh.count);
    gl.useProgram(lines.p);
    gl.uniformMatrix3fv(lines.u.sky, true, sky);
    gl.uniform1f(lines.u.aspect, width / height);
    gl.uniform2f(lines.u.pointer, pointer[0], -pointer[1]);
    gl.uniform4f(lines.u.color, 0.62, 0.77, 1, 0.7);
    gl.bindVertexArray(lineMesh.vao);
    gl.drawArrays(gl.LINES, 0, lineMesh.count);
  }

  function drawMeteor(dpr) {
    if (!meteor && time > nextMeteor) {
      const angle = -0.35 - Math.random() * 0.5, sign = Math.random() < 0.5 ? -1 : 1;
      meteor = { start: time, x: -sign * Math.random() * 0.8, y: 0.45 + Math.random() * 0.5,
        dx: Math.cos(angle) * sign, dy: Math.sin(angle) };
    }
    if (!meteor) return;
    const age = (time - meteor.start) / 0.9;
    if (age > 1) { meteor = null; nextMeteor = time + 5 + Math.random() * 9; return; }
    const reach = age * 0.7, trail = Math.min(reach, 0.3);
    gl.useProgram(meteorProgram.p);
    gl.uniform2f(meteorProgram.u.head, meteor.x + meteor.dx * reach, meteor.y + meteor.dy * reach);
    gl.uniform2f(meteorProgram.u.tail, meteor.x + meteor.dx * (reach - trail), meteor.y + meteor.dy * (reach - trail));
    gl.uniform1f(meteorProgram.u.count, 320);
    gl.uniform1f(meteorProgram.u.strength, Math.sin(Math.PI * age));
    gl.uniform1f(meteorProgram.u.dpr, dpr);
    gl.uniform4f(meteorProgram.u.color, 0.85, 0.93, 1, 0.5);
    gl.bindVertexArray(empty);
    gl.drawArrays(gl.POINTS, 0, 320);
  }

  // Beside the headline first, then small and out of the way, and at the end of the
  // page a horizon that rises behind the footer.
  function placePlanet(aspect, scroll) {
    const ease = (x) => { const t = Math.min(1, Math.max(0, x)); return t * t * (3 - 2 * t); };
    const blend = (a, b, t) => a.map((x, k) => x + (b[k] - x) * t);
    const left = (document.documentElement.scrollHeight - scrollY) / innerHeight - 1;
    const arrive = (1 - intro) ** 3;
    const wide = aspect > 1.1;
    const end = ease(1 - left / 0.9);
    let spot;
    if (wide) {
      spot = [0.5, -0.04 - arrive * 0.5, Math.min(0.66, aspect * 0.4) * (1 - arrive * 0.35)];
      spot = blend(blend(spot, [0.9, 0.5, 0.3], ease(scroll / 1.1)), [0.25, -1.72, 1.2], end);
    } else {
      spot = [0.12, -0.4 - arrive * 0.4 + scroll * 1.9, Math.min(0.46, aspect * 0.78)];
      if (scroll > 1.2) spot = [0.1, -3.2 + 1.35 * end, 1.2];
    }
    const [x, y, size] = spot, distance = FOCAL / size;
    return [(x * aspect * distance) / FOCAL, (y * distance) / FOCAL, -distance];
  }

  // The point of the planet under a place on the screen, as a direction from its centre.
  function planetAt(clientX, clientY) {
    if (!center) return null;
    const ray = normalize([((clientX / innerWidth) * 2 - 1) * (innerWidth / innerHeight), 1 - (clientY / innerHeight) * 2, -FOCAL]);
    const along = dot(ray, center);
    const miss = Math.hypot(...ray.map((x, k) => x * along - center[k]));
    if (miss >= 1) return null;
    const range = along - Math.sqrt(1 - miss * miss);
    return ray.map((x, k) => x * range - center[k]);
  }
  // The same as surface() in the planet's shader: where on the turning planet that is.
  function placeOn([x, y, z]) {
    const cp = Math.cos(spin.pitch), sp = Math.sin(spin.pitch), ct = Math.cos(0.41), st = Math.sin(0.41);
    const y1 = y * cp + z * sp, z1 = z * cp - y * sp;
    const x2 = ct * x + st * y1, y2 = -st * x + ct * y1;
    const lon = Math.atan2(z1, x2) + (time / 260 + spin.turn) * 2 * Math.PI, flat = Math.hypot(x2, z1);
    return [flat * Math.cos(lon), y2, flat * Math.sin(lon)];
  }
  function launch(from = normalize([-0.35, 0.25, 0.9])) {
    if (!moving || !planet) return;
    pulses.unshift({ place: placeOn(from), age: 0 });
    pulses.length = Math.min(pulses.length, 4);
    const angle = Math.random() * 2 * Math.PI;
    const side = normalize(cross(from, Math.abs(from[1]) < 0.9 ? [0, 1, 0] : [1, 0, 0])), up = cross(side, from);
    launches.push({ axes: [from, side.map((x, k) => x * Math.cos(angle) + up[k] * Math.sin(angle))], phase: 0, age: 0 });
    if (launches.length > 12) launches.shift();
  }

  function drawMoon(width, height, aspect, dpr) {
    const [a, b] = moon.axes;
    const out = a.map((x, k) => x * Math.cos(moon.phase) + b[k] * Math.sin(moon.phase));
    const at = center.map((c, k) => c + moon.radius * out[k]);
    if (at[2] > -0.6) return;
    const toSun = dot(out, SUN) * moon.radius, offAxis = Math.sqrt(Math.max(0, moon.radius ** 2 - toSun ** 2));
    // Only the square around it, since the shader is too slow for the whole screen.
    const x = ((at[0] * FOCAL) / aspect / -at[2] + 1) * 0.5 * width, y = ((at[1] * FOCAL) / -at[2] + 1) * 0.5 * height;
    const reach = ((moon.size * FOCAL) / -at[2]) * height * 0.65 + 3 * dpr;
    gl.enable(gl.SCISSOR_TEST);
    gl.scissor(Math.floor(x - reach), Math.floor(y - reach), Math.ceil(reach * 2), Math.ceil(reach * 2));
    gl.useProgram(moonProgram.p);
    gl.uniform2f(moonProgram.u.size, width, height);
    gl.uniform3fv(moonProgram.u.center, at);
    gl.uniform3fv(moonProgram.u.sun, SUN);
    gl.uniform1f(moonProgram.u.radius, moon.size);
    gl.uniform1f(moonProgram.u.shade, toSun > 0 ? 1 : Math.min(1, Math.max(0.08, (offAxis - 0.9) / 0.25)));
    gl.bindVertexArray(empty);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    gl.disable(gl.SCISSOR_TEST);
  }

  function drawOrbit(center, aspect, s, phase, { spread, count, pointSize, color, mode, climb = 0 }) {
    const { p, u } = orbit;
    gl.useProgram(p);
    gl.uniform3fv(u.center, center);
    gl.uniform3fv(u.axisA, s.axes[0]);
    gl.uniform3fv(u.axisB, s.axes[1]);
    gl.uniform1f(u.aspect, aspect);
    gl.uniform1f(u.radius, s.radius);
    gl.uniform1f(u.climb, climb);
    gl.uniform1f(u.phase, phase);
    gl.uniform1f(u.spread, spread);
    gl.uniform1f(u.count, count);
    gl.uniform1f(u.pointSize, pointSize);
    gl.uniform4fv(u.color, color);
    gl.bindVertexArray(empty);
    gl.drawArrays(mode, 0, count);
  }

  function drawSatellite(s, center, aspect, width, height, dpr, named) {
    const [a, b] = s.axes;
    const out = a.map((x, k) => x * Math.cos(s.phase) + b[k] * Math.sin(s.phase));
    const along = a.map((x, k) => -x * Math.sin(s.phase) + b[k] * Math.cos(s.phase));
    const at = center.map((c, k) => c + s.radius * out[k]);

    // How far the line of sight passes from the planet's centre, when the planet is nearer.
    const range = Math.hypot(...at), ray = at.map((x) => x / range), reach = dot(ray, center);
    const miss = Math.hypot(...center.map((c, k) => ray[k] * reach - c));
    const visible = range < reach ? 1 : Math.min(1, Math.max(0, (miss - 1) / 0.04));

    // Planet's shadow.
    const toSun = dot(out, SUN) * s.radius;
    const offAxis = Math.sqrt(Math.max(0, s.radius ** 2 - toSun ** 2));
    const sunlight = toSun > 0 ? 1 : Math.min(1, Math.max(0.12, (offAxis - 0.95) / 0.1));

    drawOrbit(center, aspect, s, s.phase, {
      spread: 1.5, count: 90, pointSize: 0, color: [1, 0.78, 0.5, 0.5], mode: gl.LINE_STRIP });

    if (visible > 0) {
      const { p, u } = craft;
      gl.enable(gl.DEPTH_TEST);
      gl.useProgram(p);
      gl.uniformMatrix3fv(u.basis, false, [...cross(out, along), ...out, ...along]);
      gl.uniform3fv(u.at, at);
      gl.uniform1f(u.aspect, aspect);
      // A constant size on screen: these are links, not a scale model.
      gl.uniform1f(u.scale, ((6.5 * dpr * 2) / height / FOCAL) * -at[2]);
      gl.uniform3fv(u.sun, SUN);
      gl.uniform1f(u.alpha, visible);
      gl.uniform1f(u.sunlight, sunlight);
      gl.bindVertexArray(craftMesh.vao);
      gl.drawArrays(gl.TRIANGLES, 0, craftMesh.count);
      gl.disable(gl.DEPTH_TEST);
    }
    const x = ((at[0] * FOCAL) / aspect / -at[2] + 1) * 0.5 * (width / dpr);
    const y = (1 - (at[1] * FOCAL) / -at[2]) * 0.5 * (height / dpr);
    s.label.style.transform = `translate(${x.toFixed(1)}px, ${y.toFixed(1)}px)`;
    // Text sits to the right, clear of the headline, unless that would run off the screen.
    s.label.classList.toggle("flip", x + s.label.offsetWidth > width / dpr);
    s.label.style.opacity = visible * named;
    s.label.style.visibility = visible * named > 0.3 ? "visible" : "hidden";
  }

  function draw(now) {
    frame = 0;
    const took = now - last;
    if (moving && took < 500) slow = Math.max(0, slow + (took > 40 ? 1 : -0.5));  // some screens show only 30 frames a second
    if (slow > 25 && quality > 0.65) { quality -= 0.2; slow = 0; }
    const step = moving ? Math.min(took / 1000, 0.1) : 0;
    intro = moving ? Math.min(1, intro + step / 2.6) : 1;
    last = now;
    time += step;

    // At most about 4 million pixels, which looks the same and keeps large screens smooth.
    const dpr = Math.min(devicePixelRatio || 1, 2, Math.sqrt(4e6 / (canvas.clientWidth * canvas.clientHeight))) * quality;
    const width = Math.round(canvas.clientWidth * dpr), height = Math.round(canvas.clientHeight * dpr);
    if (canvas.width !== width || canvas.height !== height) { canvas.width = width; canvas.height = height; }
    const aspect = width / height, scroll = scrollY / innerHeight;
    if (moving) look = look.map((x, k) => x + (pointer[k] - x) * Math.min(1, step * 2.5));

    gl.viewport(0, 0, width, height);
    gl.clearColor(0.0235, 0.0353, 0.0667, 1);
    gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
    gl.enable(gl.BLEND);
    gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
    drawStars(width, height, dpr, scroll);
    if (moving) drawMeteor(dpr);

    if (planet) {
      center = placePlanet(aspect, scroll);
      if (!drag) {
        spin.turn += spin.turnSpeed * step;
        spin.pitch += spin.pitchSpeed * step;
        const slowing = Math.exp(-step * 1.3);
        spin.turnSpeed *= slowing;
        spin.pitchSpeed *= slowing;
        spin.pitch *= Math.exp(-step * 0.12);  // drifts back upright
      }
      spin.pitch = Math.min(1.1, Math.max(-1.1, spin.pitch));
      for (const pulse of pulses) pulse.age += step;
      while (pulses.length && pulses.at(-1).age > 2.6) pulses.pop();

      moon.phase += (step * 2 * Math.PI) / moon.period;
      const moonInFront = moon.axes[0][2] * Math.cos(moon.phase) + moon.axes[1][2] * Math.sin(moon.phase) > 0;
      if (!moonInFront) drawMoon(width, height, aspect, dpr);

      const turn = spin.turn - 0.22 * (1 - intro) ** 3;
      gl.useProgram(globe.p);
      gl.uniform2f(globe.u.size, width, height);
      gl.uniform3fv(globe.u.center, center);
      gl.uniform3fv(globe.u.sun, SUN);
      gl.uniform1f(globe.u.spin, time / 260 + turn);
      gl.uniform1f(globe.u.drift, time / 215 + turn);
      gl.uniform1f(globe.u.pitch, spin.pitch);
      gl.uniform1f(globe.u.time, time);
      gl.uniform4fv(globe.u["pulses[0]"], [0, 1, 2, 3].flatMap((i) => (pulses[i] ? [...pulses[i].place, pulses[i].age] : [0, 0, 0, -1])));
      gl.bindVertexArray(empty);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);

      for (const s of launches) {
        s.age += step;
        const climbed = 1 - (1 - Math.min(1, s.age / 5)) ** 2;
        s.radius = 1 + 0.2 * climbed;
        s.phase += step * (0.25 + 0.2 * climbed);
        const spread = Math.min(s.phase, 1.1), fresh = Math.max(0.25, 1 - s.age / 14);
        drawOrbit(center, aspect, s, s.phase, {
          spread, count: 80, pointSize: 0, climb: 0.2 * climbed * Math.max(0, 1 - s.age / 7), color: [1, 0.72, 0.4, fresh], mode: gl.LINE_STRIP });
        drawOrbit(center, aspect, s, s.phase, {
          spread: 0, count: 1, pointSize: (2.4 + 2.6 * fresh) * dpr, color: [1, 0.95, 0.85, 1], mode: gl.POINTS });
      }

      train.phase += (step * 2 * Math.PI) / train.period;
      drawOrbit(center, aspect, train, train.phase, {
        spread: 0.62, count: 24, pointSize: 1.7 * dpr, color: [1, 0.95, 0.86, 0.95], mode: gl.POINTS });
      for (const s of satellites) {
        // Hold a satellite still while it is being pointed at, so it can be clicked.
        s.speed += ((s.label.matches(":hover") ? 0 : 1) - s.speed) * Math.min(1, step * 9);
        s.phase += (step * s.speed * 2 * Math.PI) / s.period;
        drawSatellite(s, center, aspect, width, height, dpr, Math.min(1, Math.max(0, 1.4 - scroll * 3)) * intro);
      }
      if (moonInFront) drawMoon(width, height, aspect, dpr);
    }
    if (moving) schedule();
  }
  function schedule() { if (!frame) frame = requestAnimationFrame(draw); }

  addEventListener("pointermove", (e) => {
    pointer[0] = (e.clientX / innerWidth) * 2 - 1;
    pointer[1] = (e.clientY / innerHeight) * 2 - 1;
    if (!planet) return;
    if (drag?.id !== e.pointerId) {
      document.body.classList.toggle("over-planet", onSky(e.target) && !!planetAt(e.clientX, e.clientY));
      return;
    }
    // One planet's radius of movement turns it by one radian.
    const reach = (FOCAL / -center[2]) * innerHeight * 0.5, wait = Math.max(8, e.timeStamp - drag.time) / 1000;
    const turn = (e.clientX - drag.x) / reach / (2 * Math.PI), pitch = (e.clientY - drag.y) / reach;
    drag.moved += Math.hypot(e.clientX - drag.x, e.clientY - drag.y);
    Object.assign(drag, { x: e.clientX, y: e.clientY, time: e.timeStamp });
    spin.turn += turn;
    spin.pitch += pitch;
    spin.turnSpeed = spin.turnSpeed * 0.6 + (turn / wait) * 0.4;
    spin.pitchSpeed = spin.pitchSpeed * 0.6 + (pitch / wait) * 0.4;
    schedule();
  }, { passive: true });

  if (planet) {
    addEventListener("pointerdown", (e) => {
      if (e.button !== 0 || !e.isPrimary || !onSky(e.target)) return;
      const from = planetAt(e.clientX, e.clientY);
      if (!from) {
        if (moving) meteor = { start: time, x: (e.clientX / innerWidth) * 2 - 1, y: 1 - (e.clientY / innerHeight) * 2,
          dx: Math.random() < 0.5 ? 0.85 : -0.85, dy: -0.5 };
        return;
      }
      drag = { id: e.pointerId, from, x: e.clientX, y: e.clientY, time: e.timeStamp, moved: 0 };
      spin.turnSpeed = spin.pitchSpeed = 0;
      document.body.classList.add("spinning");
    });
    const release = (e) => {
      if (drag?.id !== e.pointerId) return;
      if (e.type === "pointerup" && drag.moved < 6) launch(drag.from);
      if (e.timeStamp - drag.time > 80) spin.turnSpeed = spin.pitchSpeed = 0;  // held still before letting go
      drag = null;
      document.body.classList.remove("spinning");
    };
    addEventListener("pointerup", release);
    addEventListener("pointercancel", release);  // a touch that turned into scrolling
  }
  addEventListener("scroll", schedule, { passive: true });
  addEventListener("resize", schedule);
  // Losing the GPU (sleep, driver reset) would leave a black page.
  canvas.addEventListener("webglcontextlost", () => {
    cancelAnimationFrame(frame);
    canvas.hidden = true;
    satellites.forEach((s) => s.label.remove());
  });
  schedule();

  return { setMoving(value) { moving = value; last = performance.now(); schedule(); }, launch: () => launch() };
}
