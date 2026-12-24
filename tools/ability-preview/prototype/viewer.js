// Prototype M2 effect renderer (WebGL2). Draws the files export_scene.py writes.
// Throwaway: it exists to show which M2 features a preview needs and how they look.
'use strict';

// ---------------------------------------------------------------- math (column-major)
const mul = (a, b) => {
  const o = new Float32Array(16);
  for (let c = 0; c < 4; c++) for (let r = 0; r < 4; r++)
    o[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
  return o;
};
const sub = (a, b) => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
const len = a => Math.hypot(a[0], a[1], a[2]);
const norm = a => { const l = len(a) || 1; return [a[0] / l, a[1] / l, a[2] / l]; };
const point = (m, p) => [0, 1, 2].map(r => m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r]);
const dir = (m, p) => [0, 1, 2].map(r => m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2]);
const trs = (t, q, s) => {
  const [x, y, z, w] = q;
  return new Float32Array([
    (1 - 2 * (y * y + z * z)) * s[0], 2 * (x * y + z * w) * s[0], 2 * (x * z - y * w) * s[0], 0,
    2 * (x * y - z * w) * s[1], (1 - 2 * (x * x + z * z)) * s[1], 2 * (y * z + x * w) * s[1], 0,
    2 * (x * z + y * w) * s[2], 2 * (y * z - x * w) * s[2], (1 - 2 * (x * x + y * y)) * s[2], 0,
    t[0], t[1], t[2], 1]);
};
const quatMul = (a, b) => [
  a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
  a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
  a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
  a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]];
const axisQuat = (x, y, z, a) => { const s = Math.sin(a / 2); return [x * s, y * s, z * s, Math.cos(a / 2)]; };
const nlerp = (a, b, f) => {
  const d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3] < 0 ? -1 : 1;
  const q = a.map((v, i) => v * (1 - f) + b[i] * f * d), l = Math.hypot(...q) || 1;
  return q.map(v => v / l);
};
const lerp = (a, b, f) => a.map((v, i) => v + (b[i] - v) * f);
function rng(seed) {
  return () => { seed = seed + 0x6D2B79F5 | 0; let t = Math.imul(seed ^ seed >>> 15, 1 | seed);
    t = t + Math.imul(t ^ t >>> 7, 61 | t) ^ t; return ((t ^ t >>> 14) >>> 0) / 4294967296; };
}

// ---------------------------------------------------------------- tracks
// clock: {seq: sequence index, t: ms in it, g: ms for global loops, loops}
function sample(track, clock, width, fallback) {
  if (!track) return fallback;
  const global = track.g >= 0, key = track.s[global ? 0 : clock.seq];
  if (!key) return fallback;
  const [times, v] = key, n = times.length;
  const loop = global ? clock.loops[track.g] : 0;
  const t = global ? (loop ? (clock.g % loop + loop) % loop : 0) : clock.t;
  const hermite = track.i >= 2 ? 3 : 1; // 2/3 store value + tangents; values only here
  let i = 0;
  if (n > 1) { let lo = 0, hi = n - 1; while (lo < hi) { const m = lo + hi + 1 >> 1; if (times[m] <= t) lo = m; else hi = m - 1; } i = lo; }
  const at = k => v.slice(k * width * hermite, k * width * hermite + width);
  if (i >= n - 1 || !track.i || t <= times[i]) return at(i);
  const f = (t - times[i]) / (times[i + 1] - times[i]);
  return width === 4 ? nlerp(at(i), at(i + 1), f) : lerp(at(i), at(i + 1), f);
}
function curve([times, v], x, width, fallback) {
  if (!times.length) return fallback;
  let i = 0; while (i < times.length - 1 && times[i + 1] <= x) i++;
  const at = k => v.slice(k * width, k * width + width);
  if (i === times.length - 1 || x <= times[i]) return at(i);
  return lerp(at(i), at(i + 1), (x - times[i]) / (times[i + 1] - times[i]));
}

// ---------------------------------------------------------------- GL
let gl, meshProg, partProg, flatProg, white, W, H;
const COMBINERS = ['opaque', 'mod', 'mod_mod', 'mod_mod2x', 'mod_mod2xna', 'mod_add', 'mod_addna', 'opaque_mod',
  'opaque_mod2x', 'opaque_mod2xna', 'opaque_add', 'opaque_addna', 'opaque_mod2xna_alpha', 'opaque_addalpha', 'opaque_addalpha_alpha'];
