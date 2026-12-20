// The moving sky: stars, a planet, satellites and meteors, drawn with WebGL2.
// Camera sits at the origin looking down -Z. The planet is a unit sphere.
import { brightStars } from "/stars.js";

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
uniform vec2 size; uniform vec3 center, sun; uniform float spin, drift; uniform sampler2D map;
out vec4 o;
const float TILT = 0.41;
vec2 surface(vec3 n, float turn) {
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
  float cloud = texture(map, surface(n, drift)).g;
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
  float shine = pow(max(dot(reflect(-sun, n), -ray), 0.0), 42.0) * (1.0 - land) * (1.0 - ice) * (1.0 - cloud);
  vec3 color = mix(albedo * light + vec3(1.0, 0.82, 0.6) * shine * 0.6, vec3(0.95, 0.96, 1.0) * light, cloud * 0.88) * day;
  // Sunset band along the terminator, then city lights on the night side.
  color *= mix(vec3(1.0, 0.55, 0.34), vec3(1.0), smoothstep(0.0, 0.3, incidence));
  color += vec3(1.0, 0.66, 0.3) * ground.b * land * (1.0 - ice) * (1.0 - cloud * 0.8) * (1.0 - smoothstep(-0.16, 0.02, incidence)) * 1.8;
  float rim = pow(1.0 - max(dot(n, -ray), 0.0), 3.2);
  color += air * rim * smoothstep(-0.2, 0.45, incidence) * 0.85 + vec3(0.0006, 0.0012, 0.003);

  color = pow(color / (1.0 + color * 0.22), vec3(1.0 / 2.0));
  o = vec4(mix(halo, color, cover), cover);
}`;

// Points or a line strip along part of an orbit, hidden where the planet is in front.
const orbitVertex = `#version 300 es
uniform vec3 center, axisA, axisB; uniform float aspect, radius, phase, spread, count, pointSize;
out float vAlpha;
void main() {
  float t = float(gl_VertexID) / count, angle = phase - t * spread;
  vec3 p = center + radius * (cos(angle) * axisA + sin(angle) * axisB);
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

// Returns { setMoving } or null when WebGL2 is unavailable (the page works without it).
export function startSky(canvas, { planet = false, satellites = [] } = {}) {
  const gl = canvas.getContext("webgl2", { antialias: true, alpha: false, powerPreference: "low-power" });
  if (!gl) return null;

  const stars = program(gl, starVertex, starFragment);
  const galaxy = program(gl, quadVertex, galaxyFragment);
  const starMesh = vertexArray(gl, buildStars(), [3, 1, 3, 1]);
  const meteorProgram = program(gl, meteorVertex, flatFragment);
  const empty = gl.createVertexArray();
  let globe, orbit, craft, craftMesh;
  if (planet) {
    bakePlanet(gl);
    globe = program(gl, quadVertex, planetFragment);
    orbit = program(gl, orbitVertex, flatFragment);
    craft = program(gl, craftVertex, craftFragment);
    craftMesh = vertexArray(gl, buildCraft(), [3, 3, 3]);
  }
  for (const s of satellites) {
    s.axes = orbitAxes(s.inclination, s.node);
    s.speed = 1;
  }
  // A freshly launched batch of small satellites, still flying in a line.
  const train = { radius: 1.11, axes: orbitAxes(-0.35, 1.0), phase: 3.4, period: 48 };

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

  function placePlanet(aspect, scroll) {
    const wide = aspect > 1.1;
    const size = wide ? Math.min(0.64, aspect * 0.4) : Math.min(0.46, aspect * 0.72);
    const x = wide ? 0.42 : 0.2;
    const y = wide ? -0.1 + Math.min(scroll, 2) * 0.12 : -0.42 + scroll * 1.9;
    const distance = FOCAL / size;
    return [(x * aspect * distance) / FOCAL, (y * distance) / FOCAL, -distance];
  }

  function drawOrbit(center, aspect, s, phase, { spread, count, pointSize, color, mode }) {
    const { p, u } = orbit;
    gl.useProgram(p);
    gl.uniform3fv(u.center, center);
    gl.uniform3fv(u.axisA, s.axes[0]);
    gl.uniform3fv(u.axisB, s.axes[1]);
    gl.uniform1f(u.aspect, aspect);
    gl.uniform1f(u.radius, s.radius);
    gl.uniform1f(u.phase, phase);
    gl.uniform1f(u.spread, spread);
    gl.uniform1f(u.count, count);
    gl.uniform1f(u.pointSize, pointSize);
    gl.uniform4fv(u.color, color);
    gl.bindVertexArray(empty);
    gl.drawArrays(mode, 0, count);
  }

  function drawSatellite(s, center, aspect, width, height, dpr) {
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
    // Text sits on the side away from the planet, unless that would run off the screen.
    const planetX = ((center[0] * FOCAL) / aspect / -center[2] + 1) * 0.5 * (width / dpr);
    const room = s.label.offsetWidth;
    s.label.classList.toggle("flip", (x < planetX && x > room) || x + room > width / dpr);
    s.label.style.opacity = visible;
    s.label.style.visibility = visible > 0.3 ? "visible" : "hidden";
  }

  function draw(now) {
    frame = 0;
    const step = moving ? Math.min((now - last) / 1000, 0.1) : 0;
    last = now;
    time += step;

    const dpr = Math.min(devicePixelRatio || 1, 2);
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
      const center = placePlanet(aspect, scroll);
      gl.useProgram(globe.p);
      gl.uniform2f(globe.u.size, width, height);
      gl.uniform3fv(globe.u.center, center);
      gl.uniform3fv(globe.u.sun, SUN);
      gl.uniform1f(globe.u.spin, time / 260);
      gl.uniform1f(globe.u.drift, time / 215);
      gl.bindVertexArray(empty);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);

      train.phase += (step * 2 * Math.PI) / train.period;
      drawOrbit(center, aspect, train, train.phase, {
        spread: 0.62, count: 24, pointSize: 1.7 * dpr, color: [1, 0.95, 0.86, 0.95], mode: gl.POINTS });
      for (const s of satellites) {
        // Hold a satellite still while it is being pointed at, so it can be clicked.
        s.speed += ((s.label.matches(":hover") ? 0 : 1) - s.speed) * Math.min(1, step * 9);
        s.phase += (step * s.speed * 2 * Math.PI) / s.period;
        drawSatellite(s, center, aspect, width, height, dpr);
      }
    }
    if (moving) schedule();
  }
  function schedule() { if (!frame) frame = requestAnimationFrame(draw); }

  addEventListener("pointermove", (e) => {
    pointer[0] = (e.clientX / innerWidth) * 2 - 1;
    pointer[1] = (e.clientY / innerHeight) * 2 - 1;
  }, { passive: true });
  addEventListener("scroll", schedule, { passive: true });
  addEventListener("resize", schedule);
  // Losing the GPU (sleep, driver reset) would leave a black page.
  canvas.addEventListener("webglcontextlost", () => {
    cancelAnimationFrame(frame);
    canvas.hidden = true;
    satellites.forEach((s) => s.label.remove());
  });
  schedule();

  return { setMoving(value) { moving = value; last = performance.now(); schedule(); } };
}