const MESH_VS = `#version 300 es
precision highp float; precision highp sampler2D;
layout(location=0) in vec3 aPos; layout(location=1) in vec4 aW; layout(location=2) in uvec4 aB;
layout(location=3) in vec3 aN; layout(location=4) in vec4 aUV;
uniform sampler2D uBones; uniform mat4 uRoot, uView, uProj; uniform mat3x2 uX0, uX1, uX2; uniform ivec3 uSet; uniform int uEdge;
out vec2 vA, vB, vC; out vec3 vN; out float vEdge;
mat4 bone(uint b){int y=int(b);return mat4(texelFetch(uBones,ivec2(0,y),0),texelFetch(uBones,ivec2(1,y),0),texelFetch(uBones,ivec2(2,y),0),texelFetch(uBones,ivec2(3,y),0));}
void main(){
  mat4 m=bone(aB.x)*aW.x+bone(aB.y)*aW.y+bone(aB.z)*aW.z+bone(aB.w)*aW.w;
  mat4 mv=uView*uRoot*m; vec4 p=mv*vec4(aPos,1.); vec3 n=normalize(mat3(mv)*aN);
  gl_Position=uProj*p; vN=mat3(uRoot*m)*aN;
  vec3 r=reflect(normalize(p.xyz),n); r.z+=1.; vec2 env=.5*normalize(r).xy+.5;
  vec2 s0=uSet.x==0?aUV.xy:uSet.x==1?aUV.zw:env, s1=uSet.y==0?aUV.xy:uSet.y==1?aUV.zw:env;
  vA=uX0*vec3(s0,1.); vB=uX1*vec3(s1,1.); vC=uX2*vec3(uSet.z==0?aUV.xy:uSet.z==1?aUV.zw:env,1.);
  float d=abs(dot(normalize(p.xyz),n)); vEdge=uEdge==1?clamp(2.7*d*d-.4,0.,1.):1.;
}`;
const MESH_FS = `#version 300 es
precision highp float; in vec2 vA,vB,vC; in vec3 vN; in float vEdge; out vec4 o;
uniform sampler2D uT0,uT1,uT2; uniform vec4 uColor; uniform int uComb,uBlend; uniform bool uLit;
void main(){
  vec4 a=texture(uT0,vA), b=texture(uT1,vB); vec3 c=uColor.rgb; vec3 add=vec3(0); vec4 r;
  if(uLit){float d=dot(normalize(vN),normalize(vec3(-.6,.3,.75)));c*=.22+.5*max(d,0.)+.08*max(-d,0.);}
  if(uComb==0) r=vec4(a.rgb,1); else if(uComb==1) r=a;
  else if(uComb==2) r=a*b; else if(uComb==3) r=vec4(a.rgb*b.rgb*2.,a.a*b.a*2.);
  else if(uComb==4) r=vec4(a.rgb*b.rgb*2.,a.a);
  else if(uComb==5){r=vec4(a.rgb,a.a+b.a);add=b.rgb;} else if(uComb==6){r=a;add=b.rgb;}
  else if(uComb==7) r=vec4(a.rgb*b.rgb,1); else if(uComb==8||uComb==9) r=vec4(a.rgb*b.rgb*2.,1);
  else if(uComb==10||uComb==11){r=vec4(a.rgb,1);add=b.rgb;}
  else if(uComb==12) r=vec4(mix(a.rgb*b.rgb*2.,a.rgb,a.a),1); else if(uComb==14){r=vec4(a.rgb,1);add=b.rgb*b.a*(1.-a.a);} else {r=vec4(a.rgb,1);add=b.rgb*b.a;}
  vec4 m=texture(uT2,vC); r*=m; add*=m.rgb;
  float f=uColor.a*vEdge; float al=clamp(r.a,0.,1.)*f;
  if(uBlend==1&&r.a*uColor.a<.5) discard; if(uBlend>1&&al<.002&&uBlend!=3) discard;
  vec3 rgb=r.rgb*c+add; if(uBlend==3||uBlend==7) rgb*=f; if(uBlend==5) rgb=mix(vec3(1),rgb,f); if(uBlend==6) rgb=mix(vec3(.5),rgb,f);
  o=vec4(rgb,uBlend<2?1.:al);
}`;
const PART_VS = `#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec4 aUV0; layout(location=2) in vec2 aUV2; layout(location=3) in vec4 aC;
uniform mat4 uView,uProj; out vec4 vUV; out vec2 vUV2; out vec4 vC; void main(){gl_Position=uProj*uView*vec4(aPos,1);vUV=aUV0;vUV2=aUV2;vC=aC;}`;
const PART_FS = `#version 300 es
precision highp float; in vec4 vUV; in vec2 vUV2; in vec4 vC; out vec4 o; uniform sampler2D uT0,uT1,uT2; uniform int uMode,uBlend;
void main(){vec4 a=texture(uT0,vUV.xy);vec4 r=a; if(uMode>0){vec4 b=texture(uT1,vUV.zw),c=texture(uT2,vUV2); r=vec4(a.rgb*b.rgb,a.a*b.a*c.a); if(uMode==2) r.rgb*=c.rgb;}
 r.rgb*=vC.rgb; if(uBlend==3||uBlend==7) r.rgb*=vC.a; r.a*=vC.a; if(uBlend==1&&r.a<.5) discard; o=r;}`;
const FLAT_VS = `#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aN; uniform mat4 uView,uProj; out vec3 vP,vN; void main(){vP=aPos;vN=aN;gl_Position=uProj*uView*vec4(aPos,1);}`;
const FLAT_FS = `#version 300 es
precision highp float; in vec3 vP,vN; out vec4 o; uniform vec3 uCol; uniform bool uGrid; uniform sampler2D uMap; uniform vec4 uArea;
float line(float x,float w){float f=fwidth(x);float d=abs(fract(x-.5)-.5);return (1.-smoothstep(w,w+1.5*f,d))*clamp(1.-f*2.,0.,1.);}
void main(){vec3 c=uCol; if(uGrid){vec2 g=abs(vN.z)>.5?vP.xy:abs(vN.x)>.5?vP.yz:vP.xz; float r=length(vP.xy-vec2(16,0));
 c*=1.+.18*max(line(g.x/5.,.01),line(g.y/5.,.01)); if(abs(vN.z)>.5) c*=.62*exp(-r*r/3500.)+.2; else c*=.42*exp(-vP.z/45.);
  // Same axes as EncounterTextureManager: image right is +Y, image down is +X.
  if(uArea.z>0.&&abs(vN.z)>.5){vec2 t=(vP.xy-uArea.xy)/uArea.zw+.5; vec4 m=texture(uMap,t.yx); if(t==clamp(t,0.,1.)) c=mix(c,m.rgb,m.a);}}
 else c*=.55+.5*max(dot(normalize(vN),normalize(vec3(-.6,.3,.75))),0.); o=vec4(c,1);}`;

function program(vs, fs) {
  const p = gl.createProgram();
  for (const [t, s] of [[gl.VERTEX_SHADER, vs], [gl.FRAGMENT_SHADER, fs]]) {
    const sh = gl.createShader(t); gl.shaderSource(sh, s); gl.compileShader(sh);
    if (!gl.getShaderParameter(sh, gl.COMPILE_STATUS)) throw Error(gl.getShaderInfoLog(sh));
    gl.attachShader(p, sh);
  }
  gl.linkProgram(p); if (!gl.getProgramParameter(p, gl.LINK_STATUS)) throw Error(gl.getProgramInfoLog(p));
  const u = {}, n = gl.getProgramParameter(p, gl.ACTIVE_UNIFORMS);
  for (let i = 0; i < n; i++) { const name = gl.getActiveUniform(p, i).name; u[name] = gl.getUniformLocation(p, name); }
  return { p, u };
}
function setBlend(b) {
  const f = { 2: [gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA], 3: [gl.ONE, gl.ONE], 4: [gl.SRC_ALPHA, gl.ONE],
    5: [gl.DST_COLOR, gl.ZERO], 6: [gl.DST_COLOR, gl.SRC_COLOR], 7: [gl.ONE, gl.ONE_MINUS_SRC_ALPHA] }[b];
  if (f) { gl.enable(gl.BLEND); gl.blendFunc(...f); } else gl.disable(gl.BLEND);
}

// ---------------------------------------------------------------- assets
const textureCache = new Map(), modelCache = new Map();
async function loadTexture(def) {
  const key = def.file + ':' + def.wrap;
  if (!textureCache.has(key)) textureCache.set(key, (async () => {
    const t = gl.createTexture();
    const img = await createImageBitmap(await (await fetch(`scene/${def.file}.png`)).blob(), { premultiplyAlpha: 'none', colorSpaceConversion: 'none' });
    gl.bindTexture(gl.TEXTURE_2D, t); gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, img); gl.generateMipmap(gl.TEXTURE_2D);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, def.wrap & 1 ? gl.REPEAT : gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, def.wrap & 2 ? gl.REPEAT : gl.CLAMP_TO_EDGE);
    return t;
  })());
  return textureCache.get(key);
}
async function loadModel(id) {
  if (!modelCache.has(id)) modelCache.set(id, (async () => {
    const get = async (ext, how) => (await fetch(`scene/${id}.${ext}`))[how]();
    const [m, vtx, idx] = await Promise.all([get('json', 'json'), get('vtx', 'arrayBuffer'), get('idx', 'arrayBuffer')]);
    m.gl = await Promise.all(m.textures.map(t => t.file ? loadTexture(t) : white));
    m.vao = gl.createVertexArray(); gl.bindVertexArray(m.vao);
    gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer()); gl.bufferData(gl.ARRAY_BUFFER, vtx, gl.STATIC_DRAW);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 48, 0); gl.vertexAttribPointer(1, 4, gl.UNSIGNED_BYTE, true, 48, 12);
    gl.vertexAttribIPointer(2, 4, gl.UNSIGNED_BYTE, 48, 16); gl.vertexAttribPointer(3, 3, gl.FLOAT, false, 48, 20);
    gl.vertexAttribPointer(4, 4, gl.FLOAT, false, 48, 32); for (let i = 0; i < 5; i++) gl.enableVertexAttribArray(i);
    gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, gl.createBuffer()); gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, idx, gl.STATIC_DRAW);
    gl.bindVertexArray(null);
    return m;
  })());
  return modelCache.get(id);
}

// ---------------------------------------------------------------- instances
// spec is a timeline item from build_preview.py: play/release are [{at, seq, from, speed, dur, loop}]
class Instance {
  constructor(model, spec, seed) {
    Object.assign(this, { model, spec, rand: rng(seed) });
    this.place(spec.pos);
    this.bones = new Float32Array(model.bones.length * 16);
    this.boneTex = gl.createTexture();
    this.emitters = model.particles.map(def => ({ def, live: [], debt: 0 }));
  }
  place(pos, turn = [0, 0, 0, 0, 0, 0, 1]) {
    const q = this.spec, yaw = (q.yaw || 0) + turn[3], pitch = (q.pitch || 0) + turn[4], roll = (q.roll || 0) + turn[5], s = (q.scale || 1) * turn[6];
    this.root = trs(pos, quatMul(quatMul(axisQuat(0, 0, 1, yaw), axisQuat(0, 1, 0, pitch)), axisQuat(1, 0, 0, roll)), [s, s, s]);
  }
  clocks(time) {
    const { start, end, play, release } = this.spec, since = time - start, after = time - end;
    if (since < 0 || after > TAIL) return null;
    const list = after >= 0 && release.length ? release : play, t = after >= 0 && release.length ? after : since;
    let e = list[0]; for (const q of list) if (q.at <= t) e = q;
    let at = e.from + (t - e.at) * e.speed;
    at = e.loop ? (at % e.dur + e.dur) % e.dur : Math.max(0, Math.min(at, e.dur));
    // The playback speed drives the model's free-running clocks too: anim kits use a
    // negative speed to reverse a texture scroll that has no other animation.
    let g = 0;
    play.forEach((q, i) => { const to = i + 1 < play.length ? play[i + 1].at : Infinity, stop = after >= 0 && release.length ? end - start : since;
      g += Math.max(0, Math.min(to, stop) - q.at) * q.speed; });
    if (after >= 0 && release.length) g += after * e.speed;
    return [{ seq: e.seq, t: at, g, loops: this.model.loops }];
  }
  pose(time, cam) {
    this.clock = this.clocks(time); if (!this.clock) return false;
    const [a, b] = this.clock, s = this.spec, since = time - s.start, after = time - s.end;
    // An end animation fades the model itself; without one, fade it here.
    this.fade = after > 0 ? Math.max(0, 1 - after / (s.release.length ? Math.max(s.release[0].dur, 1) : 300)) : 1;
    if (s.from) {
      const p = Math.max(0, Math.min(1, since / (s.end - s.start))), at = lerp(s.from, s.pos, p);
      if (!s.path) this.place(at);
      else { // baked by build_preview.py: front, right, up, yaw, pitch, roll, scale
        const f = p * (s.path.length - 1), i = Math.min(Math.floor(f), s.path.length - 2), k = lerp(s.path[i], s.path[i + 1], f - i), C = Math.cos(s.yaw), S = Math.sin(s.yaw);
        this.place([at[0] + C * k[0] + S * k[1], at[1] + S * k[0] - C * k[1], at[2] + k[2]], k);
      }
    }
    const inv = v => norm([0, 1, 2].map(c => this.root[c * 4] * v[0] + this.root[c * 4 + 1] * v[1] + this.root[c * 4 + 2] * v[2]));
    const face = inv(cam.back), up = inv(cam.up), mats = [];
    this.model.bones.forEach((bone, i) => {
      let t = sample(bone.t, a, 3, [0, 0, 0]), r = sample(bone.r, a, 4, [0, 0, 0, 1]), k = sample(bone.s, a, 3, [1, 1, 1]);
      if (b && b.w > 0) { t = lerp(t, sample(bone.t, b, 3, [0, 0, 0]), b.w); r = nlerp(r, sample(bone.r, b, 4, [0, 0, 0, 1]), b.w); k = lerp(k, sample(bone.s, b, 3, [1, 1, 1]), b.w); }
      const p = bone.pivot;
      let m = trs([p[0] + t[0], p[1] + t[1], p[2] + t[2]], r, k);
      if (bone.parent >= 0) m = mul(mats[bone.parent], m);
      if (bone.flags & 0x78) {
        const col = c => [m[c * 4], m[c * 4 + 1], m[c * 4 + 2]], size = [0, 1, 2].map(c => len(col(c)));
        let x, y, z;
        if (bone.flags & 0x8) { x = face; y = norm(cross(up, x)); z = cross(x, y); }
        else if (bone.flags & 0x10) { x = norm(col(0)); y = norm(cross(face, x)); z = cross(x, y); }
        else if (bone.flags & 0x20) { y = norm(col(1)); z = norm(cross(face, y)); x = cross(y, z); }
        else { z = norm(col(2)); y = norm(cross(z, face)); x = cross(y, z); }
        [x, y, z].forEach((v, c) => { for (let q = 0; q < 3; q++) m[c * 4 + q] = v[q] * size[c]; });
      }
      m = mul(m, new Float32Array([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -p[0], -p[1], -p[2], 1]));
      // Children compose from the pivoted matrix, which already undoes this pivot.
      mats.push(m); this.bones.set(m, i * 16);
    });
    return true;
  }
  step(dt, time) { // advances particles; call after pose()
    const c = this.clock[0], emitting = time <= this.spec.end;
    for (const e of this.emitters) {
      const d = e.def, one = (k, v) => sample(d[k], c, 1, [v])[0], r1 = () => this.rand() * 2 - 1;
      const m = mul(this.root, this.bones.subarray(d.bone * 16, d.bone * 16 + 16));
      const local = !!(d.flags & 0x10);
      e.m = m; e.local = local; e.size = Math.cbrt(len([m[0], m[1], m[2]]) * len([m[4], m[5], m[6]]) * len([m[8], m[9], m[10]]));
      let g = d.gravity3 ? sample(d.gravity, c, 3, [0, 0, 0]) : [0, 0, -one('gravity', 0)];
      for (const p of e.live) {
        p.age += dt;
        for (let k = 0; k < 3; k++) { p.v[k] += g[k] * dt; p.v[k] *= Math.max(0, 1 - d.drag * dt); p.p[k] += p.v[k] * dt * (local ? 1 : p.s); }
        p.a += p.spin * dt; for (let k = 0; k < 4; k++) p.uv[k] += p.scroll[k] * dt;
      }
      e.live = e.live.filter(p => p.age < p.life);
      if (!emitting || !one('enabled', 1)) { e.debt = 0; continue; }
      e.debt += Math.max(0, one('rate', 0) + d.rateVar * r1()) * dt;
      while (e.debt >= 1 && e.live.length < 600) {
        e.debt--;
        const life = one('life', 0) + d.lifeVar * r1(); if (life <= 0) continue;
        const L = one('length', 0), Wd = one('width', 0), V = one('vRange', 0), Hz = one('hRange', 0), zs = one('zSource', 0);
        let pos, vel; const speed = one('speed', 0) * (1 + one('speedVar', 0) * r1());
        if (d.type === 2) {
          const rad = L + (Wd - L) * this.rand(), po = V * r1(), az = Hz * r1();
          const n = [Math.cos(po) * Math.cos(az), Math.cos(po) * Math.sin(az), Math.sin(po)];
          pos = n.map(q => q * rad); vel = zs > .001 ? norm(sub(pos, [0, 0, zs])) : d.flags & 0x100 ? [0, 0, 1] : n;
        } else {
          pos = [L * .5 * r1(), Wd * .5 * r1(), 0];
          const th = V * r1(), ph = Hz * r1();
          vel = zs > .001 ? norm(sub(pos, [0, 0, zs])) : [Math.cos(ph) * Math.sin(th), Math.sin(ph) * Math.sin(th), Math.cos(th)];
        }
        pos = pos.map((q, k) => q + d.pos[k]); vel = vel.map(q => q * speed);
        if (!local) { pos = point(m, pos); vel = dir(m, vel).map(q => q / (e.size || 1)); }
        const mulS = d.sizeMul[0] + (d.sizeMul[1] - d.sizeMul[0]) * this.rand(), var2 = Math.max(0, 1 + d.scaleVar[0] * r1()) * mulS, cells = d.rows * d.cols;
        const pick = k => d.scroll[k] + d.scroll[4 + k] * r1();
        e.live.push({ p: pos, v: vel, age: 0, life, s: e.size, k: [var2, d.flags & 0x80000 ? Math.max(0, 1 + d.scaleVar[1] * r1()) * mulS : var2],
          a: d.baseSpin + d.baseSpinVar * r1(), spin: d.spin + d.spinVar * r1(), cell: d.flags & 0x10000 ? Math.floor(this.rand() * cells) : 0,
          uv: [this.rand(), this.rand(), this.rand(), this.rand()], scroll: [pick(0), pick(1), pick(2), pick(3)] });
      }
    }
  }
  batchColor(b) {
    const c = this.clock[0], col = b.color >= 0 && this.model.colors[b.color], w = this.model.weights[b.weight[0]];
    return [...(col ? sample(col.rgb, c, 3, [1, 1, 1]) : [1, 1, 1]), (col ? sample(col.a, c, 1, [1])[0] : 1) * (w ? sample(w, c, 1, [1])[0] : 1) * this.fade];
  }
  xform(i) {
    const x = this.model.xforms[i]; if (!x) return [1, 0, 0, 1, 0, 0];
    const c = this.clock[0], t = sample(x.t, c, 3, [0, 0, 0]), q = sample(x.r, c, 4, [0, 0, 0, 1]), s = sample(x.s, c, 3, [1, 1, 1]);
    const a = 2 * Math.atan2(q[2], q[3]), C = Math.cos(a), S = Math.sin(a), m = [C * s[0], S * s[0], -S * s[1], C * s[1]];
    return [...m, .5 - .5 * (m[0] + m[2]) + t[0], .5 - .5 * (m[1] + m[3]) + t[1]];
  }
}

// ---------------------------------------------------------------- drawing
const bindTex = (unit, t) => { gl.activeTexture(gl.TEXTURE0 + unit); gl.bindTexture(gl.TEXTURE_2D, t); };
function drawMeshes(list, cam) {
  const { p, u } = meshProg; gl.useProgram(p);
  gl.uniformMatrix4fv(u.uView, false, cam.view); gl.uniformMatrix4fv(u.uProj, false, cam.proj);
  gl.uniform1i(u.uBones, 0); gl.uniform1i(u.uT0, 1); gl.uniform1i(u.uT1, 2); gl.uniform1i(u.uT2, 3);
  let last = null;
  for (const { inst, b } of list) {
    const color = inst.batchColor(b); if (color[3] < .003 && b.blend !== 0) continue;
    if (inst !== last) {
      last = inst; gl.bindVertexArray(inst.model.vao); gl.uniformMatrix4fv(u.uRoot, false, inst.root);
      bindTex(0, inst.boneTex); gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA32F, 4, inst.model.bones.length, 0, gl.RGBA, gl.FLOAT, inst.bones);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST); gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
    }
    const set = b.uv.map(s => ({ t1: 0, t2: 1, env: 2 })[s]);
    bindTex(1, inst.model.gl[b.tex[0]] || white); bindTex(2, inst.model.gl[b.tex[1]] || white); bindTex(3, inst.model.gl[b.tex[2]] || white);
    gl.uniformMatrix3x2fv(u.uX0, false, inst.xform(b.xform[0])); gl.uniformMatrix3x2fv(u.uX1, false, inst.xform(b.xform[1])); gl.uniformMatrix3x2fv(u.uX2, false, inst.xform(b.xform[2]));
    gl.uniform3i(u.uSet, set[0], set[1] ?? 0, set[2] ?? 0); gl.uniform1i(u.uEdge, b.edge); gl.uniform4fv(u.uColor, color);
    gl.uniform1i(u.uComb, Math.max(0, COMBINERS.indexOf(b.combiner))); gl.uniform1i(u.uBlend, b.blend); gl.uniform1i(u.uLit, b.flags & 1 ? 0 : 1);
    setBlend(b.blend); (b.flags & 4 ? gl.disable : gl.enable).call(gl, gl.CULL_FACE);
    (b.flags & 8 ? gl.disable : gl.enable).call(gl, gl.DEPTH_TEST); gl.depthMask(!(b.flags & 0x10));
    gl.drawElements(gl.TRIANGLES, b.count, gl.UNSIGNED_INT, b.start * 4);
  }
  gl.depthMask(true); gl.enable(gl.DEPTH_TEST); gl.disable(gl.CULL_FACE);
}
let partVao, partVbo;
function drawParticles(instances, cam) {
  const { p, u } = partProg; gl.useProgram(p); gl.bindVertexArray(partVao); gl.bindBuffer(gl.ARRAY_BUFFER, partVbo);
  gl.uniformMatrix4fv(u.uView, false, cam.view); gl.uniformMatrix4fv(u.uProj, false, cam.proj);
  gl.uniform1i(u.uT0, 0); gl.uniform1i(u.uT1, 1); gl.uniform1i(u.uT2, 2); gl.depthMask(false);
  let total = 0;
  for (const inst of instances) for (const e of inst.emitters) {
    if (!e.live.length) continue;
    total += e.live.length;
    const d = e.def, out = [], flat = d.flags & 0x1000;
    for (const q of e.live) {
      const x = q.age / q.life, c = curve(d.color, x, 3, [1, 1, 1]), al = curve(d.alpha, x, 1, [1])[0] * inst.fade, sc = curve(d.scale, x, 2, [1, 1]);
      const size = e.local ? e.size : q.s, w = sc[0] * q.k[0] * size, h = sc[1] * q.k[1] * size, P = e.local ? point(e.m, q.p) : q.p;
      const X = flat ? norm([e.m[0], e.m[1], e.m[2]]) : cam.right, Y = flat ? norm([e.m[4], e.m[5], e.m[6]]) : cam.up;
      const C = Math.cos(q.a), S = Math.sin(q.a), cell = Math.round(curve(d.cell, x, 1, [0])[0]) + q.cell, cx = cell % d.cols, cy = Math.floor(cell / d.cols) % d.rows;
      const v = [[-1, 1], [-1, -1], [1, 1], [1, 1], [-1, -1], [1, -1]];
      for (const [i, j] of v) {
        const a = (i * C - j * S) * w, b = (i * S + j * C) * h, s = (i + 1) / 2, t = (1 - j) / 2;
        out.push(P[0] + X[0] * a + Y[0] * b, P[1] + X[1] * a + Y[1] * b, P[2] + X[2] * a + Y[2] * b, (s + cx) / d.cols, (t + cy) / d.rows,
          s * d.uvScale[0] + q.uv[0], t * d.uvScale[0] + q.uv[1], s * d.uvScale[1] + q.uv[2], t * d.uvScale[1] + q.uv[3], c[0], c[1], c[2], al);
      }
    }
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(out), gl.STREAM_DRAW);
    d.tex.forEach((t, i) => bindTex(i, inst.model.gl[t] || white));
    gl.uniform1i(u.uMode, d.tex.length < 3 ? 0 : d.flags & 0x40000000 ? 2 : 1); gl.uniform1i(u.uBlend, d.blend);
    setBlend(d.blend); gl.drawArrays(gl.TRIANGLES, 0, out.length / 13);
  }
  gl.depthMask(true);
  return total;
}

// ---------------------------------------------------------------- stage: the room
const flat = [];
function addFlat(tris, color, grid) {
  const data = []; for (let i = 0; i < tris.length; i += 3) { const n = norm(cross(sub(tris[i + 1], tris[i]), sub(tris[i + 2], tris[i]))); for (let k = 0; k < 3; k++) data.push(...tris[i + k], ...n); }
  const vao = gl.createVertexArray(); gl.bindVertexArray(vao); gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(data), gl.STATIC_DRAW); gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 24, 0); gl.vertexAttribPointer(1, 3, gl.FLOAT, false, 24, 12);
  gl.enableVertexAttribArray(0); gl.enableVertexAttribArray(1); flat.push({ vao, n: tris.length, color, grid });
}
let floorMap = null; // { tex, area: [centre x, centre y, x size, y size] }
const quad = (a, b, c, d) => [a, b, c, a, c, d];
function buildStage(target) {
  addFlat(quad([-60, -90, 0], [90, -90, 0], [90, 90, 0], [-60, 90, 0]), [.36, .36, .36], true);
  addFlat(quad([90, 90, 0], [90, -90, 0], [90, -90, 80], [90, 90, 80]), [.34, .34, .34], true);
  addFlat(quad([-60, 90, 0], [90, 90, 0], [90, 90, 80], [-60, 90, 80]), [.32, .32, .32], true);
  addFlat(quad([90, -90, 0], [-60, -90, 0], [-60, -90, 80], [90, -90, 80]), [.32, .32, .32], true);
}
function drawStage(cam) {
  const { p, u } = flatProg; gl.useProgram(p); gl.uniformMatrix4fv(u.uView, false, cam.view); gl.uniformMatrix4fv(u.uProj, false, cam.proj); setBlend(0);
  gl.uniform1i(u.uMap, 0); gl.uniform4fv(u.uArea, floorMap ? floorMap.area : [0, 0, 0, 0]); bindTex(0, floorMap ? floorMap.tex : white);
  for (const f of flat) { gl.uniform3fv(u.uCol, f.color); gl.uniform1i(u.uGrid, f.grid ? 1 : 0); gl.bindVertexArray(f.vao); gl.drawArrays(gl.TRIANGLES, 0, f.n); }
}
function camera(eye, at, fov) {
  const back = norm(sub(eye, at)), right = norm(cross([0, 0, 1], back)), up = cross(back, right), f = 1 / Math.tan(fov / 2), n = .5, r = 1500;
  const dot = v => -(v[0] * eye[0] + v[1] * eye[1] + v[2] * eye[2]);
  return { eye, back, right, up, view: new Float32Array([right[0], up[0], back[0], 0, right[1], up[1], back[1], 0, right[2], up[2], back[2], 0, dot(right), dot(up), dot(back), 1]),
    proj: new Float32Array([f * H / W, 0, 0, 0, 0, f, 0, 0, 0, 0, (r + n) / (n - r), -1, 0, 0, 2 * r * n / (n - r), 0]) };
}

// ---------------------------------------------------------------- timeline -> stage
const TARGET = [16, 5.6, 0], BOSS = [25, -5, 1], CAM = { eye: [0, 0, 8], at: [30, 0, 3.2], fov: 60 * Math.PI / 180 }, TAIL = 1500;
const YAW = Math.atan2(TARGET[1] - BOSS[1], TARGET[0] - BOSS[0]);
async function script(name) {
  const get = async f => { const q = await fetch('scene/' + f); return q.json(); };
  const [plan, boss] = [await get(name + '.json'), await get('boss.json')], body = await loadModel(boss.model);
  if (boss.floor) floorMap = { tex: await loadTexture({ file: 'floor', wrap: 0 }), area: [20, 0, ...boss.floor] };
  // One pose, but its layers still take visibility and colour from that animation.
  const still = [{ at: 0, seq: body.sequences[0].index, from: 0, speed: 0, dur: 1, loop: true }];
  const turn = trs(BOSS, axisQuat(0, 0, 1, YAW), [1, 1, 1]);
  // Attachment 19 is the ground; -1 means the unit's origin. No target model is drawn.
  const onBoss = id => point(turn, body.attachments[id] || [0, 0, 0]), onTarget = id => id < 0 || id === 19 ? TARGET : [TARGET[0], TARGET[1], 1.2];
  // Launch offsets are in the caster's own frame: front, left, up.
  const C = Math.cos(YAW), S = Math.sin(YAW), lift = (p, o) => [p[0] + C * o[0] - S * o[1], p[1] + S * o[0] + C * o[1], p[2] + o[2]];
  const items = plan.items.map((i, n) => {
    const caster = i.on === 'caster', base = caster ? onBoss(i.attachment) : onTarget(i.attachment);
    const o = i.offset || [0, 0, 0], flat = .02 + n * .002; // keep coplanar ground decals apart
    return { ...i, yaw: (i.yaw || 0) + (caster || i.on === 'missile' ? YAW : 0), pos: [base[0] + o[0], base[1] + o[1], base[2] + o[2] + flat],
      from: i.on === 'missile' ? lift(onBoss(i.fromAttachment || 34), i.castOffset) : null };
  });
  return [{ model: boss.model, pos: BOSS, yaw: YAW, start: -1e4, end: 1e9, play: still, release: [] }, ...items];
}

let instances, cam, clock = 0, tick = 0; const STEP = 1000 / 48;
window.init = async ({ width, height, only, eye, at, plan }) => {
  const canvas = document.querySelector('canvas'); W = canvas.width = width; H = canvas.height = height;
  gl = canvas.getContext('webgl2', { antialias: true, alpha: false, preserveDrawingBuffer: true, premultipliedAlpha: false });
  if (!gl) throw Error('no WebGL2');
  meshProg = program(MESH_VS, MESH_FS); partProg = program(PART_VS, PART_FS); flatProg = program(FLAT_VS, FLAT_FS);
  white = gl.createTexture(); gl.bindTexture(gl.TEXTURE_2D, white); gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array([255, 255, 255, 255]));
  partVao = gl.createVertexArray(); partVbo = gl.createBuffer(); gl.bindVertexArray(partVao); gl.bindBuffer(gl.ARRAY_BUFFER, partVbo);
  [[3, 0], [4, 12], [2, 28], [4, 36]].forEach(([n, o], i) => { gl.enableVertexAttribArray(i); gl.vertexAttribPointer(i, n, gl.FLOAT, false, 52, o); });
  buildStage(TARGET); cam = camera(eye || CAM.eye, at || CAM.at, CAM.fov);
  const specs = (await script(plan)).filter(s => !only || only.includes(s.model));
  instances = await Promise.all(specs.map(async (s, i) => new Instance(await loadModel(s.model), s, 1000 + i)));
  tick = -1;
  gl.enable(gl.DEPTH_TEST); gl.depthFunc(gl.LEQUAL);
  return instances.length;
};
window.renderAt = ms => { // ms must not decrease between calls
  // Whole steps only, so every job replays the identical particle simulation.
  let live = [];
  do {
    clock = ++tick * STEP;
    live = instances.filter(i => i.pose(clock, cam)); live.forEach(i => i.step(STEP / 1000, clock));
  } while (tick < Math.round(ms / STEP));
  gl.viewport(0, 0, W, H); gl.depthMask(true); gl.clearColor(.05, .05, .05, 1); gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
  drawStage(cam);
  const all = live.flatMap(inst => inst.model.batches.map(b => ({ inst, b })));
  const far = i => len(sub([i.root[12], i.root[13], i.root[14]], cam.eye));
  drawMeshes(all.filter(x => x.b.blend < 2), cam);
  drawMeshes(all.filter(x => x.b.blend >= 2).sort((a, b) => far(b.inst) - far(a.inst) || instances.indexOf(a.inst) - instances.indexOf(b.inst) || a.b.priority - b.b.priority || a.b.layer - b.b.layer), cam);
  const particles = drawParticles(live, cam), err = gl.getError();
  return { particles, err, tris: all.reduce((n, x) => n + x.b.count / 3, 0), draws: all.length };
};
